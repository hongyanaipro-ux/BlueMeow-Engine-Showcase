#pragma once

// Minimal stub declarations for llama.cpp types used in the public showcase headers.
// These are forward declarations only — the actual implementation depends on llama.cpp.
// This header allows the showcase to compile without the full llama.cpp dependency.

#include <cstdint>

// Opaque types from llama.cpp
struct llama_context;
struct llama_model;
struct llama_vocab;
struct llama_adapter_lora;

// Scalar types
using llama_token = int32_t;
using llama_pos = int32_t;
using llama_seq_id = int32_t;

// Constants
inline constexpr llama_token LLAMA_TOKEN_NULL = -1;

// Context parameters structure (simplified for showcase)
struct llama_context_params {
    uint32_t n_ctx{0};
    uint32_t n_batch{0};
    uint32_t n_threads{0};
    bool use_gpu{true};
};

// mtmd (multimodal) stub types
struct mtmd_context;
struct mtmd_gen_state;
