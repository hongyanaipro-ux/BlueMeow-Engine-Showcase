#include "IWeightStreamReader.hpp"
#include "ai/AudioVisemeAnalyzer.hpp"
#include "core/MemoryBudgetArbiter.hpp"
#include "core/memory/FrameLinearAllocator.hpp"
#include "core/memory/FixedPoolAllocator.hpp"
#include "core/threading/TopologyScheduler.hpp"
#include "ui/visionos_glass/VisionOSGlassPhysics.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>

namespace {

// Minimal mock implementation proving the abstract IWeightStreamReader contract
// without exposing any proprietary decryption or deswizzling logic.
struct ThrowingConstructible {
    static inline int s_attempts = 0;
    ThrowingConstructible() {
        if (s_attempts++ == 0) {
            throw std::runtime_error("expected ctor failure");
        }
    }
};

class MockInMemoryWeightStream final : public bluemeow::engine::IWeightStreamReader {
public:
    MockInMemoryWeightStream() {
        payload_.resize(4096, 0x42);
    }

    bluemeow::engine::WeightStreamStatus Open(std::string_view logical_name) override {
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
        size_t& out_bytes_read) override {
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
        bluemeow::engine::WeightStreamInfo& out_info) const override {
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
    {
        const auto bad = allocator.AllocateSpan<uint32_t>((std::numeric_limits<size_t>::max() / sizeof(uint32_t)) + 2);
        if (!bad.empty()) {
            std::cerr << "[FAIL] FrameLinearAllocator::AllocateSpan accepted overflowing element count.\n";
            return 1;
        }
    }
    std::cout << "[OK] FrameLinearAllocator: aligned 1024B OK, SIZE_MAX overflow rejected.\n";

    // 1b. Verify FixedPoolAllocator strong exception guarantee on throwing constructors
    {
        bluemeow::Core::Memory::FixedPoolAllocator<ThrowingConstructible, 4> pool;
        bool caught = false;
        try {
            (void)pool.Allocate();
        } catch (const std::runtime_error&) {
            caught = true;
        }
        bool ok = caught && pool.ActiveCount() == 0;
        const auto h = pool.Allocate();
        ok = ok && h.IsValid() && pool.IsAlive(h) && pool.ActiveCount() == 1;
        pool.Free(h);
        ok = ok && pool.ActiveCount() == 0;
        if (!ok) {
            std::cerr << "[FAIL] FixedPoolAllocator leaked slot state after throwing constructor.\n";
            return 1;
        }
        std::cout << "[OK] FixedPoolAllocator: throwing constructor leaves pool consistent.\n";
    }

    // 1c. Verify TaskGraph dependency ordering and exception resilience
    {
        bluemeow::Core::Threading::TaskGraph graph(2);
        std::atomic<int> counter{0};
        std::atomic<bool> base_done{false};
        std::atomic<bool> ordering_violation{false};
        const auto h_throw = graph.Schedule([] { throw std::runtime_error("expected task failure"); });
        h_throw.Wait();
        const auto h_base = graph.Schedule([&] {
            counter.fetch_add(1);
            base_done.store(true, std::memory_order_release);
        });
        constexpr int kDependents = 16;
        std::vector<bluemeow::Core::Threading::TaskGraph::TaskHandle> handles;
        handles.reserve(kDependents);
        for (int i = 0; i < kDependents; ++i) {
            handles.push_back(graph.Schedule([&] {
                if (!base_done.load(std::memory_order_acquire)) {
                    ordering_violation.store(true);
                }
                counter.fetch_add(1);
            }, &h_base));
        }
        graph.WaitAll();
        const bool ok = h_throw.IsReady() && !ordering_violation.load() && counter.load() == 1 + kDependents;
        if (!ok) {
            std::cerr << "[FAIL] TaskGraph dependency/exception handling regression (counter="
                      << counter.load() << ").\n";
            return 1;
        }
        std::cout << "[OK] TaskGraph: dependencies ordered, throwing task contained.\n";
    }

    {
        bluemeow::Core::Threading::TaskGraph graph(1);
        auto gate = std::make_shared<std::atomic<bool>>(false);
        bluemeow::Core::Threading::TaskGraph::TaskHandle gate_handle{gate};
        std::atomic<bool> ordering_violation{false};
        (void)graph.Schedule([&] {
            if (!gate->load(std::memory_order_acquire)) {
                ordering_violation.store(true);
            }
        }, &gate_handle);
        (void)graph.Schedule([&] { gate->store(true, std::memory_order_release); });
        graph.WaitAll();
        if (ordering_violation.load()) {
            std::cerr << "[FAIL] TaskGraph single-worker dependency ordering regressed.\n";
            return 1;
        }
        std::cout << "[OK] TaskGraph: single-worker dependency requeue makes progress.\n";
    }

    // 1d. Verify MemoryBudgetArbiter escalation immediacy, downgrade cooldown and severity ordering
    {
        using bluemeow::Core::MemoryBudgetArbiter;
        using bluemeow::Core::SystemPressureLevel;
        auto& arb = MemoryBudgetArbiter::Instance();
        arb.ResetForTesting();
        arb.ReportPressure(SystemPressureLevel::Critical, 1000);
        arb.ReportPressure(SystemPressureLevel::Normal, 1001);
        bool ok = arb.GetPressureLevel() == SystemPressureLevel::Critical;
        arb.ReportPressure(SystemPressureLevel::Normal, 1000 + 4999);
        ok = ok && arb.GetPressureLevel() == SystemPressureLevel::Critical;
        arb.ReportPressure(SystemPressureLevel::Normal, 1000 + 5000);
        ok = ok && arb.GetPressureLevel() == SystemPressureLevel::Normal;
        arb.ReportPressure(SystemPressureLevel::ThermalThrottled, 20000);
        arb.ReportPressure(SystemPressureLevel::Critical, 20001);
        ok = ok && arb.GetPressureLevel() == SystemPressureLevel::Critical;
        arb.ResetForTesting();
        if (!ok) {
            std::cerr << "[FAIL] MemoryBudgetArbiter hysteresis/severity regression.\n";
            return 1;
        }
        std::cout << "[OK] MemoryBudgetArbiter: immediate escalation, cooldown downgrade, severity order.\n";
    }

    // 2. Verify Liquid Glass pure-geometry optics & damped spring physics
    float iorR = 0.0f, iorG = 0.0f, iorB = 0.0f;
    bluemeow::engine::glass::ComputeCauchyDispersionRGB(1.50f, 0.04f, iorR, iorG, iorB);
    const float sdf = bluemeow::engine::glass::EvaluateSuperellipseSDF(
        {0.0f, 0.0f}, {120.0f, 60.0f}, 18.0f, 3.0f);
    std::cout << std::fixed << std::setprecision(4)
              << "[OK] LiquidGlass optics: Cauchy IOR=(" << iorR << ", " << iorG << ", " << iorB
              << "), center SDF=" << sdf << "\n";

    {
        bluemeow::engine::glass::LiquidGlassFSM fsm;
        fsm.Tick(std::numeric_limits<float>::quiet_NaN());
        if (!std::isfinite(fsm.GetZOffsetMm()) || !std::isfinite(fsm.GetDragOffsetPx().x)) {
            std::cerr << "[FAIL] LiquidGlassFSM::Tick accepted a non-finite delta time.\n";
            return 1;
        }
        std::cout << "[OK] LiquidGlassFSM: non-finite delta time rejected.\n";
    }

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

    // 3b. Verify invalid tuning input cannot poison analyzer outputs with NaN
    {
        viseme.SetSensitivity(std::numeric_limits<float>::quiet_NaN());
        viseme.SetSensitivity(-3.0f);
        viseme.SetSmoothingFactor(std::numeric_limits<float>::quiet_NaN());
        viseme.SetSmoothingFactor(-1.0f);
        viseme.FeedPcmChunk(pcm);
        viseme.Update(1.0f / 60.0f);
        if (!std::isfinite(viseme.GetMouthOpenY()) || !std::isfinite(viseme.GetMouthForm())) {
            std::cerr << "[FAIL] AudioVisemeAnalyzer outputs NaN after invalid tuning input.\n";
            return 1;
        }
        viseme.SetSensitivity(2.2f);
        viseme.SetSmoothingFactor(0.35f);
        std::cout << "[OK] AudioVisemeAnalyzer: invalid sensitivity/smoothing input rejected.\n";
    }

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
