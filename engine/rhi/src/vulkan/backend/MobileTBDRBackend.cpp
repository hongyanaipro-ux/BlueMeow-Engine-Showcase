#include "rhi/vulkan/backend/MobileTBDRBackend.hpp"
#include "rhi/vulkan/backend/DesktopIMRBackend.hpp"

#include <cstdio>

namespace bluemeow::Rhi::Vulkan {

bool MobileTBDRBackend::Initialize(const VulkanLoader& loader) {
    device_ = loader.GetDevice();
    caps_ = loader.GetCapabilities();
    if (device_ == VK_NULL_HANDLE || !caps_.MeetsBaseline()) {
        return false;
    }
    // Only enable local_read tile-merging if both the capability flag AND function pointers are loaded.
    use_local_read_ = caps_.has_dynamic_rendering_local_read &&
                      (vkCmdSetRenderingAttachmentLocationsKHR != nullptr);
    return true;
}

void MobileTBDRBackend::Shutdown() {
    device_ = VK_NULL_HANDLE;
    use_local_read_ = false;
    active_rendering_ = false;
    cached_attachment_count_ = 0;
}

void MobileTBDRBackend::BeginFrame(VkCommandBuffer) {
    active_rendering_ = false;
    cached_attachment_count_ = 0;
}

void MobileTBDRBackend::EndFrame(VkCommandBuffer cmd) {
    if (active_rendering_) {
        EndPassSequence(cmd);
    }
}

void MobileTBDRBackend::BeginSinglePass(VkCommandBuffer cmd,
                                        const AttachmentTargetDesc& target,
                                        VkExtent2D extent) {
    VkRenderingAttachmentInfo color_info{};
    color_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color_info.imageView = target.view;
    color_info.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color_info.loadOp = target.load_op;
    color_info.storeOp = target.store_op;
    color_info.clearValue.color = target.clear_color;

    VkRenderingInfo render_info{};
    render_info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    render_info.renderArea = VkRect2D{{0, 0}, extent};
    render_info.layerCount = 1;
    render_info.colorAttachmentCount = 1;
    render_info.pColorAttachments = &color_info;

    if (vkCmdBeginRendering) {
        vkCmdBeginRendering(cmd, &render_info);
        active_rendering_ = true;
    } else if (vkCmdBeginRenderingKHR) {
        vkCmdBeginRenderingKHR(cmd, &render_info);
        active_rendering_ = true;
    }
}

void MobileTBDRBackend::BeginPassSequence(VkCommandBuffer cmd, const PassSequenceDesc& desc) {
    if (desc.color_attachments.empty()) {
        return;
    }
    current_extent_ = desc.extent;
    cached_attachment_count_ = static_cast<uint32_t>(
        desc.color_attachments.size() < cached_attachments_.size()
            ? desc.color_attachments.size()
            : cached_attachments_.size());
    for (uint32_t i = 0; i < cached_attachment_count_; ++i) {
        cached_attachments_[i] = desc.color_attachments[i];
    }

    if (use_local_read_) {
        // Merged tile-memory Dynamic Rendering block for all attachments in the sequence
        std::array<VkRenderingAttachmentInfo, 8> color_infos{};
        for (uint32_t i = 0; i < cached_attachment_count_; ++i) {
            const auto& att = cached_attachments_[i];
            color_infos[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color_infos[i].imageView = att.view;
            color_infos[i].imageLayout = VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR;
            color_infos[i].loadOp = att.load_op;
            color_infos[i].storeOp = att.is_transient_local ? VK_ATTACHMENT_STORE_OP_DONT_CARE : att.store_op;
            color_infos[i].clearValue.color = att.clear_color;
        }
        VkRenderingInfo render_info{};
        render_info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        render_info.renderArea = VkRect2D{{0, 0}, desc.extent};
        render_info.layerCount = 1;
        render_info.colorAttachmentCount = cached_attachment_count_;
        render_info.pColorAttachments = color_infos.data();

        if (vkCmdBeginRendering) {
            vkCmdBeginRendering(cmd, &render_info);
            active_rendering_ = true;
        } else if (vkCmdBeginRenderingKHR) {
            vkCmdBeginRenderingKHR(cmd, &render_info);
            active_rendering_ = true;
        }
    } else {
        // Fallback path: start only the first pass; subsequent AdvanceSubpass() calls
        // close the previous pass, insert an explicit barrier, and open the next pass.
        BeginSinglePass(cmd, cached_attachments_[0], current_extent_);
    }
}

void MobileTBDRBackend::AdvanceSubpass(VkCommandBuffer cmd,
                                       uint32_t subpass_index,
                                       std::span<const uint32_t> color_locations,
                                       std::span<const uint32_t> input_attachment_indices) {
    if (use_local_read_) {
        // Keep pixels on-chip in tile memory via local_read barrier + location remapping
        VkMemoryBarrier2 tile_barrier{};
        tile_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        tile_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        tile_barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        tile_barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        tile_barrier.dstAccessMask = VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT |
                                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;

        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &tile_barrier;

        if (vkCmdPipelineBarrier2) {
            vkCmdPipelineBarrier2(cmd, &dep);
        } else if (vkCmdPipelineBarrier2KHR) {
            vkCmdPipelineBarrier2KHR(cmd, &dep);
        }

        if (vkCmdSetRenderingAttachmentLocationsKHR && !color_locations.empty()) {
            VkRenderingAttachmentLocationInfoKHR loc_info{};
            loc_info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_LOCATION_INFO_KHR;
            loc_info.colorAttachmentCount = static_cast<uint32_t>(color_locations.size());
            loc_info.pColorAttachmentLocations = color_locations.data();
            vkCmdSetRenderingAttachmentLocationsKHR(cmd, &loc_info);
        }

        if (vkCmdSetRenderingInputAttachmentIndicesKHR && !input_attachment_indices.empty()) {
            VkRenderingInputAttachmentIndexInfoKHR input_info{};
            input_info.sType = VK_STRUCTURE_TYPE_RENDERING_INPUT_ATTACHMENT_INDEX_INFO_KHR;
            input_info.colorAttachmentCount = static_cast<uint32_t>(input_attachment_indices.size());
            input_info.pColorAttachmentInputIndices = input_attachment_indices.data();
            vkCmdSetRenderingInputAttachmentIndicesKHR(cmd, &input_info);
        }
    } else {
        // Standard multi-pass fallback when local_read is not supported
        if (subpass_index >= cached_attachment_count_) {
            return;
        }
        EndPassSequence(cmd);

        if (subpass_index > 0 && subpass_index - 1 < cached_attachment_count_) {
            const VkImage prev_image = cached_attachments_[subpass_index - 1].image;
            if (prev_image != VK_NULL_HANDLE) {
                VkImageMemoryBarrier2 img_barrier{};
                img_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                img_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                img_barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                img_barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
                img_barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
                img_barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                img_barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                img_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                img_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                img_barrier.image = prev_image;
                img_barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

                VkDependencyInfo dep{};
                dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
                dep.imageMemoryBarrierCount = 1;
                dep.pImageMemoryBarriers = &img_barrier;
                if (vkCmdPipelineBarrier2) {
                    vkCmdPipelineBarrier2(cmd, &dep);
                } else if (vkCmdPipelineBarrier2KHR) {
                    vkCmdPipelineBarrier2KHR(cmd, &dep);
                }
            }
        }

        if (subpass_index < cached_attachment_count_) {
            BeginSinglePass(cmd, cached_attachments_[subpass_index], current_extent_);
        }
    }
}

void MobileTBDRBackend::EndPassSequence(VkCommandBuffer cmd) {
    if (active_rendering_) {
        if (vkCmdEndRendering) {
            vkCmdEndRendering(cmd);
        } else if (vkCmdEndRenderingKHR) {
            vkCmdEndRenderingKHR(cmd);
        }
        active_rendering_ = false;
    }
}

void MobileTBDRBackend::BindPipelineAndResources(VkCommandBuffer cmd, const ResourceBindDesc& desc) {
    if (desc.pipeline != VK_NULL_HANDLE) {
        vkCmdBindPipeline(cmd, desc.bind_point, desc.pipeline);
    }
    if (desc.descriptor_set != VK_NULL_HANDLE && desc.layout != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(
            cmd, desc.bind_point, desc.layout, desc.first_set, 1, &desc.descriptor_set, 0, nullptr);
    }
}

void MobileTBDRBackend::DrawIndexedIndirectBatch(VkCommandBuffer cmd,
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
        // Without a count command the draw count cannot be read on-device; drawing
        // max_draw_count records could read past the indirect buffer.
        std::fprintf(stderr,
                     "[MobileTBDRBackend] vkCmdDrawIndexedIndirectCount unavailable; skipping indirect batch draw.\n");
    } else if (vkCmdDrawIndexedIndirect) {
        vkCmdDrawIndexedIndirect(cmd, indirect_buffer, indirect_offset, max_draw_count, stride);
    }
}

std::unique_ptr<IRenderBackend> CreateRenderBackend(const VulkanLoader& loader) {
    if (loader.GetSelectedTier() == RenderPathTier::DesktopIMR &&
        loader.GetCapabilities().SupportsDesktopIMR()) {
        auto backend = std::make_unique<DesktopIMRBackend>();
        if (backend->Initialize(loader)) {
            return backend;
        }
    }
    auto tbdr = std::make_unique<MobileTBDRBackend>();
    if (tbdr->Initialize(loader)) {
        return tbdr;
    }
    return nullptr;
}

} // namespace bluemeow::Rhi::Vulkan
