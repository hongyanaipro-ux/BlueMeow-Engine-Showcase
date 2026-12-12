#pragma once

#include "llama.h"
#include "mtmd.h"
#include "mtmd-helper.h"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace lfm3_runtime {

inline constexpr std::string_view kUpstreamLlamaCommit = "b80ec40d090c71399d9eb42eed17f4575ddef97c";
inline constexpr std::string_view kLfm3ArchSummary     = "LFM3 Tri-Hybrid (13 ShortConv + 5 SWA + 6 Global Attention)";

inline constexpr int32_t kHiddenSize       = 2048;
inline constexpr int32_t kAudioCodebooks   = 12;
inline constexpr int32_t kAudioSampleRate  = 24000;
inline constexpr int32_t kFormantBands     = 32;

enum class ErrorCode : uint32_t {
    Ok = 0,
    InvalidArgument,
    IoError,
    ModelLoadFailed,
    ContextInitFailed,
    LoraLoadFailed,
    LoraSwapFailed,
    TokenizeFailed,
    DecodeFailed,
    AudioGenFailed,
    MemoryRollbackFailed,
    MemoryEvictFailed,
    NotFound,
    Cancelled
};

struct RuntimeError {
    ErrorCode code{ErrorCode::Ok};
    std::string message;
};

template <typename T>
using RuntimeResult = std::expected<T, RuntimeError>;

struct MemorySnapshot {
    double working_set_mib{0.0};
    double peak_working_set_mib{0.0};
    double private_bytes_mib{0.0};
};

MemorySnapshot QueryProcessMemory() noexcept;

inline double ElapsedMs(
    std::chrono::steady_clock::time_point t0,
    std::chrono::steady_clock::time_point t1) noexcept {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

inline std::string PathToUtf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline size_t CountUtf8Codepoints(std::string_view s) noexcept {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0u) != 0x80u) {
            ++count;
        }
    }
    return count;
}

} // namespace lfm3_runtime
