#pragma once

#include "rhi/vulkan/backend/IRenderBackend.hpp"

#include <array>

namespace bluemeow::Rhi::Vulkan {

/// @brief Path B (Mobile / TBDR): Tile-memory zero-DRAM-roundtrip pipeline.
///        Uses VK_KHR_dynamic_rendering_local_read when supported, and cleanly falls back
///        to standard multi-pass dynamic rendering with explicit barriers on devices without local_read.
class MobileTBDRBackend final : public IRenderBackend {
public:
    ~MobileTBDRBackend() override { Shutdown(); }

    [[nodiscard]] RenderPathTier GetTier() const noexcept override { return RenderPathTier::MobileTBDR; }
    [[nodiscard]] const char* GetName() const noexcept override { return "MobileTBDRBackend"; }
    [[nodiscard]] bool UsesLocalReadTileMerge() const noexcept override { return use_local_read_; }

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
    void BeginSinglePass(VkCommandBuffer cmd, const AttachmentTargetDesc& target, VkExtent2D extent);

    VkDevice device_{VK_NULL_HANDLE};
    DeviceCapabilities caps_{};
    bool use_local_read_{false};
    bool active_rendering_{false};
    VkExtent2D current_extent_{};
    std::array<AttachmentTargetDesc, 8> cached_attachments_{};
    uint32_t cached_attachment_count_{0};
};

} // namespace bluemeow::Rhi::Vulkan
