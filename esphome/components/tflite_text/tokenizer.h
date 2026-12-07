#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome::tflite_text {

/// One for each of the first @p used tokens and zero for the padding, so the model does not attend to it.
inline void fill_attention_mask(int32_t *mask, size_t length, size_t used) {
  const size_t attended = std::min(used, length);
  std::fill_n(mask, attended, 1);
  std::fill_n(mask + attended, length - attended, 0);
}

/// Whether one of the @p count int32 token ids at @p src, which need not be aligned, is negative.
inline bool has_negative_id(const uint8_t *src, size_t count) {
  for (size_t i = 0; i < count; i++) {
    int32_t id;
    memcpy(&id, src + i * sizeof(int32_t), sizeof(int32_t));
    if (id < 0)
      return true;
  }
  return false;
}

/// Whether a model's start and end outputs are a span: finite, in order and not negative. The upper
/// bound keeps the conversion to int defined.
inline bool is_valid_span(float start, float end) {
  return std::isfinite(start) && std::isfinite(end) && start >= 0.0f && end >= start && end < 65536.0f;
}

/// @brief BERT-style WordPiece tokenizer over a vocabulary stored in flash.
///
/// Text is split at ASCII whitespace and punctuation, each punctuation character being
/// a word of its own, and every word is cut into the longest vocabulary pieces from
/// the left; pieces after the first carry the "##" prefix. A word that cannot be cut
/// completely, or is longer than MAX_WORD_BYTES, becomes the unknown token. Only ASCII
/// letters are lower-cased, and other characters are matched as they are.
class WordPieceTokenizer {
 public:
  static constexpr size_t MAX_WORD_BYTES = 100;

  /// The arrays come from code generation and must outlive the tokenizer.
  ///
  /// @param text     The tokens, each NUL-terminated.
  /// @param offsets  The start of each token in @p text, ordered by the token's bytes.
  /// @param ids      The id of the token at the same position in @p offsets.
  WordPieceTokenizer(const uint8_t *text, const uint32_t *offsets, const uint16_t *ids, size_t size,
                     uint16_t unknown_id, uint16_t start_id, uint16_t end_id, uint16_t pad_id, bool lowercase)
      : text_(text),
        offsets_(offsets),
        ids_(ids),
        size_(size),
        unknown_id_(unknown_id),
        start_id_(start_id),
        end_id_(end_id),
        pad_id_(pad_id),
        lowercase_(lowercase) {}

  /// Write the start token, the pieces of @p input and the end token, truncating the
  /// pieces to fit, then pad the rest of @p out.
  ///
  /// @param truncated  When not null, set to whether some of @p input did not fit.
  /// @return the number of tokens before the padding; 0 when @p capacity is below 2.
  size_t encode(const char *input, size_t length, int32_t *out, size_t capacity, bool *truncated = nullptr) const;

  /// The id of the token of @p length bytes, none of them NUL, or -1 when the vocabulary does not have it.
  int32_t find(const char *token, size_t length) const;

 protected:
  /// Append the pieces of one word at @p count, writing no further than @p limit.
  /// @return false when a piece did not fit.
  bool append_word_(const char *word, size_t length, int32_t *out, size_t &count, size_t limit) const;

  const uint8_t *text_;
  const uint32_t *offsets_;
  const uint16_t *ids_;
  size_t size_;
  uint16_t unknown_id_;
  uint16_t start_id_;
  uint16_t end_id_;
  uint16_t pad_id_;
  bool lowercase_;
};

}  // namespace esphome::tflite_text
