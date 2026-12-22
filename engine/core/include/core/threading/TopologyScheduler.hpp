#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace bluemeow::Core::Threading {

enum class ThreadRole : uint8_t {
    MainRender = 0,
    RealtimeAudio = 1,
    BackgroundWorker = 2
};

struct CpuTopologyInfo {
    uint32_t total_logical_cores{0};
    uint64_t performance_core_mask{0};
    uint64_t efficiency_core_mask{0};
    bool has_heterogeneous_cores{false};
};

/// @brief Probes hardware CPU topology and pins threads to Performance/Prime vs Efficiency cores.
class TopologyProbe {
public:
    [[nodiscard]] static CpuTopologyInfo Query() noexcept;
    static bool PinCurrentThread(ThreadRole role, const CpuTopologyInfo& topo) noexcept;
};

/// @brief Work-stealing TaskGraph with a C++23 std::execution-compatible sender/handle boundary.
class TaskGraph {
public:
    struct TaskHandle {
        std::shared_ptr<std::atomic<bool>> completed;
        void Wait() const noexcept;
        [[nodiscard]] bool IsReady() const noexcept;
    };

    explicit TaskGraph(uint32_t worker_count = 0);
    ~TaskGraph();

    TaskGraph(const TaskGraph&) = delete;
    TaskGraph& operator=(const TaskGraph&) = delete;

    /// @brief Submits a task with an optional predecessor handle (std::execution-style continuation).
    [[nodiscard]] TaskHandle Schedule(std::function<void()> fn, const TaskHandle* after = nullptr);

    void WaitAll();
    [[nodiscard]] uint32_t WorkerCount() const noexcept { return static_cast<uint32_t>(workers_.size()); }
    [[nodiscard]] const CpuTopologyInfo& Topology() const noexcept { return topology_; }

private:
    struct TaskItem {
        std::function<void()> fn;
        std::shared_ptr<std::atomic<bool>> done;
        std::shared_ptr<std::atomic<bool>> dep;
    };

    void WorkerLoop(uint32_t worker_idx);
    bool TryPopLocalOrSteal(uint32_t worker_idx, TaskItem& out_item);

    CpuTopologyInfo topology_{};
    std::vector<std::thread> workers_;
    std::vector<std::deque<TaskItem>> queues_;
    std::vector<std::unique_ptr<std::mutex>> queue_mutexes_;
    std::mutex wake_mtx_;
    std::condition_variable wake_cv_;
    std::atomic<bool> stop_{false};
    std::atomic<uint32_t> rr_cursor_{0};
    std::atomic<uint64_t> pending_tasks_{0};
    std::mutex wait_all_mtx_;
    std::condition_variable wait_all_cv_;
};

} // namespace bluemeow::Core::Threading
