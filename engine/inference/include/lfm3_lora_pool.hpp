#pragma once

#include "lfm3_runtime_types.hpp"
#include "core/memory/MdSpanCompat.hpp"

#include <array>
#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lfm3_runtime {

// Forward declaration for LFM3PAK1 archive reader (implemented in private module)
class Lfm3PakReader;

struct SpeakerProfile {
    std::string char_id;
    std::string style;
    float f0_hz{220.0f};
    float tempo{1.0f};
    int32_t pause_ms{60};
    float embedding_norm{0.12f};

    std::array<float, kHiddenSize> speaker_embedding{};
    std::array<float, kFormantBands> formant_gains_32{};

    int32_t prompt_code_frames{0};
    std::vector<int32_t> prompt_acoustic_codes; // row-major [prompt_code_frames, 12]
    std::vector<float> ref_wav_24k;

    [[nodiscard]] bluemeow::Core::Memory::mdspan<const int32_t, bluemeow::Core::Memory::dextents<size_t, 2>> codes_view() const noexcept {
        const size_t requested = prompt_code_frames > 0 ? static_cast<size_t>(prompt_code_frames) : 0u;
        const size_t available = prompt_acoustic_codes.size() / static_cast<size_t>(kAudioCodebooks);
        const size_t frames = requested < available ? requested : available;
        return bluemeow::Core::Memory::mdspan<const int32_t, bluemeow::Core::Memory::dextents<size_t, 2>>(
            prompt_acoustic_codes.data(),
            frames,
            static_cast<size_t>(kAudioCodebooks));
    }

    [[nodiscard]] std::span<const float, kHiddenSize> embedding_span() const noexcept {
        return std::span<const float, kHiddenSize>(speaker_embedding);
    }

    [[nodiscard]] std::span<const float, kFormantBands> formant_span() const noexcept {
        return std::span<const float, kFormantBands>(formant_gains_32);
    }
};

struct LoraSlot {
    std::string char_id;
    std::filesystem::path lora_path;
    llama_adapter_lora* adapter{nullptr};
    double lora_load_ms{0.0};
    std::array<uint8_t, 32> lora_sha256{};
    std::shared_ptr<SpeakerProfile> profile{std::make_shared<SpeakerProfile>()};
};

class LoraPool {
public:
    LoraPool() = default;
    ~LoraPool() noexcept;

    LoraPool(const LoraPool&) = delete;
    LoraPool& operator=(const LoraPool&) = delete;

    // Preload all GGUF LoRAs and speaker_profiles into resident memory at startup.
    [[nodiscard]] RuntimeResult<void> Initialize(
        llama_model* model,
        const std::filesystem::path& release_dir) noexcept;

    // Zero-copy mmap preload from a single LFM3PAK1 archive.
    [[nodiscard]] RuntimeResult<void> InitializeFromPak(
        llama_model* model,
        const Lfm3PakReader& pak) noexcept;

    void Shutdown() noexcept;

    // Zero-copy pointer-level hot-swap via llama_set_adapters_lora.
    // Does NOT wipe KV buffer; optionally clears active seq metadata if reset_seq is true.
    [[nodiscard]] RuntimeResult<double> HotSwap(
        llama_context* ctx,
        std::string_view char_id,
        float scale = 1.0f,
        bool reset_seq_meta = false,
        llama_seq_id seq_id = 0) noexcept;

    [[nodiscard]] const LoraSlot* FindSlot(std::string_view char_id) const noexcept;
    [[nodiscard]] const LoraSlot* ActiveSlot() const noexcept {
        std::lock_guard<std::recursive_mutex> lk(pool_mutex_);
        return FindSlot(active_char_id_);
    }
    [[nodiscard]] std::shared_ptr<const SpeakerProfile> ActiveProfile() const noexcept {
        std::lock_guard<std::recursive_mutex> lk(pool_mutex_);
        return active_profile_;
    }
    [[nodiscard]] std::vector<LoraSlot> Slots() const noexcept {
        std::lock_guard<std::recursive_mutex> lk(pool_mutex_);
        return slots_;
    }

private:
    std::vector<LoraSlot> slots_;
    std::shared_ptr<const SpeakerProfile> active_profile_;
    std::string active_char_id_;
    mutable std::recursive_mutex pool_mutex_;
};

[[nodiscard]] bool LoadWavPcm24k(
    const std::filesystem::path& wav_path,
    std::vector<float>& out_pcm) noexcept;

[[nodiscard]] bool ParseSpeakerPtFromSpan(
    std::span<const uint8_t> pt_bytes,
    SpeakerProfile& prof) noexcept;

} // namespace lfm3_runtime
