#pragma once

#include "rhi/vulkan/loader/VulkanLoader.hpp"

#include <cstdint>
#include <functional>

namespace bluemeow::Rhi::Vulkan {

enum class QueueTimelineKind : uint8_t {
    Graphics = 0,
    AsyncCompute = 1,
    Transfer = 2
};

/// @brief Unified VK_SEMAPHORE_TYPE_TIMELINE counter per queue (replaces binary semaphores).
class TimelineQueueSync {
public:
    TimelineQueueSync() = default;
    ~TimelineQueueSync();

    TimelineQueueSync(const TimelineQueueSync&) = delete;
    TimelineQueueSync& operator=(const TimelineQueueSync&) = delete;

    [[nodiscard]] bool Initialize(VkDevice device);
    void Shutdown();

    [[nodiscard]] uint64_t NextSignalValue(QueueTimelineKind kind) noexcept;
    [[nodiscard]] uint64_t GetCompletedValue(QueueTimelineKind kind) const noexcept;
    [[nodiscard]] bool WaitOnHost(QueueTimelineKind kind, uint64_t value, uint64_t timeout_ns = UINT64_MAX) const noexcept;

    [[nodiscard]] VkResult Submit(QueueTimelineKind kind,
                                  VkQueue queue,
                                  VkCommandBuffer cmd,
                                  uint64_t wait_value,
                                  uint64_t signal_value) noexcept;

    [[nodiscard]] VkSemaphore GetSemaphore(QueueTimelineKind kind) const noexcept {
        return semaphores_[static_cast<size_t>(kind)];
    }

private:
    VkDevice device_{VK_NULL_HANDLE};
    VkSemaphore semaphores_[3]{VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    uint64_t counters_[3]{0, 0, 0};
};

struct ComputeJobDesc {
    uint32_t total_groups_x{1};
    uint32_t groups_y{1};
    uint32_t groups_z{1};
    double estimated_total_ms{0.0};
    double frame_budget_ms{2.0};
    bool has_dedicated_async_compute{false};
    double queue_preemption_latency_ms{3.5};
};

/// @brief Splits heavy compute workloads into <= 2.0ms micro-batches when hardware
///        async compute is absent or preemption latency exceeds 2.0ms.
class ComputeTimeSlicer {
public:
    using DispatchSliceFn = std::function<void(VkCommandBuffer cmd, uint32_t offset_x, uint32_t count_x, uint32_t y, uint32_t z)>;

    void BeginJob(const ComputeJobDesc& desc) noexcept;

    /// @brief Executes at most one <= frame_budget_ms micro-batch for the current frame,
    ///        updating checkpoint progress and returning the timeline checkpoint value.
    uint32_t ExecuteFrameSlice(VkCommandBuffer cmd,
                               const DispatchSliceFn& dispatch_fn,
                               double observed_last_slice_ms = 0.0) noexcept;

    [[nodiscard]] bool IsJobComplete() const noexcept { return completed_groups_x_ >= job_.total_groups_x; }
    [[nodiscard]] bool NeedsTimeSlicing() const noexcept;
    [[nodiscard]] uint32_t CompletedGroupsX() const noexcept { return completed_groups_x_; }
    [[nodiscard]] uint32_t TotalGroupsX() const noexcept { return job_.total_groups_x; }
    [[nodiscard]] uint32_t SlicesExecuted() const noexcept { return slices_executed_; }

private:
    ComputeJobDesc job_{};
    uint32_t completed_groups_x_{0};
    uint32_t last_slice_groups_x_{0};
    uint32_t slices_executed_{0};
    double ms_per_group_{0.01};
};

} // namespace bluemeow::Rhi::Vulkan
