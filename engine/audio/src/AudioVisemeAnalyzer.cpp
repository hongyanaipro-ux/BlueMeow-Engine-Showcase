#include "ai/AudioVisemeAnalyzer.hpp"
#include <cmath>
#include <numbers>
#include <algorithm>

#if defined(_MSC_VER)
    #define BLUEMEOW_RESTRICT __restrict
#elif defined(__GNUC__) || defined(__clang__)
    #define BLUEMEOW_RESTRICT __restrict__
#else
    #define BLUEMEOW_RESTRICT
#endif

namespace bluemeow::engine::audio {

AudioVisemeAnalyzer::AudioVisemeAnalyzer(int32_t sample_rate, size_t fft_size)
    : sample_rate_(std::max<int32_t>(sample_rate, 8000)),
      fft_size_(std::max<size_t>(fft_size, 16)),
      hann_window_(fft_size_, 0.0f),
      ring_buffer_(fft_size_, 0.0f) {
    constexpr float pi = std::numbers::pi_v<float>;
    for (size_t i = 0; i < fft_size_; ++i) {
        hann_window_[i] = 0.5f * (1.0f - std::cos(2.0f * pi * static_cast<float>(i) / static_cast<float>(fft_size_ - 1)));
    }
    const float bin_width = static_cast<float>(sample_rate_) / static_cast<float>(fft_size_);
    const size_t sub_count = (fft_size_ + 3u) / 4u;
    for (size_t k = 2; k < fft_size_ / 4; ++k) {
        const float freq = static_cast<float>(k) * bin_width;
        if (freq < 300.0f || freq > 2400.0f) {
            continue;
        }
        DftBin bin;
        bin.is_f1 = (freq <= 800.0f);
        bin.cos_tab.resize(sub_count);
        bin.sin_tab.resize(sub_count);
        for (size_t idx = 0, n = 0; n < fft_size_; ++idx, n += 4) {
            const float angle = 2.0f * pi * static_cast<float>(k * n) / static_cast<float>(fft_size_);
            bin.cos_tab[idx] = std::cos(angle);
            bin.sin_tab[idx] = std::sin(angle);
        }
        dft_bins_.push_back(std::move(bin));
    }
}

void AudioVisemeAnalyzer::FeedPcmChunk(std::span<const float> pcm_samples) {
    if (pcm_samples.empty()) return;

    std::array<float, 1024> stack_windowed{};
    std::vector<float> heap_windowed;
    std::span<float> windowed;
    if (fft_size_ <= stack_windowed.size()) {
        windowed = std::span<float>(stack_windowed.data(), fft_size_);
    } else {
        heap_windowed.resize(fft_size_);
        windowed = heap_windowed;
    }

    {
        std::lock_guard<std::mutex> lock(data_mutex_);

        // 1. Calculate RMS Energy of current chunk (accumulate in double to avoid float overflow to Inf/NaN)
        double sum_sq = 0.0;
        for (float raw_s : pcm_samples) {
            const float s = std::isfinite(raw_s) ? std::clamp(raw_s, -1.0e6f, 1.0e6f) : 0.0f;
            sum_sq += static_cast<double>(s) * static_cast<double>(s);
            ring_buffer_[write_pos_] = s;
            write_pos_ = (write_pos_ + 1) % fft_size_;
        }
        double raw_rms = std::sqrt(sum_sq / static_cast<double>(pcm_samples.size()));
        const float rms = std::isfinite(raw_rms) ? static_cast<float>(raw_rms) : 0.0f;
        current_rms_.store(rms, std::memory_order_relaxed);

        // 2. Windowed Ring Read (split into 2 contiguous ranges to avoid per-element modulo)
        const size_t first_part = fft_size_ - write_pos_;
        for (size_t i = 0; i < first_part; ++i) {
            windowed[i] = ring_buffer_[write_pos_ + i] * hann_window_[i];
        }
        for (size_t i = 0; i < write_pos_; ++i) {
            windowed[first_part + i] = ring_buffer_[i] * hann_window_[first_part + i];
        }
    }

    ComputeFftAndVowels(windowed);
}

void AudioVisemeAnalyzer::ComputeFftAndVowels(std::span<const float> windowed_samples) {
    // Spectral energy integration across precomputed Formant bins (300 - 2400 Hz)
    float f1_energy = 0.0f; // 300 - 800 Hz (Mouth openness)
    float f2_energy = 0.0f; // 800 - 2400 Hz (Mouth roundness / form)
    const size_t sub_count = (fft_size_ + 3u) / 4u;

    for (const auto& bin : dft_bins_) {
        float real = 0.0f;
        float imag = 0.0f;
        const float* BLUEMEOW_RESTRICT cos_p = bin.cos_tab.data();
        const float* BLUEMEOW_RESTRICT sin_p = bin.sin_tab.data();
        for (size_t idx = 0; idx < sub_count; ++idx) {
            const float x = windowed_samples[idx * 4];
            real += x * cos_p[idx];
            imag -= x * sin_p[idx];
        }
        const float power = (real * real + imag * imag);
        if (bin.is_f1) {
            f1_energy += power;
        } else {
            f2_energy += power;
        }
    }

    float rms = current_rms_.load(std::memory_order_relaxed);
    if (rms < 0.015f) {
        // Silence / background noise
        target_open_y_ = 0.0f;
        target_form_ = 0.0f;
        return;
    }

    // Map RMS to mouth opening (0.0 ~ 1.0)
    float open_y = std::clamp(rms * gain_.load(std::memory_order_relaxed) * 3.5f, 0.0f, 1.0f);
    target_open_y_ = open_y;

    // Vowel formant balance:
    // If F2 is much stronger than F1 -> flat /i/ or /e/ (form < 0)
    // If F1 is strong and F2 is weaker -> round /o/ or /u/ (form > 0)
    float balance = 0.0f;
    const float total_energy = f1_energy + f2_energy;
    if (std::isfinite(f1_energy) && std::isfinite(f2_energy) && std::isfinite(total_energy) &&
        total_energy > 0.0001f) {
        balance = (f1_energy - f2_energy) / total_energy;
        if (!std::isfinite(balance)) {
            balance = 0.0f;
        }
    }

    float form = std::clamp(balance * 1.5f, -1.0f, 1.0f);
    target_form_ = form;

    // Vowel classification
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        vowels_.a = std::clamp(open_y * (1.0f - std::abs(form)), 0.0f, 1.0f);
        vowels_.i = std::clamp(open_y * std::max(-form, 0.0f), 0.0f, 1.0f);
        vowels_.u = std::clamp((1.0f - open_y) * std::max(form, 0.0f), 0.0f, 1.0f);
        vowels_.o = std::clamp(open_y * std::max(form, 0.0f), 0.0f, 1.0f);
        vowels_.e = std::clamp(open_y * 0.5f, 0.0f, 1.0f);
    }
}

