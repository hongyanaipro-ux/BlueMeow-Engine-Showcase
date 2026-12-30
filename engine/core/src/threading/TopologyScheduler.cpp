#include "core/threading/TopologyScheduler.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <memory>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

namespace bluemeow::Core::Threading {

CpuTopologyInfo TopologyProbe::Query() noexcept {
    CpuTopologyInfo info{};
#ifdef _WIN32
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len > 0) {
        std::vector<uint8_t> buf(len);
        if (GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                &len)) {
            uint8_t max_eff = 0;
            uint8_t min_eff = 255;
            constexpr size_t kExHeaderSize = offsetof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX, Processor);
            constexpr size_t kProcessorRecSize = kExHeaderSize + sizeof(PROCESSOR_RELATIONSHIP);
            size_t offset = 0;
            while (offset + kExHeaderSize <= len) {
                auto* rec = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + offset);
                const size_t rec_size = rec->Size;
                if (rec_size < kExHeaderSize || rec_size > len - offset || rec_size == 0) {
                    break;
                }
                if (rec->Relationship == RelationProcessorCore && rec_size >= kProcessorRecSize) {
                    max_eff = std::max(max_eff, rec->Processor.EfficiencyClass);
                    min_eff = std::min(min_eff, rec->Processor.EfficiencyClass);
                }
                offset += rec_size;
            }
            info.has_heterogeneous_cores = (max_eff > min_eff);

            offset = 0;
            while (offset + kExHeaderSize <= len) {
                auto* rec = reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + offset);
                const size_t rec_size = rec->Size;
                if (rec_size < kExHeaderSize || rec_size > len - offset || rec_size == 0) {
                    break;
                }
                if (rec->Relationship == RelationProcessorCore && rec_size >= kProcessorRecSize &&
                    rec->Processor.GroupCount > 0) {
                    const uint64_t mask = static_cast<uint64_t>(rec->Processor.GroupMask[0].Mask);
                    if (!info.has_heterogeneous_cores || rec->Processor.EfficiencyClass == max_eff) {
                        info.performance_core_mask |= mask;
                    } else {
                        info.efficiency_core_mask |= mask;
                    }
                }
                offset += rec_size;
            }
        }
    }
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    info.total_logical_cores = si.dwNumberOfProcessors > 0 ? si.dwNumberOfProcessors : 1u;
    if (info.performance_core_mask == 0) {
        info.performance_core_mask = (info.total_logical_cores >= 64)
                                         ? UINT64_MAX
                                         : ((1ULL << info.total_logical_cores) - 1ULL);
    }
    if (info.efficiency_core_mask == 0) {
        info.efficiency_core_mask = info.performance_core_mask;
    }
#else
    long nproc = sysconf(_SC_NPROCESSORS_ONLN);
    info.total_logical_cores = nproc > 0 ? static_cast<uint32_t>(nproc) : 1u;
    std::vector<uint64_t> freqs(info.total_logical_cores, 0);
    uint64_t max_freq = 0;
    uint64_t min_freq = UINT64_MAX;
    for (uint32_t i = 0; i < std::min<uint32_t>(info.total_logical_cores, 64u); ++i) {
        std::ifstream f("/sys/devices/system/cpu/cpu" + std::to_string(i) + "/cpufreq/cpuinfo_max_freq");
        if (f.is_open() && (f >> freqs[i])) {
            max_freq = std::max(max_freq, freqs[i]);
            min_freq = std::min(min_freq, freqs[i]);
        }
    }
    info.has_heterogeneous_cores = (max_freq > min_freq && min_freq != UINT64_MAX);
    // Note: uint64_t masks can only represent 64 cores. Systems with more cores
    // will have additional cores excluded from affinity pinning.
    for (uint32_t i = 0; i < std::min<uint32_t>(info.total_logical_cores, 64u); ++i) {
        if (!info.has_heterogeneous_cores || freqs[i] >= (max_freq * 85) / 100) {
            info.performance_core_mask |= (1ULL << i);
        } else {
            info.efficiency_core_mask |= (1ULL << i);
        }
    }
    if (info.performance_core_mask == 0) {
        info.performance_core_mask = 1ULL;
    }
    if (info.efficiency_core_mask == 0) {
        info.efficiency_core_mask = info.performance_core_mask;
    }
#endif
    return info;
}

bool TopologyProbe::PinCurrentThread(ThreadRole role, const CpuTopologyInfo& topo) noexcept {
    const uint64_t target_mask =
        (role == ThreadRole::BackgroundWorker) ? topo.efficiency_core_mask : topo.performance_core_mask;
    if (target_mask == 0) {
        return false;
    }
#ifdef _WIN32
    const DWORD_PTR prev = SetThreadAffinityMask(GetCurrentThread(), static_cast<DWORD_PTR>(target_mask));
    if (role == ThreadRole::RealtimeAudio) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    }
    return prev != 0;
