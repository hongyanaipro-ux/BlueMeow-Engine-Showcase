# Benchmarks — BlueMeow Edge Engine

All numbers below are sourced from verified local Release benchmark runs and regression tests.

## 1. Real-Time Audio & Core Subsystem Optimizations

| Subsystem | Benchmark / Workload | Before | After | Improvement |
| :--- | :--- | :--- | :--- | :--- |
| **`AudioVisemeAnalyzer`** (precomputed Hann + DFT tables, zero per-chunk alloc) | 4-thread concurrency stress (`120,000` ops, 3-run mean) | `251.57 ms` | `21.68 ms` | **11.6x faster** (`-91.4%` latency), **0 heap allocs/chunk** |
| **Offscreen Liquid Glass Blur** (`1080×1440`) | Temporary full-canvas buffer copies per pass | `~12.44 MB` extra copy | ROI-scoped copy (+11 px margin) | Eliminated redundant full-canvas copies |
| **Codec Payload Decoding** | Dynamic allocations per decode | `1` `std::vector` alloc | `0` allocs (fixed stack `std::array`) | **-100% heap allocations** |

## 2. Multimodal Edge Runtime Timings (Quantized Pipeline Check)

| Stage | Metric | Observed Value |
| :--- | :--- | :--- |
| Hidden-State Extraction (`skip_lm_head=true`) | Latency | `58.64 ms` |
| Audio Pipeline (8 frames, 12 codebooks, 24 kHz) | Depthformer + Codec latency | `47.66 ms` (`0.64 s` PCM generated) |
| Quantized Text Generation Smoke Check | 54 bytes output | `0.373 s` |
| Backbone BF16 Reference Footprint | Pre-quantization size | `3.22 GB` |
| Modular LoRA Adapters (r64) | Vision / Audio adapter size | `34.66 MB` each |

## 3. Target Memory Tiers (Edge Sizing)

| Device Tier | System RAM Budget | KV Strategy | Weight Loading Contract |
| :--- | :--- | :--- | :--- |
| **Entry Mobile** | `4 GB RAM` | `Mobile32K` + burn-after-reading eviction | In-memory streaming (`IWeightStreamReader`) |
| **Mid/High Mobile** | `8 GB RAM` | `Mobile32K` + larger batch / concurrent LoRA | In-memory streaming (`IWeightStreamReader`) |
| **Desktop GPU (Vulkan)** | `16+ GB RAM` | `Desktop256K` | In-memory streaming (`IWeightStreamReader`) |

> **Reproducibility:** Run `minimal_sandbox` locally for core allocator, optical math, 60 FPS viseme analyzer, and abstract weight-stream contract verification.
