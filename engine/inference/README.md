# Inference Runtime Headers (Reference Only)

The headers in this directory are published as a reference for the edge inference
runtime interfaces. They are **not self-contained** and are **not compiled** by the
showcase `CMakeLists.txt` (which builds only `core`, `glass`, `audio`, and
`minimal_sandbox`).

## External dependencies

- `llama.h`, `mtmd.h`, `mtmd-helper.h` — from **llama.cpp**, pinned to commit
  `b80ec40d090c71399d9eb42eed17f4575ddef97c` (see `kUpstreamLlamaCommit` in
  `lfm3_runtime_types.hpp`). Provide these headers on your include path before
  compiling any translation unit that includes the inference headers.
- `lfm3_pak.hpp` (`Lfm3PakReader`) — provided by the private `security_provider`
  module; it is intentionally not part of this public repository, consistent with
  the `IWeightStreamReader` black-box boundary.

## Security boundary

Concrete decryption, key derivation, and container parsing live exclusively in
private provider modules behind `IWeightStreamReader`. Do not materialize
plaintext weight files on disk.
