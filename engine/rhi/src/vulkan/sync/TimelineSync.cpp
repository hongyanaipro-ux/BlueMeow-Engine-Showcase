#include "rhi/vulkan/sync/TimelineSync.hpp"

#include <algorithm>
#include <cmath>

namespace bluemeow::Rhi::Vulkan {

TimelineQueueSync::~TimelineQueueSync() {
    Shutdown();
}

bool TimelineQueueSync::Initialize(VkDevice device) {
    if (device == VK_NULL_HANDLE) {
        return false;
    }
    device_ = device;
    for (size_t i = 0; i < 3; ++i) {
        VkSemaphoreTypeCreateInfo type_ci{};
        type_ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        type_ci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        type_ci.initialValue = 0;

        VkSemaphoreCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        ci.pNext = &type_ci;

        if (vkCreateSemaphore(device_, &ci, nullptr, &semaphores_[i]) != VK_SUCCESS) {
            Shutdown();
            return false;
        }
        counters_[i] = 0;
    }
    return true;
}

void TimelineQueueSync::Shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        for (size_t i = 0; i < 3; ++i) {
            if (semaphores_[i] != VK_NULL_HANDLE) {
                vkDestroySemaphore(device_, semaphores_[i], nullptr);
                semaphores_[i] = VK_NULL_HANDLE;
            }
        }
    }
    device_ = VK_NULL_HANDLE;
}

uint64_t TimelineQueueSync::NextSignalValue(QueueTimelineKind kind) noexcept {
    return ++counters_[static_cast<size_t>(kind)];
}

uint64_t TimelineQueueSync::GetCompletedValue(QueueTimelineKind kind) const noexcept {
    const VkSemaphore sem = semaphores_[static_cast<size_t>(kind)];
    if (device_ == VK_NULL_HANDLE || sem == VK_NULL_HANDLE) {
        return 0;
    }
    uint64_t val = 0;
    if (vkGetSemaphoreCounterValue) {
        vkGetSemaphoreCounterValue(device_, sem, &val);
    } else if (vkGetSemaphoreCounterValueKHR) {
        vkGetSemaphoreCounterValueKHR(device_, sem, &val);
    }
    return val;
}

bool TimelineQueueSync::WaitOnHost(QueueTimelineKind kind, uint64_t value, uint64_t timeout_ns) const noexcept {
    const VkSemaphore sem = semaphores_[static_cast<size_t>(kind)];
    if (device_ == VK_NULL_HANDLE || sem == VK_NULL_HANDLE) {
        return false;
    }
    VkSemaphoreWaitInfo wi{};
    wi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    wi.semaphoreCount = 1;
    wi.pSemaphores = &sem;
    wi.pValues = &value;
    if (vkWaitSemaphores) {
        return vkWaitSemaphores(device_, &wi, timeout_ns) == VK_SUCCESS;
    }
    if (vkWaitSemaphoresKHR) {
        return vkWaitSemaphoresKHR(device_, &wi, timeout_ns) == VK_SUCCESS;
    }
    return false;
}

VkResult TimelineQueueSync::Submit(QueueTimelineKind kind,
                                   VkQueue queue,
                                   VkCommandBuffer cmd,
                                   uint64_t wait_value,
                                   uint64_t signal_value) noexcept {
    const VkSemaphore sem = semaphores_[static_cast<size_t>(kind)];
    if (queue == VK_NULL_HANDLE || cmd == VK_NULL_HANDLE || sem == VK_NULL_HANDLE) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkSemaphoreSubmitInfo wait_info{};
    wait_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait_info.semaphore = sem;
    wait_info.value = wait_value;
    wait_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandBufferSubmitInfo cmd_info{};
    cmd_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmd_info.commandBuffer = cmd;

    VkSemaphoreSubmitInfo sig_info{};
    sig_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    sig_info.semaphore = sem;
    sig_info.value = signal_value;
    sig_info.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.waitSemaphoreInfoCount = (wait_value > 0) ? 1u : 0u;
    si.pWaitSemaphoreInfos = (wait_value > 0) ? &wait_info : nullptr;
    si.commandBufferInfoCount = 1u;
    si.pCommandBufferInfos = &cmd_info;
    si.signalSemaphoreInfoCount = 1u;
    si.pSignalSemaphoreInfos = &sig_info;

    if (vkQueueSubmit2) {
        return vkQueueSubmit2(queue, 1, &si, VK_NULL_HANDLE);
    }
    if (vkQueueSubmit2KHR) {
        return vkQueueSubmit2KHR(queue, 1, &si, VK_NULL_HANDLE);
    }
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

void ComputeTimeSlicer::BeginJob(const ComputeJobDesc& desc) noexcept {
    job_ = desc;
    completed_groups_x_ = 0;
    last_slice_groups_x_ = 0;
    slices_executed_ = 0;
    ms_per_group_ = (desc.total_groups_x > 0 && desc.estimated_total_ms > 0.0)
                        ? (desc.estimated_total_ms / static_cast<double>(desc.total_groups_x))
                        : 0.01;
}

bool ComputeTimeSlicer::NeedsTimeSlicing() const noexcept {
    return (!job_.has_dedicated_async_compute || job_.queue_preemption_latency_ms > 2.0) &&
           (job_.estimated_total_ms > job_.frame_budget_ms);
}

uint32_t ComputeTimeSlicer::ExecuteFrameSlice(VkCommandBuffer cmd,
                                              const DispatchSliceFn& dispatch_fn,
                                              double observed_last_slice_ms) noexcept {
    if (IsJobComplete()) {
        return 0;
    }
    if (observed_last_slice_ms > 0.0 && last_slice_groups_x_ > 0) {
        // Exponential moving average update of per-group cost
        const double observed_ms_per_group =
            observed_last_slice_ms / static_cast<double>(last_slice_groups_x_);
        ms_per_group_ = 0.5 * ms_per_group_ + 0.5 * observed_ms_per_group;
    }

    const uint32_t remaining = job_.total_groups_x - completed_groups_x_;
    uint32_t slice_count = remaining;
    if (NeedsTimeSlicing()) {
        const double safe_rate = std::max(ms_per_group_, 1e-6);
        const double raw_budget = std::floor(job_.frame_budget_ms / safe_rate);
        const double clamped_budget = std::clamp(
            std::isfinite(raw_budget) ? raw_budget : 1.0,
            1.0,
            static_cast<double>(UINT32_MAX));
        const uint32_t budgeted = static_cast<uint32_t>(clamped_budget);
        slice_count = std::max<uint32_t>(1u, std::min(remaining, budgeted));
    }

    if (dispatch_fn) {
        dispatch_fn(cmd, completed_groups_x_, slice_count, job_.groups_y, job_.groups_z);
    }
    completed_groups_x_ += slice_count;
    last_slice_groups_x_ = slice_count;
    ++slices_executed_;
    return slice_count;
}

} // namespace bluemeow::Rhi::Vulkan
