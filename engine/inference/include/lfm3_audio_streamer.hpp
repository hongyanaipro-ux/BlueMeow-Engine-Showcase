#pragma once

#include "lfm3_lora_pool.hpp"
#include "lfm3_runtime_types.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

namespace lfm3_runtime {

// Lock-free SPSC ring buffer for Thread A -> Thread B streaming.
// Producer-only writes write_idx_; consumer-only writes read_idx_.
// Requires T to be default-constructible and move-assignable (std::vector<Capacity> pre-allocates).
template <typename T, size_t Capacity>
class LockFreeSpscQueue {
    static_assert((Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2");
    static constexpr size_t kCacheLineBytes = 64;
    static_assert(sizeof(std::atomic<size_t>) < kCacheLineBytes,
                  "atomic<size_t> must be smaller than cache line for padding");

public:
    LockFreeSpscQueue() : buffer_(Capacity) {}

    bool TryPush(T&& item) noexcept {
        const size_t w = write_idx_.load(std::memory_order_relaxed);
        const size_t next_w = (w + 1) & (Capacity - 1);
        if (next_w == read_idx_.load(std::memory_order_acquire)) {
            return false;
        }
        buffer_[w] = std::move(item);
        write_idx_.store(next_w, std::memory_order_release);
        return true;
    }

    bool TryPop(T& out) noexcept {
        const size_t r = read_idx_.load(std::memory_order_relaxed);
        if (r == write_idx_.load(std::memory_order_acquire)) {
            return false;
        }
        out = std::move(buffer_[r]);
        read_idx_.store((r + 1) & (Capacity - 1), std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool Empty() const noexcept {
        return read_idx_.load(std::memory_order_acquire) == write_idx_.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool Full() const noexcept {
        const size_t w = write_idx_.load(std::memory_order_acquire);
        const size_t next_w = (w + 1) & (Capacity - 1);
        return next_w == read_idx_.load(std::memory_order_acquire);
    }

    // Must only be called when both producer and consumer are idle (e.g. after worker join).
    void ResetWhenIdle() noexcept {
        write_idx_.store(0, std::memory_order_release);
        read_idx_.store(0, std::memory_order_release);
    }

private:
    std::atomic<size_t> write_idx_{0};
    uint8_t write_pad_[kCacheLineBytes - sizeof(std::atomic<size_t>)]{};
    std::atomic<size_t> read_idx_{0};
    uint8_t read_pad_[kCacheLineBytes - sizeof(std::atomic<size_t>)]{};
    std::vector<T> buffer_;
};

struct SpeechFramePacket {
    uint32_t speech_token_idx{0};
    llama_pos kv_pos{0};
    llama_token token_id{LLAMA_TOKEN_NULL};
    size_t cumulative_utf8_chars{0};
    std::array<float, kHiddenSize> conditioned_hidden{};
    std::shared_ptr<const SpeakerProfile> speaker;
    bool is_end_of_speech{false};
    uint64_t turn_epoch{0};
};

struct AudioTimelineEntry {
    uint32_t speech_token_idx{0};
    llama_pos kv_pos{0};
    size_t cumulative_utf8_chars{0};
    size_t pcm_sample_start{0};
    size_t pcm_sample_end{0};
};

struct LipSyncFrame {
    uint32_t frame_index_60fps{0};
    size_t sample_offset_24k{0};
    float rms_energy{0.0f};
    float mouth_openness{0.0f}; // 0.0f ~ 1.0f normalized envelope
};

inline constexpr size_t kJitterBufferWatermarkSamples = 1200; // 50 ms @ 24kHz

struct AudioBufferHealth {
    size_t watermark_samples{kJitterBufferWatermarkSamples};
    size_t buffered_samples{0};
    bool playback_gate_open{false};
    double prebuffer_ready_ms{0.0};
    bool thread_priority_elevated{false};
    float buffer_fill_ratio{0.0f};
};

using LipSyncCallback = void (*)(const LipSyncFrame& frame, void* user_data) noexcept;

class AudioStreamer {
public:
    AudioStreamer() = default;
    ~AudioStreamer() noexcept;

    AudioStreamer(const AudioStreamer&) = delete;
    AudioStreamer& operator=(const AudioStreamer&) = delete;

    [[nodiscard]] RuntimeResult<void> Initialize(mtmd_context* mctx) noexcept;
    void Shutdown() noexcept;

    void BeginTurn(std::chrono::steady_clock::time_point turn_t0, std::shared_ptr<const SpeakerProfile> profile) noexcept;
    bool EnqueuePacket(SpeechFramePacket&& pkt) noexcept;
    void FlushAndWait() noexcept;
    void AbortAndReset() noexcept;

    [[nodiscard]] double TimeToFirstAudioMs() const noexcept {
        return ttfa_ms_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::vector<float> SnapshotPcm() const noexcept;
    [[nodiscard]] size_t CopyPcmRange(size_t offset_samples, float* out_pcm, size_t max_samples) const noexcept;
    [[nodiscard]] std::vector<AudioTimelineEntry> SnapshotTimeline() const noexcept;
    [[nodiscard]] std::vector<LipSyncFrame> SnapshotLipSyncFrames() const noexcept;
    [[nodiscard]] size_t TotalPcmSamples() const noexcept {
        return total_pcm_samples_.load(std::memory_order_acquire);
    }
    [[nodiscard]] AudioBufferHealth GetBufferHealth() const noexcept;

    void SetLipSyncCallback(LipSyncCallback cb, void* user_data) noexcept;

private:
    static constexpr size_t kLipSyncHopSamples = 400; // 16.67ms @ 24kHz (60 FPS)
    struct EmitBatch {
        std::vector<LipSyncFrame> frames;
        LipSyncCallback cb{nullptr};
        void* ud{nullptr};
        uint64_t cb_gen{0};
    };

    void WorkerLoop(std::stop_token stoken) noexcept;
    void ShutdownFromExternalLocked(std::unique_lock<std::mutex>& lk) noexcept;
    [[nodiscard]] bool TryPushEpochLocked(std::unique_lock<std::mutex>& lk,
                                            SpeechFramePacket&& pkt,
                                            uint64_t epoch) noexcept;
    [[nodiscard]] EmitBatch ProcessPacket(const SpeechFramePacket& pkt, uint64_t work_epoch) noexcept;
    [[nodiscard]] EmitBatch FlushTail(uint64_t work_epoch) noexcept;
    [[nodiscard]] std::vector<LipSyncFrame> UpdateLipSyncLocked() noexcept;

    mtmd_context* mctx_{nullptr};
    mtmd_gen_state* gen_state_{nullptr};

    LockFreeSpscQueue<SpeechFramePacket, 256> queue_;
    std::jthread worker_;

    mutable std::mutex state_mutex_;
    std::condition_variable worker_cv_;
    std::condition_variable caller_cv_;
    uint64_t active_epoch_{0};
    uint64_t completed_epoch_{0};
    bool worker_busy_{false};
    bool callback_busy_{false};
    bool lifecycle_busy_{false};
    std::thread::id worker_thread_id_{};
    std::stop_source worker_stop_source_{std::nostopstate};

    std::atomic<bool> initialized_{false};
    std::atomic<uint64_t> producer_epoch_{0};
    std::atomic<uint64_t> callback_reg_gen_{0};
    std::atomic<bool> turn_active_{false};
    std::atomic<bool> turn_done_{true};
    std::atomic<bool> abort_flag_{false};
    std::atomic<double> ttfa_ms_{0.0};
    std::atomic<size_t> total_pcm_samples_{0};
    std::atomic<bool> playback_gate_open_{false};
    std::atomic<double> prebuffer_ready_ms_{0.0};
    std::atomic<bool> thread_priority_elevated_{false};
    std::atomic<uint32_t> frame_counter_{0};

    std::chrono::steady_clock::time_point turn_t0_{};
    std::shared_ptr<const SpeakerProfile> current_profile_;

    mutable std::mutex out_mutex_;
    std::vector<float> pcm_buffer_;
    std::vector<AudioTimelineEntry> timeline_;
    std::vector<LipSyncFrame> lipsync_frames_;
    size_t lipsync_cursor_{0};
    float env_openness_{0.0f};
    LipSyncCallback lipsync_cb_{nullptr};
    void* lipsync_ud_{nullptr};
};

} // namespace lfm3_runtime
