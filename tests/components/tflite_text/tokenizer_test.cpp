#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

#include "esphome/components/tflite_text/tokenizer.h"

namespace esphome::tflite_text::testing {

namespace {
constexpr int32_t PAD = 0, UNK = 1, CLS = 2, SEP = 3, HELLO = 4, WORLD = 5, S = 6, BANG = 7, UN = 8, ABLE = 9,
                  CAFE = 10;

/// Builds the arrays code generation would emit for these tokens.
class Vocabulary {
 public:
  explicit Vocabulary(const std::vector<std::string> &tokens) {
    std::vector<uint16_t> order(tokens.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](uint16_t a, uint16_t b) { return tokens[a] < tokens[b]; });
    for (uint16_t id : order) {
      this->offsets.push_back(this->text.size());
      this->ids.push_back(id);
      this->text.insert(this->text.end(), tokens[id].begin(), tokens[id].end());
      this->text.push_back(0);
    }
  }
  WordPieceTokenizer tokenizer(bool lowercase = true) const {
    return {this->text.data(), this->offsets.data(), this->ids.data(), this->ids.size(), UNK, CLS, SEP, PAD, lowercase};
  }
  std::vector<uint8_t> text;
  std::vector<uint32_t> offsets;
  std::vector<uint16_t> ids;
};

const Vocabulary VOCABULARY({"[PAD]", "[UNK]", "[CLS]", "[SEP]", "hello", "world", "##s", "!", "un", "##able",
                             "caf\xC3\xA9"});

std::vector<int32_t> encode(const std::string &text, size_t capacity = 8, bool lowercase = true) {
  std::vector<int32_t> out(capacity, -1);
  out.resize(VOCABULARY.tokenizer(lowercase).encode(text.data(), text.size(), out.data(), capacity));
  return out;
}
}  // namespace

TEST(WordPieceTokenizerTest, WordsAndPunctuationAreFramedByTheSpecialTokens) {
  EXPECT_EQ(encode("Hello  world!\n"), (std::vector<int32_t>{CLS, HELLO, WORLD, BANG, SEP}));
}

TEST(WordPieceTokenizerTest, AWordIsCutIntoTheLongestPieces) {
  EXPECT_EQ(encode("worlds unables"), (std::vector<int32_t>{CLS, WORLD, S, UN, ABLE, S, SEP}));
}

TEST(WordPieceTokenizerTest, AWordThatCannotBeCutCompletelyIsUnknown) {
  EXPECT_EQ(encode("worldx hello"), (std::vector<int32_t>{CLS, UNK, HELLO, SEP}));
}

TEST(WordPieceTokenizerTest, AnOverlongWordIsUnknown) {
  EXPECT_EQ(encode(std::string(WordPieceTokenizer::MAX_WORD_BYTES + 1, 's')), (std::vector<int32_t>{CLS, UNK, SEP}));
}

TEST(WordPieceTokenizerTest, LowercasingCanBeTurnedOff) {
  EXPECT_EQ(encode("Hello", 8, false), (std::vector<int32_t>{CLS, UNK, SEP}));
}

TEST(WordPieceTokenizerTest, MultiByteCharactersMatchAsStored) {
  EXPECT_EQ(encode("caf\xC3\xA9s caf\xC3"), (std::vector<int32_t>{CLS, CAFE, S, UNK, SEP}));
}

TEST(WordPieceTokenizerTest, TheEndTokenSurvivesTruncation) {
  EXPECT_EQ(encode("hello world hello", 4), (std::vector<int32_t>{CLS, HELLO, WORLD, SEP}));
  EXPECT_EQ(encode("worlds", 3), (std::vector<int32_t>{CLS, WORLD, SEP}));
  // A word that is unknown stays unknown even when only its first piece would fit.
  EXPECT_EQ(encode("worldx", 3), (std::vector<int32_t>{CLS, UNK, SEP}));
}

TEST(WordPieceTokenizerTest, TheRestIsPadded) {
  std::vector<int32_t> out(6, -1);
  EXPECT_EQ(VOCABULARY.tokenizer().encode("hello", 5, out.data(), out.size()), 3u);
  EXPECT_EQ(out, (std::vector<int32_t>{CLS, HELLO, SEP, PAD, PAD, PAD}));
}

TEST(WordPieceTokenizerTest, EmptyTextAndNoRoom) {
  EXPECT_EQ(encode(""), (std::vector<int32_t>{CLS, SEP}));
  EXPECT_TRUE(encode("hello", 1).empty());
}

