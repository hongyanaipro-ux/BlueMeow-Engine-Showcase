#pragma once

#include "lfm3_runtime_types.hpp"

#include <cstdint>
#include <vector>

namespace lfm3_runtime {

enum class DeviceTier : uint8_t {
    Desktop256K = 0,
    Mobile32K   = 1
};

struct KvEvictionStats {
    uint32_t turns_processed{0};
    uint32_t multimodal_tokens_evicted{0};
    uint32_t text_tokens_shifted{0};
    llama_pos current_pos_max{-1};
    double last_evict_ms{0.0};
};

class KvEvictor {
public:
    static llama_context_params BuildTierContextParams(
        DeviceTier tier,
        int32_t n_threads = 8,
        int32_t n_batch = 128,
        bool use_gpu = true) noexcept;

    // Burn-after-reading: removes multimodal KV span [mm_pos_start, mm_pos_end)
    // and compresses subsequent RoPE positions via llama_memory_seq_add.
    // Must be called after at least 1 assistant token is decoded past mm_pos_end
    // so recurrent ShortConv state remains valid.
    [[nodiscard]] RuntimeResult<void> EvictMultimodalSpan(
        llama_context* ctx,
        llama_seq_id seq_id,
        llama_pos mm_pos_start,
        llama_pos mm_pos_end,
        llama_pos& io_n_past) noexcept;

    // Budget-driven eviction: keeps at most target_max_tokens by trimming oldest
    // non-system KV entries [keep_prefix, keep_prefix + excess) and shifting RoPE positions.
    [[nodiscard]] RuntimeResult<uint32_t> EvictToBudget(
        llama_context* ctx,
        llama_seq_id seq_id,
        llama_pos target_max_tokens,
        llama_pos& io_n_past) noexcept;

    [[nodiscard]] const KvEvictionStats& Stats() const noexcept { return stats_; }
    void ResetStats() noexcept { stats_ = {}; }

private:
    KvEvictionStats stats_{};
};

} // namespace lfm3_runtime
