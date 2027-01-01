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

/// Turns a model's start and end outputs into token positions, rounded to the nearest one.
/// @return false unless they are finite, in order and within the @p length tokens of the input.
inline bool to_span(float start, float end, size_t length, int &first, int &last) {
  if (!std::isfinite(start) || !std::isfinite(end))
    return false;
  start = std::round(start);
  end = std::round(end);
  if (start < 0.0f || end < start || end >= static_cast<float>(length))
    return false;
  first = static_cast<int>(start);
  last = static_cast<int>(end);
  return true;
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

/// What fill_text_inputs() did with a payload.
enum class TextFill : uint8_t {
  TEXT_FILL_OK,
  TEXT_FILL_TRUNCATED,   // filled, but some of the text did not fit
  TEXT_FILL_NO_ROOM,     // the input cannot hold the start and end tokens
  TEXT_FILL_EMPTY,       // no word in the text, or no token id
  TEXT_FILL_BAD_ID,      // a negative token id
  TEXT_FILL_NOT_FITTED,  // more token ids than the input holds, or not a whole number of them
};

/// Fill the inputs of a text model, each of @p length entries.
///
/// @param tokenizer  Turns @p src from UTF-8 text into tokens; nullptr when @p src holds int32 token ids.
/// @param mask       The attention mask, or nullptr for a model without one.
/// @param segment    The segment input, or nullptr for a model without one.
inline TextFill fill_text_inputs(const WordPieceTokenizer *tokenizer, const uint8_t *src, size_t size, int32_t *tokens,
                                 int32_t *mask, int32_t *segment, size_t length) {
  TextFill result = TextFill::TEXT_FILL_OK;
  size_t used;
  if (tokenizer != nullptr) {
    bool truncated;
    used = tokenizer->encode(reinterpret_cast<const char *>(src), size, tokens, length, &truncated);
    if (used == 0)
      return TextFill::TEXT_FILL_NO_ROOM;
    if (truncated)
      result = TextFill::TEXT_FILL_TRUNCATED;
    else if (used == 2)  // only the start and end tokens
      return TextFill::TEXT_FILL_EMPTY;
  } else {
    if (size % sizeof(int32_t) != 0 || size / sizeof(int32_t) > length)
      return TextFill::TEXT_FILL_NOT_FITTED;
    used = size / sizeof(int32_t);
    if (used == 0)
      return TextFill::TEXT_FILL_EMPTY;
    if (has_negative_id(src, used))
      return TextFill::TEXT_FILL_BAD_ID;
    // Clear first, so a shorter request cannot reuse the previous call's tail.
    std::fill_n(tokens, length, 0);
    memcpy(tokens, src, size);
  }
  if (mask != nullptr)
    fill_attention_mask(mask, length, used);
  if (segment != nullptr)
    std::fill_n(segment, length, 0);
  return result;
}

}  // namespace esphome::tflite_text
