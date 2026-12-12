#pragma once

#include "rhi/vulkan/backend/IRenderBackend.hpp"

namespace bluemeow::Rhi::Vulkan {

/// @brief Path A (Desktop / IMR): GPU-driven bindless descriptor buffers + Compute IndirectCount.
class DesktopIMRBackend final : public IRenderBackend {
public:
    ~DesktopIMRBackend() override { Shutdown(); }

    [[nodiscard]] RenderPathTier GetTier() const noexcept override { return RenderPathTier::DesktopIMR; }
    [[nodiscard]] const char* GetName() const noexcept override { return "DesktopIMRBackend"; }
    [[nodiscard]] bool UsesLocalReadTileMerge() const noexcept override { return false; }

    bool Initialize(const VulkanLoader& loader) override;
    void Shutdown() override;

    void BeginFrame(VkCommandBuffer cmd) override;
    void EndFrame(VkCommandBuffer cmd) override;

    void BeginPassSequence(VkCommandBuffer cmd, const PassSequenceDesc& desc) override;
    void AdvanceSubpass(VkCommandBuffer cmd,
                        uint32_t subpass_index,
                        std::span<const uint32_t> color_locations,
                        std::span<const uint32_t> input_attachment_indices) override;
    void EndPassSequence(VkCommandBuffer cmd) override;

    void BindPipelineAndResources(VkCommandBuffer cmd, const ResourceBindDesc& desc) override;

    void DrawIndexedIndirectBatch(VkCommandBuffer cmd,
                                  VkBuffer indirect_buffer,
                                  VkDeviceSize indirect_offset,
                                  VkBuffer count_buffer,
                                  VkDeviceSize count_offset,
                                  uint32_t max_draw_count,
                                  uint32_t stride) override;

private:
    VkDevice device_{VK_NULL_HANDLE};
    DeviceCapabilities caps_{};
    bool active_rendering_{false};
};

} // namespace bluemeow::Rhi::Vulkan
