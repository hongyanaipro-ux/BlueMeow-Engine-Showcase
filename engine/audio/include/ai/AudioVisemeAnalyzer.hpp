#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>
#include <array>

namespace bluemeow::engine::audio {

struct VowelProbabilities {
    float a{0.0f}; // /a/ (open)
    float i{0.0f}; // /i/ (wide, flat)
    float u{0.0f}; // /u/ (puckered, round)
    float e{0.0f}; // /e/ (spread)
    float o{0.0f}; // /o/ (round open)
};

class AudioVisemeAnalyzer {
public:
    explicit AudioVisemeAnalyzer(int32_t sample_rate = 22050, size_t fft_size = 512);
    ~AudioVisemeAnalyzer() = default;

    // Ingest streaming PCM chunk from TTS audio playback
    void FeedPcmChunk(std::span<const float> pcm_samples);

    // Update mouth parameter smoothing per frame (call on render thread or audio thread)
    void Update(float delta_time);
    void Reset() noexcept;

    // Current output parameters for Live2D/Spine binding
    [[nodiscard]] float GetMouthOpenY() const noexcept { return smoothed_open_y_.load(std::memory_order_relaxed); }
    [[nodiscard]] float GetMouthForm() const noexcept { return smoothed_form_.load(std::memory_order_relaxed); }
    [[nodiscard]] float GetRmsVolume() const noexcept { return current_rms_.load(std::memory_order_relaxed); }
    [[nodiscard]] VowelProbabilities GetVowelProbabilities() const noexcept {
        std::lock_guard<std::mutex> lock(data_mutex_);
        return vowels_;
    }

    void SetSensitivity(float gain) noexcept {
        if (std::isfinite(gain)) {
            gain_.store(std::max(gain, 0.0f), std::memory_order_relaxed);
        }
    }
    void SetSmoothingFactor(float alpha) noexcept {
        if (std::isfinite(alpha)) {
            smoothing_.store(std::clamp(alpha, 0.0f, 1.0f), std::memory_order_relaxed);
        }
    }

private:
    struct DftBin {
        bool is_f1{false};
        std::vector<float> cos_tab;
        std::vector<float> sin_tab;
    };

    void ComputeFftAndVowels(std::span<const float> windowed_samples);

    int32_t sample_rate_{22050};
    size_t fft_size_{512};
    std::vector<float> hann_window_;
    std::vector<DftBin> dft_bins_;
    std::atomic<float> gain_{2.2f};
    std::atomic<float> smoothing_{0.35f};

    // Audio ring buffer & vowel probabilities guarded by data_mutex_
    mutable std::mutex data_mutex_;
    std::vector<float> ring_buffer_;
    size_t write_pos_{0};

    // Preallocated window scratch so FeedPcmChunk performs zero heap allocations for any fft_size;
    // serializes windowed-frame reuse across concurrent FeedPcmChunk callers (acquired before data_mutex_)
    std::mutex scratch_mutex_;
    std::vector<float> window_scratch_;

    // Extracted acoustic features
    std::atomic<float> target_open_y_{0.0f};
    std::atomic<float> target_form_{0.0f};
    std::atomic<float> current_rms_{0.0f};

    std::atomic<float> smoothed_open_y_{0.0f};
    std::atomic<float> smoothed_form_{0.0f};

    VowelProbabilities vowels_{};
};

} // namespace bluemeow::engine::audio
