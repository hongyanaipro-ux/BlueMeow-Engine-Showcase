#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>

namespace bluemeow::Core {

enum class SystemPressureLevel : uint8_t {
    Normal = 0,
    Moderate = 1,
    Critical = 2,
    ThermalThrottled = 3
};

struct SubsystemBudget {
    uint32_t max_kv_tokens{32768};
    uint32_t blur_pass_count{4};
    float blur_resolution_scale{1.0f};
    uint32_t target_fps_cap{60};
    bool allow_local_ai_inference{true};
};

class MemoryBudgetArbiter {
public:
    static MemoryBudgetArbiter& Instance() noexcept;

    MemoryBudgetArbiter() = default;
    ~MemoryBudgetArbiter() = default;

    MemoryBudgetArbiter(const MemoryBudgetArbiter&) = delete;
    MemoryBudgetArbiter& operator=(const MemoryBudgetArbiter&) = delete;

    // Lock-free, wait-free, zero-allocation reads safe inside EngineFrameLoop::TickFrame() / FrameAllocGuard.
    [[nodiscard]] SystemPressureLevel GetPressureLevel() const noexcept {
        return static_cast<SystemPressureLevel>(current_level_.load(std::memory_order_acquire));
    }

    [[nodiscard]] SubsystemBudget GetCurrentBudget() const noexcept {
        return BudgetForLevel(GetPressureLevel());
    }

    [[nodiscard]] static constexpr SubsystemBudget BudgetForLevel(SystemPressureLevel level) noexcept {
        switch (level) {
            case SystemPressureLevel::Normal:
                return SubsystemBudget{32768u, 4u, 1.0f, 60u, true};
            case SystemPressureLevel::Moderate:
                return SubsystemBudget{16384u, 2u, 0.75f, 45u, true};
            case SystemPressureLevel::ThermalThrottled:
                return SubsystemBudget{8192u, 2u, 0.5f, 30u, true};
            case SystemPressureLevel::Critical:
                return SubsystemBudget{4096u, 1u, 0.5f, 30u, false};
        }
        return SubsystemBudget{};
    }

    // Asymmetric hysteresis:
    // - Escalation (worse pressure) takes effect immediately (0 ms delay).
    // - Downgrade (recovery) requires downgrade_cooldown_ms elapsed since last escalation.
    void ReportPressure(SystemPressureLevel reported, uint64_t now_ms) noexcept;

    // Low-frequency desktop RAM probe (Windows GlobalMemoryStatusEx / Linux /proc/meminfo).
    void ProbeDesktopMemory(uint64_t now_ms, uint64_t min_interval_ms = 1000) noexcept;

    void SetDowngradeCooldownMs(uint64_t cooldown_ms) noexcept {
        downgrade_cooldown_ms_.store(cooldown_ms, std::memory_order_release);
    }

    [[nodiscard]] uint64_t GetDowngradeCooldownMs() const noexcept {
        return downgrade_cooldown_ms_.load(std::memory_order_acquire);
    }

    // Deterministic testing helpers
    void ForcePressureLevelForTesting(SystemPressureLevel level, uint64_t now_ms = 0) noexcept;
    void ResetForTesting() noexcept;

    [[nodiscard]] static uint64_t SteadyNowMs() noexcept;

private:
    [[nodiscard]] static constexpr uint8_t Severity(SystemPressureLevel level) noexcept {
        switch (level) {
            case SystemPressureLevel::Normal:           return 0;
            case SystemPressureLevel::Moderate:         return 1;
            case SystemPressureLevel::ThermalThrottled: return 2;
            case SystemPressureLevel::Critical:         return 3;
        }
        return 0;
    }

    std::atomic<uint8_t> current_level_{static_cast<uint8_t>(SystemPressureLevel::Normal)};
    std::atomic<uint64_t> downgrade_cooldown_ms_{5000};
    std::mutex transition_mutex_;
    uint64_t last_escalation_ms_{0};
    uint64_t last_probe_ms_{0};
};

} // namespace bluemeow::Core