TEST(WordPieceTokenizerTest, ReportsTextThatDidNotFit) {
  int32_t out[4];
  bool truncated = true;
  const auto &tokenizer = VOCABULARY.tokenizer();
  tokenizer.encode("hello world  \n", 14, out, 4, &truncated);
  EXPECT_FALSE(truncated);  // only separators are left over
  tokenizer.encode("hello world hello", 17, out, 4, &truncated);
  EXPECT_TRUE(truncated);
  tokenizer.encode("hello worlds", 12, out, 4, &truncated);
  EXPECT_TRUE(truncated);  // a piece of the last word is missing
}

TEST(TextInputTest, TheMaskCoversTheTokensAndNotThePadding) {
  int32_t mask[5]{7, 7, 7, 7, 7};
  fill_attention_mask(mask, 5, 3);
  EXPECT_EQ(std::vector<int32_t>(mask, mask + 5), (std::vector<int32_t>{1, 1, 1, 0, 0}));
  fill_attention_mask(mask, 5, 9);
  EXPECT_EQ(std::vector<int32_t>(mask, mask + 5), (std::vector<int32_t>{1, 1, 1, 1, 1}));
}

TEST(TextInputTest, NegativeIdsAreFoundInAnUnalignedPayload) {
  const int32_t ids[]{101, -1};
  uint8_t bytes[sizeof(ids) + 1];
  memcpy(bytes + 1, ids, sizeof(ids));
  EXPECT_FALSE(has_negative_id(bytes + 1, 1));
  EXPECT_TRUE(has_negative_id(bytes + 1, 2));
}

TEST(TextDecoderTest, ASpanIsRoundedAndWithinTheInput) {
  int first = 0;
  int last = 0;
  ASSERT_TRUE(to_span(1.9999f, 6.9999f, 8, first, last));
  EXPECT_EQ(first, 2);
  EXPECT_EQ(last, 7);
  EXPECT_FALSE(to_span(0.0f, 8.0f, 8, first, last));
  EXPECT_FALSE(to_span(-1.0f, 7.0f, 8, first, last));
  EXPECT_FALSE(to_span(7.0f, 2.0f, 8, first, last));
  EXPECT_FALSE(to_span(std::numeric_limits<float>::quiet_NaN(), 1.0f, 8, first, last));
}

TextFill fill(const WordPieceTokenizer *tokenizer, const void *src, size_t size, std::vector<int32_t> (&inputs)[3]) {
  return fill_text_inputs(tokenizer, static_cast<const uint8_t *>(src), size, inputs[0].data(), inputs[1].data(),
                          inputs[2].data(), inputs[0].size());
}

TEST(TextInputTest, TextFillsTheTokensTheMaskAndTheSegment) {
  std::vector<int32_t> inputs[3]{{9, 9, 9, 9, 9}, {9, 9, 9, 9, 9}, {9, 9, 9, 9, 9}};
  const auto tokenizer = VOCABULARY.tokenizer();
  ASSERT_EQ(fill(&tokenizer, "hello", 5, inputs), TextFill::TEXT_FILL_OK);
  EXPECT_EQ(inputs[0], (std::vector<int32_t>{CLS, HELLO, SEP, PAD, PAD}));
  EXPECT_EQ(inputs[1], (std::vector<int32_t>{1, 1, 1, 0, 0}));
  EXPECT_EQ(inputs[2], (std::vector<int32_t>(5, 0)));
  EXPECT_EQ(fill(&tokenizer, " \n ", 3, inputs), TextFill::TEXT_FILL_EMPTY);
}

TEST(TextInputTest, AShorterListOfIdsLeavesNothingOfTheLastOne) {
  std::vector<int32_t> inputs[3]{{9, 9, 9, 9}, {9, 9, 9, 9}, {9, 9, 9, 9}};
  const int32_t ids[]{101, 102, 103, 104, 105};
  ASSERT_EQ(fill(nullptr, ids, 2 * sizeof(int32_t), inputs), TextFill::TEXT_FILL_OK);
  EXPECT_EQ(inputs[0], (std::vector<int32_t>{101, 102, 0, 0}));
  EXPECT_EQ(inputs[1], (std::vector<int32_t>{1, 1, 0, 0}));
  EXPECT_EQ(fill(nullptr, ids, 0, inputs), TextFill::TEXT_FILL_EMPTY);
  EXPECT_EQ(fill(nullptr, ids, 6, inputs), TextFill::TEXT_FILL_NOT_FITTED);
  EXPECT_EQ(fill(nullptr, ids, sizeof(ids), inputs), TextFill::TEXT_FILL_NOT_FITTED);
}

}  // namespace esphome::tflite_text::testing
