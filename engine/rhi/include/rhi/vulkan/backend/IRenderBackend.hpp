#pragma once

#include "rhi/vulkan/loader/VulkanLoader.hpp"

#include <cstdint>
#include <memory>
#include <span>

namespace bluemeow::Rhi::Vulkan {

struct AttachmentTargetDesc {
    VkImage image{VK_NULL_HANDLE};
    VkImageView view{VK_NULL_HANDLE};
    VkFormat format{VK_FORMAT_B8G8R8A8_UNORM};
    VkAttachmentLoadOp load_op{VK_ATTACHMENT_LOAD_OP_CLEAR};
    VkAttachmentStoreOp store_op{VK_ATTACHMENT_STORE_OP_STORE};
    VkClearColorValue clear_color{{0.0f, 0.0f, 0.0f, 1.0f}};
    bool is_transient_local{false};
};

struct PassSequenceDesc {
    VkExtent2D extent{1280, 720};
    std::span<const AttachmentTargetDesc> color_attachments{};
    uint32_t subpass_count{1};
};

struct ResourceBindDesc {
    VkPipelineBindPoint bind_point{VK_PIPELINE_BIND_POINT_GRAPHICS};
    VkPipeline pipeline{VK_NULL_HANDLE};
    VkPipelineLayout layout{VK_NULL_HANDLE};

    // Path A (IMR): Descriptor Buffer binding
    VkDeviceAddress descriptor_buffer_addr{0};
    uint32_t descriptor_buffer_index{0};
    VkDeviceSize descriptor_buffer_offset{0};
    // Must match the usage flags the descriptor buffer was created with.
    VkBufferUsageFlags descriptor_buffer_usage{
        VK_BUFFER_USAGE_RESOURCE_DESCRIPTOR_BUFFER_BIT_EXT | VK_BUFFER_USAGE_SAMPLER_DESCRIPTOR_BUFFER_BIT_EXT};

    // Path B (TBDR): Traditional VkDescriptorSet binding
    VkDescriptorSet descriptor_set{VK_NULL_HANDLE};
    uint32_t first_set{0};
};

class IRenderBackend {
public:
    virtual ~IRenderBackend() = default;

    [[nodiscard]] virtual RenderPathTier GetTier() const noexcept = 0;
    [[nodiscard]] virtual const char* GetName() const noexcept = 0;
    [[nodiscard]] virtual bool UsesLocalReadTileMerge() const noexcept = 0;

    virtual bool Initialize(const VulkanLoader& loader) = 0;
    virtual void Shutdown() = 0;

    virtual void BeginFrame(VkCommandBuffer cmd) = 0;
    virtual void EndFrame(VkCommandBuffer cmd) = 0;

    virtual void BeginPassSequence(VkCommandBuffer cmd, const PassSequenceDesc& desc) = 0;
    virtual void AdvanceSubpass(VkCommandBuffer cmd,
                                uint32_t subpass_index,
                                std::span<const uint32_t> color_locations,
                                std::span<const uint32_t> input_attachment_indices) = 0;
    virtual void EndPassSequence(VkCommandBuffer cmd) = 0;

    virtual void BindPipelineAndResources(VkCommandBuffer cmd, const ResourceBindDesc& desc) = 0;

    virtual void DrawIndexedIndirectBatch(VkCommandBuffer cmd,
                                          VkBuffer indirect_buffer,
                                          VkDeviceSize indirect_offset,
                                          VkBuffer count_buffer,
                                          VkDeviceSize count_offset,
                                          uint32_t max_draw_count,
                                          uint32_t stride) = 0;
};

[[nodiscard]] std::unique_ptr<IRenderBackend> CreateRenderBackend(const VulkanLoader& loader);

} // namespace bluemeow::Rhi::Vulkan
