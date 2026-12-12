# Architecture Overview — BlueMeow Edge Engine

BlueMeow is designed for responsive, low-memory on-device multimodal inference paired with physically-based UI rendering on **4 GB / 8 GB RAM mobile devices** and desktop Vulkan GPUs.

## 1. High-Level Layer Separation

```mermaid
flowchart LR
    UI["Liquid Glass Compositor<br/>(Desktop IMR / Mobile TBDR)"] --> Core["Core Memory & Scheduler<br/>(FrameLinearAllocator / TopologyScheduler)"]
    Audio["60 FPS Audio Lip-Sync<br/>(LockFreeSpscQueue / DFT Viseme)"] --> Core
    Core --> Runtime["Edge Inference Runtime<br/>(KV Eviction / LoRA Pool / JSON FSM)"]
    Runtime --> Contract["IWeightStreamReader<br/>(Pure Abstract Interface)"]
    Contract -.-> Private["Private Security Provider<br/>(Black-Box In-Memory Stream)"]
```

## 2. Heterogeneous Scheduling & Memory Budgeting
- **Zero-Allocation Frame Loop:** `FrameLinearAllocator` provides overflow-safe aligned bump allocation per frame, preventing heap fragmentation inside real-time 60 FPS ticks.
- **Topology-Aware Threading:** `TopologyScheduler` partitions compute work across big/little core topologies so audio synthesis and render submission remain jitter-free while background inference executes.
- **Dynamic Memory Arbitration:** `MemoryBudgetArbiter` coordinates resident budgets between KV cache, multimodal adapters, and UI render targets across 4 GB / 8 GB RAM tiers.

## 3. KV Cache Compression & Burn-After-Reading Eviction
- Supports tiered context configurations (`DeviceTier::Mobile32K` and `DeviceTier::Desktop256K`).
- **Burn-after-reading multimodal span eviction:** Once visual/audio spans are decoded past at least one assistant token (preserving recurrent ShortConv state), `KvEvictor::EvictMultimodalSpan` removes stale multimodal KV spans and compacts subsequent RoPE positions.
- **Budget-driven trimming:** `EvictToBudget` enforces a strict upper bound on live KV entries so peak RSS stays predictable during long sessions.

## 4. Lock-Free 60 FPS Audio & Lip-Sync Pipeline
- `LockFreeSpscQueue` (cache-line padded atomic write/read indices) streams audio frames from the inference thread to the playback/viseme thread without mutex contention.
- `AudioVisemeAnalyzer` uses precomputed Hann windows and 300–2400 Hz DFT lookup tables with zero per-chunk heap allocation and `NaN`/`Inf` sanitization.

## 5. Abstract Weight Streaming Boundary (Black-Box Security)
The public engine depends **only** on `IWeightStreamReader` (`Open`, `ReadChunk`, `QueryInfo`, `Close`). Proprietary container encryption, key reconstruction, and tensor layout transforms are isolated inside private provider modules and never materialized as plaintext files on disk.
