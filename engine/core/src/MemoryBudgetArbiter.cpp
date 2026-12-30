#include "core/MemoryBudgetArbiter.hpp"

#include <chrono>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <cstdio>
#include <cstring>
#endif

namespace bluemeow::Core {

MemoryBudgetArbiter& MemoryBudgetArbiter::Instance() noexcept {
    static MemoryBudgetArbiter instance;
    return instance;
}

uint64_t MemoryBudgetArbiter::SteadyNowMs() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

void MemoryBudgetArbiter::ReportPressure(SystemPressureLevel reported, uint64_t now_ms) noexcept {
    std::lock_guard<std::mutex> lock(transition_mutex_);
    const auto current = static_cast<SystemPressureLevel>(current_level_.load(std::memory_order_relaxed));
    const uint8_t rep_sev = Severity(reported);
    const uint8_t cur_sev = Severity(current);

    if (rep_sev > cur_sev) {
        // Escalation: immediate (zero-latency)
        current_level_.store(static_cast<uint8_t>(reported), std::memory_order_release);
        last_escalation_ms_ = now_ms;
        return;
    }

    if (rep_sev == cur_sev) {
        if (reported != current) {
            current_level_.store(static_cast<uint8_t>(reported), std::memory_order_release);
        }
        return;
    }

    // Downgrade: apply asymmetric cooldown and refresh timestamp to prevent multi-step thrashing
    const uint64_t cooldown = downgrade_cooldown_ms_.load(std::memory_order_acquire);
    if (now_ms >= last_escalation_ms_ && (now_ms - last_escalation_ms_) >= cooldown) {
        current_level_.store(static_cast<uint8_t>(reported), std::memory_order_release);
        last_escalation_ms_ = now_ms;
    }
}

void MemoryBudgetArbiter::ProbeDesktopMemory(uint64_t now_ms, uint64_t min_interval_ms) noexcept {
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    {
        std::lock_guard<std::mutex> lock(transition_mutex_);
        if (last_probe_ms_ != 0 && now_ms >= last_probe_ms_ && (now_ms - last_probe_ms_) < min_interval_ms) {
            return;
        }
        last_probe_ms_ = now_ms;
    }

    SystemPressureLevel detected = SystemPressureLevel::Normal;
#ifdef _WIN32
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    if (GlobalMemoryStatusEx(&mem)) {
        const uint64_t avail_mib = static_cast<uint64_t>(mem.ullAvailPhys / (1024ULL * 1024ULL));
        if (mem.dwMemoryLoad >= 92 || avail_mib < 512ULL) {
            detected = SystemPressureLevel::Critical;
        } else if (mem.dwMemoryLoad >= 82 || avail_mib < 1024ULL) {
            detected = SystemPressureLevel::Moderate;
        }
    }
#else
    if (std::FILE* fp = std::fopen("/proc/meminfo", "r")) {
        char line[128]{};
        uint64_t total_kb = 0;
        uint64_t avail_kb = 0;
        bool has_total_kb = false;
        bool has_avail_kb = false;
        while (std::fgets(line, sizeof(line), fp)) {
            if (std::strncmp(line, "MemTotal:", 9) == 0) {
                unsigned long long value_kb = 0;
                if (std::sscanf(line + 9, "%llu", &value_kb) == 1) {
                    total_kb = static_cast<uint64_t>(value_kb);
                    has_total_kb = true;
                }
            } else if (std::strncmp(line, "MemAvailable:", 13) == 0) {
                unsigned long long value_kb = 0;
                if (std::sscanf(line + 13, "%llu", &value_kb) == 1) {
                    avail_kb = static_cast<uint64_t>(value_kb);
                    has_avail_kb = true;
                }
            }
        }
        std::fclose(fp);
        if (has_total_kb && has_avail_kb && total_kb > 0) {
            const uint64_t avail_mib = avail_kb / 1024ULL;
            const uint64_t used_kb = (avail_kb >= total_kb) ? 0ULL : (total_kb - avail_kb);
            const uint64_t used_pct = static_cast<uint64_t>(
                (static_cast<double>(used_kb) * 100.0) / static_cast<double>(total_kb));
            if (used_pct >= 92 || avail_mib < 512ULL) {
                detected = SystemPressureLevel::Critical;
            } else if (used_pct >= 82 || avail_mib < 1024ULL) {
                detected = SystemPressureLevel::Moderate;
            }
        }
    }
#endif
    ReportPressure(detected, now_ms);
#else
    (void)now_ms;
    (void)min_interval_ms;
#endif
}

void MemoryBudgetArbiter::ForcePressureLevelForTesting(SystemPressureLevel level, uint64_t now_ms) noexcept {
    std::lock_guard<std::mutex> lock(transition_mutex_);
    current_level_.store(static_cast<uint8_t>(level), std::memory_order_release);
    last_escalation_ms_ = now_ms;
}

void MemoryBudgetArbiter::ResetForTesting() noexcept {
    std::lock_guard<std::mutex> lock(transition_mutex_);
    current_level_.store(static_cast<uint8_t>(SystemPressureLevel::Normal), std::memory_order_release);
    downgrade_cooldown_ms_.store(5000, std::memory_order_release);
    last_escalation_ms_ = 0;
    last_probe_ms_ = 0;
}

} // namespace bluemeow::Core
