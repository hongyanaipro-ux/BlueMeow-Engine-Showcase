#pragma once

#include "lfm3_runtime_types.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lfm3_runtime {

enum class JsonFsmState : uint8_t {
    PrefixE = 0,     // Expecting literal: {"e":"
    EmotionVal,      // Inside "e" string value until '"'
    MidEA,           // Expecting literal: ,"a":"
    ActionVal,       // Inside "a" string value until '"'
    MidAT,           // Expecting literal: ,"t":"
    SpeechVal,       // Inside "t" string value until '"' (or '"}')
    SuffixClose,     // Expecting '}' if '"' closed SpeechVal
    Done             // Expecting EOG token
};

class CompactJsonFsm {
public:
    CompactJsonFsm() = default;

    // Pre-indexes the llama_vocab once so per-step logit masking has zero heap allocations.
    [[nodiscard]] RuntimeResult<void> Initialize(const llama_vocab* vocab, int32_t max_speech_tokens = 96) noexcept;

    void Reset() noexcept;

    // Masks invalid tokens in logits[0..n_vocab) in-place according to current FSM state
    // and n-gram repetition/truncation protection.
    void ApplyLogitMask(std::span<float> logits) noexcept;

    // Advances FSM state with the sampled token and returns newly unlocked UTF-8 text
    // if currently inside the "t" field.
    struct StepResult {
        bool is_speech_token{false};
        bool object_complete{false};
        std::string_view piece;
    };
    StepResult OnTokenAccepted(llama_token tok) noexcept;

    [[nodiscard]] JsonFsmState State() const noexcept { return state_; }
    [[nodiscard]] bool IsComplete() const noexcept { return state_ == JsonFsmState::Done; }
    [[nodiscard]] std::string_view GeneratedJson() const noexcept { return generated_json_; }
    [[nodiscard]] int32_t SpeechTokenCount() const noexcept { return speech_tokens_; }

private:
    struct TokenMeta {
        std::string text;
        bool is_eog{false};
        bool is_control{false};
        bool has_unallowed_json_ctrl{false};
        bool has_braces_or_brackets{false};
        bool has_quote{false};
        bool has_backslash{false};
        bool has_non_ascii{false};
        bool has_unallowed_speech_symbol{false};
        bool has_ascii_alpha{false};          // [A-Za-z] outside JSON escape sequences
        bool is_allowed_game_acronym{false};  // Exact whitelist: HP, MP, NPC, BOSS, FPS
        bool has_simplified_char{false};      // High-frequency simplified-only CJK code points
        bool ends_with_close_obj{false}; // e.g. "}
        bool is_pure_ascii_ident{false}; // [a-z0-9_]+
    };

    bool MatchesExpectedLiteral(std::string_view expected, size_t cursor, std::string_view tok_text) const noexcept;
    bool WouldCompleteUtf8After(std::string_view tok_text) const noexcept;
    bool IsRepetitive3Gram(llama_token candidate) const noexcept;

    const llama_vocab* vocab_{nullptr};
    int32_t n_vocab_{0};
    int32_t max_speech_tokens_{96};
    std::vector<TokenMeta> vocab_meta_;
    std::vector<llama_token> close_quote_tokens_;
    std::vector<llama_token> close_brace_tokens_;
    std::vector<llama_token> close_quote_brace_tokens_;
    std::vector<llama_token> eog_tokens_;

    JsonFsmState state_{JsonFsmState::PrefixE};
    size_t literal_cursor_{0};
    int32_t total_tokens_{0};
    int32_t speech_tokens_{0};
    bool in_escape_{false};
    int utf8_bytes_remaining_{0};

    std::string generated_json_;
    std::string current_emotion_;
    std::string current_action_;

    static constexpr size_t kRepWindow = 16;
    std::array<llama_token, kRepWindow> recent_tokens_{};
    size_t recent_count_{0};
};

} // namespace lfm3_runtime
