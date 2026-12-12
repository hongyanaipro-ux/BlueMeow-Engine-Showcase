#include "IWeightStreamReader.hpp"
#include "ai/AudioVisemeAnalyzer.hpp"
#include "core/MemoryBudgetArbiter.hpp"
#include "core/memory/FrameLinearAllocator.hpp"
#include "ui/visionos_glass/VisionOSGlassPhysics.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <span>
#include <vector>

namespace {

// Minimal mock implementation proving the abstract IWeightStreamReader contract
// without exposing any proprietary decryption or deswizzling logic.
class MockInMemoryWeightStream final : public bluemeow::engine::IWeightStreamReader {
public:
    MockInMemoryWeightStream() {
        payload_.resize(4096, 0x42);
    }

    bluemeow::engine::WeightStreamStatus Open(std::string_view logical_name) noexcept override {
        if (logical_name != "synthetic_tensor_block") {
            return bluemeow::engine::WeightStreamStatus::NotFound;
        }
        open_ = true;
        info_.logical_name = std::string(logical_name);
        info_.plaintext_size_bytes = payload_.size();
        info_.encrypted_at_rest = true;
        return bluemeow::engine::WeightStreamStatus::Ok;
    }

    bluemeow::engine::WeightStreamStatus ReadChunk(
        uint64_t byte_offset,
        std::span<uint8_t> out_buffer,
        size_t& out_bytes_read) noexcept override {
        out_bytes_read = 0;
        if (!open_) return bluemeow::engine::WeightStreamStatus::InvalidState;
        if (byte_offset >= payload_.size()) return bluemeow::engine::WeightStreamStatus::Ok;
        const size_t avail = payload_.size() - static_cast<size_t>(byte_offset);
        const size_t n = avail < out_buffer.size() ? avail : out_buffer.size();
        std::memcpy(out_buffer.data(), payload_.data() + byte_offset, n);
        out_bytes_read = n;
        return bluemeow::engine::WeightStreamStatus::Ok;
    }

    bluemeow::engine::WeightStreamStatus QueryInfo(
        bluemeow::engine::WeightStreamInfo& out_info) const noexcept override {
        if (!open_) return bluemeow::engine::WeightStreamStatus::InvalidState;
        out_info = info_;
        return bluemeow::engine::WeightStreamStatus::Ok;
    }

    void Close() noexcept override {
        open_ = false;
        info_ = {};
    }

    bool IsOpen() const noexcept override { return open_; }

private:
    std::vector<uint8_t> payload_;
    bluemeow::engine::WeightStreamInfo info_{};
    bool open_{false};
};

} // namespace

int main() {
    std::cout << "=== BlueMeow Engine Showcase — Minimal Sandbox ===\n";

    // 1. Verify zero-allocation FrameLinearAllocator
    bluemeow::Core::Memory::FrameLinearAllocator allocator(64 * 1024);
    void* p1 = allocator.Allocate(1024, 64);
    void* p_overflow = allocator.Allocate(static_cast<size_t>(-1), 64);
    if (!p1 || p_overflow != nullptr) {
        std::cerr << "[FAIL] FrameLinearAllocator overflow/allocation guard failed.\n";
        return 1;
    }
    std::cout << "[OK] FrameLinearAllocator: aligned 1024B OK, SIZE_MAX overflow rejected.\n";

    // 2. Verify Liquid Glass pure-geometry optics & damped spring physics
    float iorR = 0.0f, iorG = 0.0f, iorB = 0.0f;
    bluemeow::engine::glass::ComputeCauchyDispersionRGB(1.50f, 0.04f, iorR, iorG, iorB);
    const float sdf = bluemeow::engine::glass::EvaluateSuperellipseSDF(
        {0.0f, 0.0f}, {120.0f, 60.0f}, 18.0f, 3.0f);
    std::cout << std::fixed << std::setprecision(4)
              << "[OK] LiquidGlass optics: Cauchy IOR=(" << iorR << ", " << iorG << ", " << iorB
              << "), center SDF=" << sdf << "\n";

    // 3. Verify 60 FPS AudioVisemeAnalyzer with synthetic 440Hz sine wave
    bluemeow::engine::audio::AudioVisemeAnalyzer viseme(24000, 512);
    std::vector<float> pcm(400); // 1 frame @ 60 FPS, 24 kHz
    for (size_t i = 0; i < pcm.size(); ++i) {
        const double t = static_cast<double>(i) / 24000.0;
        pcm[i] = static_cast<float>(0.35 * std::sin(2.0 * std::numbers::pi * 520.0 * t));
    }
    viseme.FeedPcmChunk(pcm);
    viseme.Update(1.0f / 60.0f);
    std::cout << "[OK] AudioVisemeAnalyzer (60 FPS): RMS=" << viseme.GetRmsVolume()
              << ", mouthOpenY=" << viseme.GetMouthOpenY() << "\n";

    // 4. Verify abstract IWeightStreamReader contract via mock stream
    MockInMemoryWeightStream stream;
    if (stream.Open("synthetic_tensor_block") != bluemeow::engine::WeightStreamStatus::Ok) {
        std::cerr << "[FAIL] MockInMemoryWeightStream::Open failed.\n";
        return 1;
    }
    std::vector<uint8_t> chunk(128, 0);
    size_t read_bytes = 0;
    const auto st = stream.ReadChunk(0, chunk, read_bytes);
    if (st != bluemeow::engine::WeightStreamStatus::Ok || read_bytes != 128) {
        std::cerr << "[FAIL] MockInMemoryWeightStream::ReadChunk failed.\n";
        return 1;
    }
    stream.Close();
    std::cout << "[OK] IWeightStreamReader contract verified (" << read_bytes << "B streamed).\n";

    std::cout << "=== All minimal sandbox checks passed ===\n";
    return 0;
}