void AudioVisemeAnalyzer::Update(float delta_time) {
    if (!std::isfinite(delta_time) || delta_time <= 0.0f) return;
    // Exponential smoothing
    const float alpha = std::clamp(delta_time * 18.0f * smoothing_.load(std::memory_order_relaxed), 0.0f, 1.0f);
    const float cur_y = smoothed_open_y_.load(std::memory_order_relaxed);
    const float cur_f = smoothed_form_.load(std::memory_order_relaxed);
    const float target_y = target_open_y_.load(std::memory_order_relaxed);
    const float target_f = target_form_.load(std::memory_order_relaxed);
    const float next_y = cur_y + (target_y - cur_y) * alpha;
    const float next_f = cur_f + (target_f - cur_f) * alpha;
    smoothed_open_y_.store(std::isfinite(next_y) ? next_y : target_y, std::memory_order_relaxed);
    smoothed_form_.store(std::isfinite(next_f) ? next_f : target_f, std::memory_order_relaxed);
}

void AudioVisemeAnalyzer::Reset() noexcept {
    std::lock_guard<std::mutex> lock(data_mutex_);
    std::fill(ring_buffer_.begin(), ring_buffer_.end(), 0.0f);
    write_pos_ = 0;
    vowels_ = VowelProbabilities{};
    target_open_y_.store(0.0f, std::memory_order_relaxed);
    target_form_.store(0.0f, std::memory_order_relaxed);
    current_rms_.store(0.0f, std::memory_order_relaxed);
    smoothed_open_y_.store(0.0f, std::memory_order_relaxed);
    smoothed_form_.store(0.0f, std::memory_order_relaxed);
}

} // namespace bluemeow::engine::audio
