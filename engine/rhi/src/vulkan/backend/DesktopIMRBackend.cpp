#include "rhi/vulkan/backend/DesktopIMRBackend.hpp"

#include <array>
#include <cstdio>

namespace bluemeow::Rhi::Vulkan {

bool DesktopIMRBackend::Initialize(const VulkanLoader& loader) {
    device_ = loader.GetDevice();
    caps_ = loader.GetCapabilities();
    return device_ != VK_NULL_HANDLE && caps_.SupportsDesktopIMR();
}

void DesktopIMRBackend::Shutdown() {
    device_ = VK_NULL_HANDLE;
    active_rendering_ = false;
}

void DesktopIMRBackend::BeginFrame(VkCommandBuffer) {
    active_rendering_ = false;
}

void DesktopIMRBackend::EndFrame(VkCommandBuffer cmd) {
    if (active_rendering_) {
        EndPassSequence(cmd);
    }
}

void DesktopIMRBackend::BeginPassSequence(VkCommandBuffer cmd, const PassSequenceDesc& desc) {
    if (desc.color_attachments.empty() || (!vkCmdBeginRendering && !vkCmdBeginRenderingKHR)) {
        return;
    }

    std::array<VkRenderingAttachmentInfo, 8> color_infos{};
    const uint32_t count = static_cast<uint32_t>(
        desc.color_attachments.size() < color_infos.size() ? desc.color_attachments.size() : color_infos.size());

    for (uint32_t i = 0; i < count; ++i) {
        const auto& att = desc.color_attachments[i];
        color_infos[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        color_infos[i].imageView = att.view;
        color_infos[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color_infos[i].loadOp = att.load_op;
        color_infos[i].storeOp = att.store_op;
        color_infos[i].clearValue.color = att.clear_color;
    }

    VkRenderingInfo render_info{};
    render_info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    render_info.renderArea = VkRect2D{{0, 0}, desc.extent};
    render_info.layerCount = 1;
    render_info.colorAttachmentCount = count;
    render_info.pColorAttachments = color_infos.data();

    if (vkCmdBeginRendering) {
        vkCmdBeginRendering(cmd, &render_info);
        active_rendering_ = true;
    } else if (vkCmdBeginRenderingKHR) {
        vkCmdBeginRenderingKHR(cmd, &render_info);
        active_rendering_ = true;
    }
}

void DesktopIMRBackend::AdvanceSubpass(VkCommandBuffer,
                                       uint32_t,
                                       std::span<const uint32_t>,
                                       std::span<const uint32_t>) {
    // IMR executes separate passes via RenderGraph barriers; no local_read remapping needed.
}

void DesktopIMRBackend::EndPassSequence(VkCommandBuffer cmd) {
    if (active_rendering_) {
        if (vkCmdEndRendering) {
            vkCmdEndRendering(cmd);
        } else if (vkCmdEndRenderingKHR) {
            vkCmdEndRenderingKHR(cmd);
        }
        active_rendering_ = false;
    }
}

void DesktopIMRBackend::BindPipelineAndResources(VkCommandBuffer cmd, const ResourceBindDesc& desc) {
    if (desc.pipeline != VK_NULL_HANDLE) {
        vkCmdBindPipeline(cmd, desc.bind_point, desc.pipeline);
    }
    if (caps_.has_descriptor_buffer && desc.descriptor_buffer_addr != 0 &&
        desc.layout != VK_NULL_HANDLE &&
        vkCmdBindDescriptorBuffersEXT && vkCmdSetDescriptorBufferOffsetsEXT) {
        VkDescriptorBufferBindingInfoEXT binding_info{};
        binding_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_BUFFER_BINDING_INFO_EXT;
        binding_info.address = desc.descriptor_buffer_addr;
        binding_info.usage = desc.descriptor_buffer_usage;
        vkCmdBindDescriptorBuffersEXT(cmd, 1, &binding_info);
        vkCmdSetDescriptorBufferOffsetsEXT(
            cmd,
            desc.bind_point,
            desc.layout,
            desc.first_set,
            1,
            &desc.descriptor_buffer_index,
            &desc.descriptor_buffer_offset);
    } else if (desc.descriptor_set != VK_NULL_HANDLE && desc.layout != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, desc.bind_point, desc.layout, desc.first_set, 1, &desc.descriptor_set, 0, nullptr);
    }
}

void DesktopIMRBackend::DrawIndexedIndirectBatch(VkCommandBuffer cmd,
                                                 VkBuffer indirect_buffer,
                                                 VkDeviceSize indirect_offset,
                                                 VkBuffer count_buffer,
                                                 VkDeviceSize count_offset,
                                                 uint32_t max_draw_count,
                                                 uint32_t stride) {
    if (vkCmdDrawIndexedIndirectCount) {
        vkCmdDrawIndexedIndirectCount(
            cmd, indirect_buffer, indirect_offset, count_buffer, count_offset, max_draw_count, stride);
    } else if (vkCmdDrawIndexedIndirectCountKHR) {
        vkCmdDrawIndexedIndirectCountKHR(
            cmd, indirect_buffer, indirect_offset, count_buffer, count_offset, max_draw_count, stride);
    } else if (count_buffer != VK_NULL_HANDLE) {
        std::fprintf(stderr,
                     "[DesktopIMRBackend] vkCmdDrawIndexedIndirectCount unavailable; skipping indirect batch draw.\n");
    } else if (vkCmdDrawIndexedIndirect) {
        vkCmdDrawIndexedIndirect(cmd, indirect_buffer, indirect_offset, max_draw_count, stride);
    }
}

} // namespace bluemeow::Rhi::Vulkan