#else
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    for (uint32_t i = 0; i < 64; ++i) {
        if (target_mask & (1ULL << i)) {
            CPU_SET(i, &cpuset);
        }
    }
#ifdef __ANDROID__
    return sched_setaffinity(0, sizeof(cpu_set_t), &cpuset) == 0;
#else
    return pthread_setaffinity_np(pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#endif
#endif
}

void TaskGraph::TaskHandle::Wait() const noexcept {
    if (!completed) {
        return;
    }
    while (!completed->load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
}

bool TaskGraph::TaskHandle::IsReady() const noexcept {
    return !completed || completed->load(std::memory_order_acquire);
}

TaskGraph::TaskGraph(uint32_t worker_count)
    : topology_(TopologyProbe::Query()) {
    const uint32_t count = (worker_count > 0)
                               ? worker_count
                               : std::max<uint32_t>(2u, std::min<uint32_t>(topology_.total_logical_cores, 8u));
    queues_.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        queue_mutexes_.push_back(std::make_unique<std::mutex>());
    }
    for (uint32_t i = 0; i < count; ++i) {
        workers_.emplace_back([this, i]() { WorkerLoop(i); });
    }
}

TaskGraph::~TaskGraph() {
    // Stop first so workers drain every queued task even when a dependency will
    // never complete; otherwise WaitAll() can block forever and the dtor hangs.
    stop_.store(true, std::memory_order_release);
    wake_cv_.notify_all();
    WaitAll();
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }
}

TaskGraph::TaskHandle TaskGraph::Schedule(std::function<void()> fn, const TaskHandle* after) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    TaskItem item{std::move(fn), done, after ? after->completed : nullptr};

    const uint32_t idx = rr_cursor_.fetch_add(1, std::memory_order_relaxed) %
                         static_cast<uint32_t>(queues_.size());
    pending_tasks_.fetch_add(1, std::memory_order_relaxed);
    try {
        std::lock_guard<std::mutex> lk(*queue_mutexes_[idx]);
        queues_[idx].push_back(std::move(item));
    } catch (...) {
        if (pending_tasks_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::lock_guard<std::mutex> lk(wait_all_mtx_);
            wait_all_cv_.notify_all();
        }
        throw;
    }
    wake_cv_.notify_one();
    return TaskHandle{done};
}

void TaskGraph::WaitAll() {
    std::unique_lock<std::mutex> lk(wait_all_mtx_);
    wait_all_cv_.wait(lk, [this]() { return pending_tasks_.load(std::memory_order_acquire) == 0; });
}

bool TaskGraph::TryPopLocalOrSteal(uint32_t worker_idx, TaskItem& out_item) {
    {
        std::lock_guard<std::mutex> lk(*queue_mutexes_[worker_idx]);
        if (!queues_[worker_idx].empty()) {
            out_item = std::move(queues_[worker_idx].front());
            queues_[worker_idx].pop_front();
            return true;
        }
    }
    const uint32_t n = static_cast<uint32_t>(queues_.size());
    for (uint32_t offset = 1; offset < n; ++offset) {
        const uint32_t victim = (worker_idx + offset) % n;
        std::lock_guard<std::mutex> lk(*queue_mutexes_[victim]);
        if (!queues_[victim].empty()) {
            out_item = std::move(queues_[victim].back());
            queues_[victim].pop_back();
            return true;
        }
    }
    return false;
}

void TaskGraph::WorkerLoop(uint32_t worker_idx) {
    TopologyProbe::PinCurrentThread(ThreadRole::BackgroundWorker, topology_);
    while (true) {
        TaskItem item{};
        if (TryPopLocalOrSteal(worker_idx, item)) {
            if (item.dep && !item.dep->load(std::memory_order_acquire) && !stop_.load(std::memory_order_acquire)) {
                // Dependency not yet complete: block briefly on the flag instead of
                // busy-requeueing. During shutdown we run anyway so WaitAll() drains.
                while (!item.dep->load(std::memory_order_acquire) && !stop_.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                }
            }
            try {
                if (item.fn) {
                    item.fn();
                }
            } catch (const std::exception& e) {
                std::fprintf(stderr, "[TaskGraph] Task threw exception: %s\n", e.what());
            } catch (...) {
                std::fprintf(stderr, "[TaskGraph] Task threw unknown exception\n");
            }
            if (item.done) {
                item.done->store(true, std::memory_order_release);
            }
            if (pending_tasks_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard<std::mutex> lk(wait_all_mtx_);
                wait_all_cv_.notify_all();
            }
            continue;
        }
        if (stop_.load(std::memory_order_acquire)) {
            break;
        }
        std::unique_lock<std::mutex> lk(wake_mtx_);
        wake_cv_.wait_for(lk, std::chrono::milliseconds(1), [this]() {
            return stop_.load(std::memory_order_acquire) || pending_tasks_.load(std::memory_order_acquire) > 0;
        });
    }
}

} // namespace bluemeow::Core::Threading
