#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace bluemeow::engine {

enum class WeightStreamStatus : uint8_t {
    Ok = 0,
    NotFound,
    IoError,
    AuthFailed,
    InvalidState,
    InvalidArgument,
    Unsupported,
};

struct WeightStreamInfo {
    std::string logical_name;
    uint64_t plaintext_size_bytes{0};
    std::array<uint8_t, 32> sha256_digest{};
    bool encrypted_at_rest{false};
};

// Pure abstract interface for in-memory streaming weight access.
// Implementations MUST NOT write plaintext weight bytes to disk.
// All concrete decryption, key derivation, and layout deswizzling logic
// resides strictly inside private security_provider modules.
class IWeightStreamReader {
public:
    virtual ~IWeightStreamReader() = default;

    // Opens a logical weight entry by name for streaming read.
    [[nodiscard]] virtual WeightStreamStatus Open(std::string_view logical_name) noexcept = 0;

    // Reads up to out_buffer.size() plaintext bytes starting at byte_offset.
    // Writes the number of bytes actually read into out_bytes_read.
    [[nodiscard]] virtual WeightStreamStatus ReadChunk(
        uint64_t byte_offset,
        std::span<uint8_t> out_buffer,
        size_t& out_bytes_read) noexcept = 0;

    // Returns metadata for the currently open logical entry.
    [[nodiscard]] virtual WeightStreamStatus QueryInfo(WeightStreamInfo& out_info) const noexcept = 0;

    // Releases any in-memory buffers and securely zeroes transient state.
    virtual void Close() noexcept = 0;

    [[nodiscard]] virtual bool IsOpen() const noexcept = 0;
};

} // namespace bluemeow::engine
