#pragma once

#include "lfm3_runtime_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace lfm3_runtime {

struct VadAecConfig {
    float aec_mu{0.25f};
    float vad_energy_threshold_dbfs{-34.0f};
    float vad_band_ratio_min{0.35f};
    uint32_t confirm_frames{3}; // 3 * 16.67ms = 50ms
};

struct VadAecResult {
    bool should_barge_in{false};
    size_t trigger_sample_offset{0};
    float erle_db{0.0f};
    float residual_rms_dbfs{-120.0f};
    uint32_t speech_frames_detected{0};
};

class VadAecGate {
public:
    explicit VadAecGate(VadAecConfig cfg = {}) noexcept : cfg_(cfg) {
        Reset();
    }

    void Reset() noexcept;

    // Evaluates a synchronized pair of 24kHz playback reference and mic input.
    // Returns ERLE attenuation and whether external human speech triggered barge-in.
    [[nodiscard]] VadAecResult EvaluateStream(
        std::span<const float> playback_ref_24k,
        std::span<const float> mic_input_24k) noexcept;

private:
    static constexpr size_t kFilterTaps = 64;
    static constexpr size_t kFrameSamples = 400; // 16.67ms @ 24kHz

    VadAecConfig cfg_;
    std::array<float, kFilterTaps> weights_{};
    std::array<float, kFilterTaps> ref_history_{};
    size_t hist_head_{0};
    float hp_prev_x_{0.0f};
    float hp_prev_y_{0.0f};
    float lp_prev_y_{0.0f};
};

} // namespace lfm3_runtime
