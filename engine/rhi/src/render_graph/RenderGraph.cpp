#include "rhi/render_graph/RenderGraph.hpp"

#include <algorithm>
#include <cstdio>
#include <queue>
#include <sstream>

namespace bluemeow::Rhi::RenderGraph {

namespace {

struct UsageSyncInfo {
    VkImageLayout layout;
    VkPipelineStageFlags2 stage;
    VkAccessFlags2 access;
    VkImageUsageFlags image_usage_bit;
};

UsageSyncInfo GetUsageSyncInfo(ResourceUsage usage, bool use_local_read) noexcept {
    switch (usage) {
    case ResourceUsage::Undefined:
        return {VK_IMAGE_LAYOUT_UNDEFINED,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                0,
                0};
    case ResourceUsage::ColorWrite:
        return {use_local_read ? VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
    case ResourceUsage::ShaderSampledRead:
        return {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_USAGE_SAMPLED_BIT};
    case ResourceUsage::InputAttachmentRead:
        return {use_local_read ? VK_IMAGE_LAYOUT_RENDERING_LOCAL_READ_KHR : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT,
                VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT};
    case ResourceUsage::ComputeStorageWrite:
        return {VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_IMAGE_USAGE_STORAGE_BIT};
    case ResourceUsage::ComputeStorageRead:
        return {VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                VK_IMAGE_USAGE_STORAGE_BIT};
    case ResourceUsage::TransferSrc:
        return {VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
    case ResourceUsage::TransferDst:
        return {VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT};
    case ResourceUsage::Present:
        return {VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                0,
                0};
    }
    return {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, 0};
}

bool IsWriteUsage(ResourceUsage u) noexcept {
    return u == ResourceUsage::ColorWrite ||
           u == ResourceUsage::ComputeStorageWrite ||
           u == ResourceUsage::TransferDst;
}

VkDeviceSize AlignUp(VkDeviceSize val, VkDeviceSize align) noexcept {
    return (align <= 1) ? val : ((val + align - 1) & ~(align - 1));
}

} // namespace

VkImage RenderGraphContext::GetImage(RgTextureHandle h) const noexcept {
    if (!h.IsValid()) {
        return VK_NULL_HANDLE;
    }
    if (h.id < imported_images_.size() && imported_images_[h.id] != VK_NULL_HANDLE) {
        return imported_images_[h.id];
    }
    if (h.id < textures_.size()) {
        return textures_[h.id].image;
    }
    return VK_NULL_HANDLE;
}

VkImageView RenderGraphContext::GetImageView(RgTextureHandle h) const noexcept {
    if (!h.IsValid()) {
        return VK_NULL_HANDLE;
    }
    if (h.id < imported_views_.size() && imported_views_[h.id] != VK_NULL_HANDLE) {
        return imported_views_[h.id];
    }
    if (h.id < textures_.size()) {
        return textures_[h.id].view;
    }
    return VK_NULL_HANDLE;
}

RenderGraph::~RenderGraph() {
    Reset();
}

namespace {

[[nodiscard]] VkImageAspectFlags AspectMaskForFormat(VkFormat fmt) noexcept {
    switch (fmt) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT:
        return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default:
        return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}

} // namespace

void RenderGraph::Reset() {
    if (owner_pool_ != nullptr) {
        ReleaseTransientResources(*owner_pool_);
    }
    texture_nodes_.clear();
    pass_nodes_.clear();
    output_targets_.clear();
    allocated_textures_.clear();
    imported_images_.clear();
    imported_views_.clear();
    transient_backing_block_ = VK_NULL_HANDLE;
    owner_pool_ = nullptr;
    stats_ = {};
}

RgTextureHandle RenderGraph::CreateTransientTexture(const RgTextureDesc& desc) {
    const uint32_t id = static_cast<uint32_t>(texture_nodes_.size());
    TextureNode node{};
    node.desc = desc;
    node.is_external = false;
    texture_nodes_.push_back(std::move(node));
    return RgTextureHandle{id};
}

RgTextureHandle RenderGraph::ImportExternalTexture(const std::string& name,
                                                   VkImage image,
                                                   VkImageView view,
                                                   VkFormat format,
                                                   VkExtent2D extent,
                                                   ResourceUsage initial_usage) {
    const uint32_t id = static_cast<uint32_t>(texture_nodes_.size());
    TextureNode node{};
    node.desc.name = name;
    node.desc.format = format;
    node.desc.extent = extent;
    node.is_external = true;
    node.external_image = image;
    node.external_view = view;
    node.initial_usage = initial_usage;
    texture_nodes_.push_back(std::move(node));
    return RgTextureHandle{id};
}

void RenderGraph::MarkOutput(RgTextureHandle texture) {
    if (texture.IsValid()) {
        output_targets_.push_back(texture);
    }
}

uint32_t RenderGraph::AddPass(const std::string& name,
                              std::vector<RgPassEdge> reads,
                              std::vector<RgPassEdge> writes,
                              ExecuteFn execute_fn) {
    const uint32_t pass_idx = static_cast<uint32_t>(pass_nodes_.size());
    PassNode node{};
    node.name = name;
    node.reads = std::move(reads);
    node.writes = std::move(writes);
    node.execute_fn = std::move(execute_fn);

    for (const auto& w : node.writes) {
        if (w.texture.id < texture_nodes_.size()) {
            texture_nodes_[w.texture.id].producer_pass = pass_idx;
        }
    }
    pass_nodes_.push_back(std::move(node));
    return pass_idx;
}

void RenderGraph::ReleaseTransientResources(Vulkan::VmaAllocatorPool& vma_pool) {
    for (auto& img : allocated_textures_) {
        if (img.image != VK_NULL_HANDLE || img.view != VK_NULL_HANDLE) {
            vma_pool.DestroyImage(img);
        }
    }
    allocated_textures_.clear();
    if (transient_backing_block_ != VK_NULL_HANDLE) {
        vma_pool.FreeTransientBackingBlock(transient_backing_block_);
    }
    owner_pool_ = nullptr;
}

bool RenderGraph::Compile(const Vulkan::VulkanLoader& loader,
                          Vulkan::VmaAllocatorPool& vma_pool,
                          const Vulkan::IRenderBackend* backend) {
    device_ = loader.GetDevice();
    if (device_ == VK_NULL_HANDLE) {
        return false;
    }
    ReleaseTransientResources(vma_pool);

    const bool use_local_read = backend && backend->UsesLocalReadTileMerge();
    const bool is_tbdr = backend && (backend->GetTier() == Vulkan::RenderPathTier::MobileTBDR);

    // 1. Dead-Pass Culling via reverse reachability from output_targets_
    for (auto& p : pass_nodes_) {
        p.culled = !output_targets_.empty();
        p.entry_barriers.clear();
        p.alias_barriers.clear();
    }
    if (!output_targets_.empty()) {
        std::vector<std::vector<uint32_t>> writers(texture_nodes_.size());
        for (uint32_t pidx = 0; pidx < pass_nodes_.size(); ++pidx) {
            for (const auto& w : pass_nodes_[pidx].writes) {
                if (w.texture.id < writers.size()) {
                    writers[w.texture.id].push_back(pidx);
                }
            }
        }

        std::queue<uint32_t> q;
        for (const auto& out_tex : output_targets_) {
            if (out_tex.id < writers.size() && !writers[out_tex.id].empty()) {
                const uint32_t prod = writers[out_tex.id].back();
                if (pass_nodes_[prod].culled) {
                    pass_nodes_[prod].culled = false;
                    q.push(prod);
                }
            }
        }
        while (!q.empty()) {
            const uint32_t pidx = q.front();
            q.pop();
            for (const auto& r : pass_nodes_[pidx].reads) {
                if (r.texture.id >= writers.size()) {
                    continue;
                }
                const auto& wlist = writers[r.texture.id];
                auto it = std::lower_bound(wlist.begin(), wlist.end(), pidx);
                if (it != wlist.begin()) {
                    const uint32_t prod = *(it - 1);
                    if (pass_nodes_[prod].culled) {
                        pass_nodes_[prod].culled = false;
                        q.push(prod);
                    }
                }
            }
        }
    }

    // 2. Assign active pass indices & compute resource [first_pass, last_pass] lifetimes
    uint32_t active_idx = 0;
    for (auto& p : pass_nodes_) {
        if (!p.culled) {
            p.active_order = active_idx++;
        }
    }
    stats_.total_passes = static_cast<uint32_t>(pass_nodes_.size());
    stats_.active_passes = active_idx;
    stats_.culled_passes = stats_.total_passes - stats_.active_passes;

    for (auto& tex : texture_nodes_) {
        tex.first_pass = UINT32_MAX;
        tex.last_pass = 0;
        tex.used_in_active_pass = false;
        tex.tile_local_transient = false;
    }

    std::vector<VkImageUsageFlags> collected_usages(texture_nodes_.size(), 0);
    for (const auto& p : pass_nodes_) {
        if (p.culled) {
            continue;
        }
        auto touch = [&](const RgPassEdge& edge) {
            if (edge.texture.id >= texture_nodes_.size()) {
                return;
            }
            auto& tn = texture_nodes_[edge.texture.id];
            tn.used_in_active_pass = true;
            tn.first_pass = std::min(tn.first_pass, p.active_order);
            tn.last_pass = std::max(tn.last_pass, p.active_order);
            collected_usages[edge.texture.id] |= GetUsageSyncInfo(edge.usage, use_local_read).image_usage_bit;
        };
        for (const auto& r : p.reads) touch(r);
        for (const auto& w : p.writes) touch(w);
    }

    // 3. Query memory requirements for active transient textures & pack intervals (Aliasing)
    std::vector<uint32_t> transient_ids;
    VkDeviceSize unaliased_total = 0;
    VkDeviceSize max_transient_alignment = 65536;
    uint32_t common_mem_bits = 0xFFFFFFFFu;

    for (uint32_t tid = 0; tid < texture_nodes_.size(); ++tid) {
        auto& tn = texture_nodes_[tid];
        if (tn.is_external || !tn.used_in_active_pass) {
            continue;
        }
        if (is_tbdr && use_local_read && tn.first_pass == tn.last_pass) {
            tn.tile_local_transient = true;
        }

        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = tn.desc.format;
        ci.extent = {tn.desc.extent.width, tn.desc.extent.height, 1};
        ci.mipLevels = tn.desc.mip_levels;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = collected_usages[tid] | tn.desc.extra_usage;
        if (ci.usage == 0) {
            ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        }
        if (tn.tile_local_transient) {
            constexpr VkImageUsageFlags kAllowedTransientBits =
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            if ((ci.usage & ~kAllowedTransientBits) == 0) {
                ci.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            } else {
                tn.tile_local_transient = false;
            }
        }
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImage probe_img = VK_NULL_HANDLE;
        if (vkCreateImage(device_, &ci, nullptr, &probe_img) != VK_SUCCESS) {
            return false;
        }
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device_, probe_img, &req);
        vkDestroyImage(device_, probe_img, nullptr);

        tn.size_bytes = req.size;
        tn.alignment = std::max<VkDeviceSize>(64, req.alignment);
        max_transient_alignment = std::max(max_transient_alignment, tn.alignment);
        tn.memory_type_bits = req.memoryTypeBits;
        common_mem_bits &= req.memoryTypeBits;
        unaliased_total += AlignUp(req.size, tn.alignment);
        transient_ids.push_back(tid);
    }

    // Greedy interval coloring for non-overlapping [first_pass, last_pass] lifetimes
    std::sort(transient_ids.begin(), transient_ids.end(), [&](uint32_t a, uint32_t b) {
        if (texture_nodes_[a].first_pass != texture_nodes_[b].first_pass) {
            return texture_nodes_[a].first_pass < texture_nodes_[b].first_pass;
        }
        return texture_nodes_[a].size_bytes > texture_nodes_[b].size_bytes;
    });

    struct PlacedInterval {
        uint32_t first_pass;
        uint32_t last_pass;
        VkDeviceSize start;
        VkDeviceSize end;
    };
    std::vector<PlacedInterval> placed;
    VkDeviceSize aliased_total = 0;

    for (uint32_t tid : transient_ids) {
        auto& tn = texture_nodes_[tid];
        VkDeviceSize candidate = 0;
        bool found = false;
        while (!found) {
            candidate = AlignUp(candidate, tn.alignment);
            const VkDeviceSize cand_end = candidate + tn.size_bytes;
            bool conflict = false;
            for (const auto& p : placed) {
                const bool time_overlap = !(tn.last_pass < p.first_pass || tn.first_pass > p.last_pass);
                const bool mem_overlap = !(cand_end <= p.start || candidate >= p.end);
                if (time_overlap && mem_overlap) {
                    candidate = p.end;
                    conflict = true;
                    break;
                }
            }
            if (!conflict) {
                found = true;
            }
        }
        tn.alias_offset = candidate;
        placed.push_back(PlacedInterval{tn.first_pass, tn.last_pass, candidate, candidate + tn.size_bytes});
        aliased_total = std::max(aliased_total, candidate + tn.size_bytes);
    }

    stats_.unaliased_transient_bytes = unaliased_total;
    stats_.aliased_transient_bytes = aliased_total;
    stats_.reduction_percent = (unaliased_total > 0)
                                   ? (100.0 * (static_cast<double>(unaliased_total) - static_cast<double>(aliased_total)) /
                                      static_cast<double>(unaliased_total))
                                   : 0.0;
    stats_.aliasing_map.clear();

    // 4. Allocate single TransientAliasPool backing block and bind aliased VkImages + VkImageViews
    allocated_textures_.resize(texture_nodes_.size());
    imported_images_.assign(texture_nodes_.size(), VK_NULL_HANDLE);
    imported_views_.assign(texture_nodes_.size(), VK_NULL_HANDLE);

    if (aliased_total > 0) {
        if (common_mem_bits == 0) {
            std::fprintf(stderr, "[RenderGraph] No common memory type available for transient aliasing.\n");
            return false;
        }
        transient_backing_block_ =
            vma_pool.AllocateTransientBackingBlock(aliased_total, common_mem_bits, max_transient_alignment);
        if (transient_backing_block_ == VK_NULL_HANDLE) {
            return false;
        }
        owner_pool_ = &vma_pool;
    }

    for (uint32_t tid = 0; tid < texture_nodes_.size(); ++tid) {
        const auto& tn = texture_nodes_[tid];
        if (tn.is_external) {
            imported_images_[tid] = tn.external_image;
            imported_views_[tid] = tn.external_view;
            continue;
        }
        if (!tn.used_in_active_pass) {
            continue;
        }

        VkImageCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = tn.desc.format;
        ci.extent = {tn.desc.extent.width, tn.desc.extent.height, 1};
        ci.mipLevels = tn.desc.mip_levels;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = collected_usages[tid] | tn.desc.extra_usage;
        if (ci.usage == 0) {
            ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        }
        if (tn.tile_local_transient) {
            constexpr VkImageUsageFlags kAllowedTransientBits =
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
                VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            if ((ci.usage & ~kAllowedTransientBits) == 0) {
                ci.usage |= VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
            }
        }
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        if (!vma_pool.CreateAliasedImage(transient_backing_block_, tn.alias_offset, ci, allocated_textures_[tid])) {
            return false;
        }

        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = allocated_textures_[tid].image;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = tn.desc.format;
        vci.subresourceRange = {AspectMaskForFormat(tn.desc.format), 0, tn.desc.mip_levels, 0, 1};
        if (vkCreateImageView(device_, &vci, nullptr, &allocated_textures_[tid].view) != VK_SUCCESS) {
            return false;
        }

        stats_.aliasing_map.push_back(RgAliasingEntry{
            tn.desc.name,
            tn.first_pass,
            tn.last_pass,
            tn.alias_offset,
            tn.size_bytes,
            tn.tile_local_transient});
    }

    // 5. Automatic Barrier Synthesis (batched per pass boundary)
    struct TrackedState {
        VkImageLayout layout{VK_IMAGE_LAYOUT_UNDEFINED};
        VkPipelineStageFlags2 stage{VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT};
        VkAccessFlags2 access{0};
        bool initialized{false};
    };
    std::vector<TrackedState> states(texture_nodes_.size());
    for (uint32_t tid = 0; tid < texture_nodes_.size(); ++tid) {
        if (texture_nodes_[tid].is_external) {
            const auto info = GetUsageSyncInfo(texture_nodes_[tid].initial_usage, use_local_read);
            states[tid] = {info.layout, info.stage, info.access, info.layout != VK_IMAGE_LAYOUT_UNDEFINED};
        }
    }

    // Track if a pass introduces an aliased resource whose offset was previously used
    for (auto& p : pass_nodes_) {
        if (p.culled) {
            continue;
        }
        auto emit_barrier = [&](const RgPassEdge& edge) {
            if (edge.texture.id >= texture_nodes_.size()) {
                return;
            }
            const uint32_t tid = edge.texture.id;
            const VkImage img = texture_nodes_[tid].is_external
                                    ? imported_images_[tid]
                                    : allocated_textures_[tid].image;
            if (img == VK_NULL_HANDLE) {
                return;
            }
            const auto dst = GetUsageSyncInfo(edge.usage, use_local_read);
            auto& st = states[tid];

            const bool needs_layout = (st.layout != dst.layout);
            const bool needs_sync = IsWriteUsage(edge.usage) || (st.access != 0);
            if (needs_layout || needs_sync) {
                VkImageMemoryBarrier2 b{};
                b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                b.srcStageMask = st.stage;
                b.srcAccessMask = st.access;
                b.dstStageMask = dst.stage;
                b.dstAccessMask = dst.access;
                b.oldLayout = st.layout;
                b.newLayout = dst.layout;
                b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img;
                b.subresourceRange = {AspectMaskForFormat(texture_nodes_[tid].desc.format), 0, texture_nodes_[tid].desc.mip_levels, 0, 1};
                p.entry_barriers.push_back(b);

                // If transitioning from UNDEFINED on an aliased transient resource, add a full
                // memory alias barrier and order the image transition after prior aliased writes.
                if (!texture_nodes_[tid].is_external && st.layout == VK_IMAGE_LAYOUT_UNDEFINED && p.active_order > 0) {
                    p.entry_barriers.back().srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                    p.entry_barriers.back().srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
                    VkMemoryBarrier2 mb{};
                    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
                    mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                    mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
                    mb.dstStageMask = dst.stage;
                    mb.dstAccessMask = dst.access;
                    p.alias_barriers.push_back(mb);
                }
            }
            st.layout = dst.layout;
            st.stage = dst.stage;
            st.access = dst.access;
            st.initialized = true;
        };

        for (const auto& r : p.reads) emit_barrier(r);
        for (const auto& w : p.writes) emit_barrier(w);
    }

    return true;
}

void RenderGraph::Execute(VkCommandBuffer cmd) {
    RenderGraphContext ctx(allocated_textures_, imported_images_, imported_views_);
    for (const auto& p : pass_nodes_) {
        if (p.culled) {
            continue;
        }
        if (!p.entry_barriers.empty() || !p.alias_barriers.empty()) {
            VkDependencyInfo dep{};
            dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.memoryBarrierCount = static_cast<uint32_t>(p.alias_barriers.size());
            dep.pMemoryBarriers = p.alias_barriers.empty() ? nullptr : p.alias_barriers.data();
            dep.imageMemoryBarrierCount = static_cast<uint32_t>(p.entry_barriers.size());
            dep.pImageMemoryBarriers = p.entry_barriers.empty() ? nullptr : p.entry_barriers.data();
            if (vkCmdPipelineBarrier2) {
                vkCmdPipelineBarrier2(cmd, &dep);
            } else if (vkCmdPipelineBarrier2KHR) {
                vkCmdPipelineBarrier2KHR(cmd, &dep);
            }
        }
        if (p.execute_fn) {
            p.execute_fn(cmd, ctx);
        }
    }
}

std::string RenderGraph::DumpExecutionPlanAndAliasingMap() const {
    std::ostringstream oss;
    oss << "=== RenderGraph Execution Plan ===\n";
    oss << "Passes: total=" << stats_.total_passes
        << ", active=" << stats_.active_passes
        << ", culled=" << stats_.culled_passes << "\n";
    for (size_t i = 0; i < pass_nodes_.size(); ++i) {
        const auto& p = pass_nodes_[i];
        oss << "  [" << i << "] " << p.name
            << (p.culled ? " (CULLED)" : " (ACTIVE)")
            << " barriers=" << p.entry_barriers.size() << "\n";
    }
    oss << "=== Transient Memory Aliasing Map ===\n";
    oss << "Unaliased=" << stats_.unaliased_transient_bytes
        << " B, Aliased=" << stats_.aliased_transient_bytes
        << " B, Reduction=" << stats_.reduction_percent << "%\n";
    for (const auto& e : stats_.aliasing_map) {
        oss << "  - " << e.resource_name
            << " passes=[" << e.first_pass << ".." << e.last_pass << "]"
            << " offset=" << e.offset_bytes
            << " size=" << e.size_bytes
            << (e.is_transient_tile_local ? " [TILE_LOCAL]" : "") << "\n";
    }
    return oss.str();
}

VkImage RenderGraph::GetTextureImage(RgTextureHandle h) const noexcept {
    if (!h.IsValid()) return VK_NULL_HANDLE;
    if (h.id < imported_images_.size() && imported_images_[h.id] != VK_NULL_HANDLE) {
        return imported_images_[h.id];
    }
    if (h.id < allocated_textures_.size()) {
        return allocated_textures_[h.id].image;
    }
    return VK_NULL_HANDLE;
}

VkImageView RenderGraph::GetTextureView(RgTextureHandle h) const noexcept {
    if (!h.IsValid()) return VK_NULL_HANDLE;
    if (h.id < imported_views_.size() && imported_views_[h.id] != VK_NULL_HANDLE) {
        return imported_views_[h.id];
    }
    if (h.id < allocated_textures_.size()) {
        return allocated_textures_[h.id].view;
    }
    return VK_NULL_HANDLE;
}

} // namespace bluemeow::Rhi::RenderGraph
