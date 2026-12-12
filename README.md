# BlueMeow Engine Showcase

Public technical showcase of the **BlueMeow** edge inference runtime architecture, memory-budgeted core, dual-path Vulkan RHI, optical Liquid Glass physics, and 60 FPS lock-free audio lip-sync pipeline.

> **Security & IP Notice:** This repository contains **zero** game scripts, dialogue datasets, character assets, audio recordings, cryptographic key shards, or tensor deswizzling implementations. Proprietary asset decryption lives strictly in a private `security_provider` module behind the abstract [`IWeightStreamReader`](engine/include/IWeightStreamReader.hpp) contract.

## Repository Layout
- `engine/include/IWeightStreamReader.hpp` — Pure abstract in-memory weight-streaming contract.
- `engine/core/` — `FrameLinearAllocator`, `FixedPoolAllocator`, `MemoryBudgetArbiter`, and `TopologyScheduler`.
- `engine/glass/` — Physically-based Liquid Glass optics (Abbe/Cauchy dispersion, Fresnel/GGX, Superellipse SDF, damped harmonic spring FSM).
- `engine/audio/` — Zero-allocation 60 FPS DFT-based `AudioVisemeAnalyzer` and lip-sync envelope primitives.
- `engine/rhi/` — Dual-path Desktop IMR / Mobile TBDR Vulkan RHI, `RenderGraph`, `TimelineSync`, and `VmaAllocatorPool`.
- `engine/inference/` — Public runtime headers for KV-cache burn-after-reading eviction, LoRA pool management, JSON FSM constraints, VAD/AEC, and lock-free SPSC audio streaming.
- `samples/minimal_sandbox/` — Dependency-free standalone verification sandbox (pure geometry + synthetic PCM + mock `IWeightStreamReader`).
- `docs/ARCHITECTURE.md` & `docs/BENCHMARKS.md` — System design notes and verified benchmark numbers.

## Quick Build (Windows / Linux / Android)

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j
.\build\Release\minimal_sandbox.exe
```

## CI & Security Gate
Every push and pull request runs `.github/workflows/security_and_build.yml`:
1. `gitleaks` secret scanning.
2. Regex blacklist check for internal symbols, local paths, and private IPs.
3. Windows Release CMake build + `minimal_sandbox` execution.
4. Android ARM64 (`arm64-v8a`, API 31) CPU-only cross-compile check.
