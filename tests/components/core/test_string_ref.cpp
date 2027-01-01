#include <gtest/gtest.h>

#include "esphome/core/string_ref.h"

#include <iterator>
#include <string>
#include <string_view>  // NOLINT
#include <vector>

namespace esphome::core::testing {

TEST(StringRefStartsWith, ProperPrefixMatches) {
  StringRef ref("FR:R20:12345", 12);
  EXPECT_TRUE(ref.starts_with("FR:"));
}

TEST(StringRefStartsWith, WholeStringIsAPrefixOfItself) {
  StringRef ref("TP96", 4);
  EXPECT_TRUE(ref.starts_with("TP96"));
}

TEST(StringRefStartsWith, PrefixLongerThanViewFails) {
  StringRef ref("TP", 2);
  EXPECT_FALSE(ref.starts_with("TP96"));
}

TEST(StringRefStartsWith, DifferentContentFails) {
  StringRef ref("TP96", 4);
  EXPECT_FALSE(ref.starts_with("FR:"));
}

TEST(StringRefStartsWith, EmptyPrefixAlwaysMatches) {
  StringRef ref("abc", 3);
  EXPECT_TRUE(ref.starts_with(""));
  StringRef empty;
  EXPECT_TRUE(empty.starts_with(""));
}

TEST(StringRefStartsWith, EmptyViewOnlyMatchesEmptyPrefix) {
  StringRef empty;
  EXPECT_FALSE(empty.starts_with("a"));
}

TEST(StringRefStartsWith, WorksOnANonTerminatedBuffer) {
  // The reason the helper exists: a bounded view over a buffer with no
  // terminator anywhere near the viewed bytes.
  const char raw[] = {'R', 'a', 'd', 'o', 'n', 'X'};
  StringRef ref(raw, 5);
  EXPECT_TRUE(ref.starts_with("Radon"));
  EXPECT_FALSE(ref.starts_with("RadonEye"));
  EXPECT_FALSE(ref.starts_with("adon"));
}

TEST(StringRefStartsWith, StdStringOverload) {
  StringRef ref("TP96", 4);
  EXPECT_TRUE(ref.starts_with(std::string("TP")));
  EXPECT_FALSE(ref.starts_with(std::string("96")));
}

TEST(StringRefStartsWith, RefOverloadComparesOnlyTheViewedLength) {
  // The prefix is a bounded view: bytes past its length must not be compared.
  StringRef ref("FR:123", 6);
  StringRef prefix("FR:xyz", 3);
  EXPECT_TRUE(ref.starts_with(prefix));
}

// The generated api messages start their encode only string fields as a null pointer with zero
// length; every member must treat that exactly like the default constructed empty string.
TEST(StringRefNullEmpty, BehavesAsEmptyString) {
  const StringRef null_empty{nullptr, 0};
  const StringRef empty;
  EXPECT_TRUE(null_empty.empty());
  EXPECT_EQ(null_empty.size(), 0u);
  EXPECT_EQ(null_empty.c_str(), nullptr);
  EXPECT_EQ(null_empty.data(), nullptr);
  EXPECT_EQ(null_empty.byte(), nullptr);
  EXPECT_TRUE(null_empty == empty);
  EXPECT_FALSE(null_empty < empty);
  EXPECT_FALSE(empty < null_empty);
  EXPECT_TRUE(null_empty == "");             // NOLINT(readability-container-size-empty) - operator under test
  EXPECT_TRUE(null_empty == std::string());  // NOLINT(readability-container-size-empty) - operator under test
  EXPECT_EQ(null_empty.compare(empty), 0);
  EXPECT_EQ(null_empty.compare(""), 0);
  EXPECT_LT(null_empty.compare("a"), 0);
  EXPECT_TRUE(null_empty.starts_with(""));
  EXPECT_FALSE(null_empty.starts_with("a"));
  EXPECT_EQ(null_empty.str(), std::string());
  EXPECT_EQ(null_empty.substr(0), std::string());
  EXPECT_EQ(null_empty.find('a'), std::string::npos);
  EXPECT_EQ(null_empty.find("a"), std::string::npos);
  EXPECT_EQ(null_empty.find(std::string("a")), std::string::npos);
  char buf[4] = "xyz";
  EXPECT_EQ(null_empty.copy(buf, sizeof(buf)), 0u);
  EXPECT_EQ(null_empty.begin(), null_empty.end());
}

TEST(StringRefNullEmpty, ComparesAgainstText) {
  const StringRef null_empty{nullptr, 0};
  const StringRef text("abc", 3);
  EXPECT_FALSE(null_empty == text);
  EXPECT_FALSE(text == null_empty);
  EXPECT_LT(null_empty.compare(text), 0);
  EXPECT_GT(text.compare(null_empty), 0);
  EXPECT_TRUE(null_empty < text);
  EXPECT_FALSE(text < null_empty);
  EXPECT_TRUE(text.starts_with(null_empty));
}

TEST(StringRefNullEmpty, TwoNullViewsAreEqual) {
  const StringRef a{nullptr, 0};
  const StringRef b{nullptr, 0};
  EXPECT_TRUE(a == b);
  EXPECT_FALSE(a < b);
  EXPECT_EQ(a.compare(b), 0);
  EXPECT_TRUE(a.starts_with(b));
}

// Every iterator endpoint of a null view is the same null position: nothing is dereferenced and
// no offset is applied to the null pointer, so the range is simply empty.
TEST(StringRefNullEmpty, IteratorEndpointsFormAnEmptyRange) {
  const StringRef null_empty{nullptr, 0};
  EXPECT_EQ(null_empty.cbegin(), null_empty.cend());
  EXPECT_EQ(null_empty.rbegin(), null_empty.rend());
  EXPECT_EQ(null_empty.crbegin(), null_empty.crend());
  EXPECT_EQ(std::distance(null_empty.begin(), null_empty.end()), 0);
  size_t visited = 0;
  for (char c : null_empty) {
    (void) c;
    visited++;
  }
  EXPECT_EQ(visited, 0u);
  // NOLINTNEXTLINE(bugprone-string-constructor) - empty range under test
  EXPECT_EQ(std::string(null_empty.begin(), null_empty.end()), std::string());
}

// The pointer and length constructor accepts an empty range at a null pointer; the copy into a
// std::string reads nothing.
TEST(StringRefNullEmpty, ConvertsToEmptyStdString) {
  const StringRef null_empty{nullptr, 0};
  const std::string copy = null_empty.str();
  EXPECT_TRUE(copy.empty());
  EXPECT_EQ(static_cast<std::string>(null_empty), std::string());
  EXPECT_EQ(null_empty.substr(0, 5), std::string());
  std::string target("keep");
  target += null_empty;
  EXPECT_EQ(target, "keep");
}

// The number conversions hand the pointer to the C library; a null view must stop before that.
TEST(StringRefNullEmpty, NumericConversionsReturnZero) {
  const StringRef null_empty{nullptr, 0};
  size_t pos = 99;
  EXPECT_EQ(stoi(null_empty, &pos), 0);
  EXPECT_EQ(pos, 0u);
  pos = 99;
  EXPECT_EQ(stol(null_empty, &pos, 16), 0L);
  EXPECT_EQ(pos, 0u);
  pos = 99;
  EXPECT_EQ(stof(null_empty, &pos), 0.0f);
  EXPECT_EQ(pos, 0u);
  pos = 99;
  EXPECT_EQ(stod(null_empty, &pos), 0.0);
  EXPECT_EQ(pos, 0u);
  EXPECT_EQ(stoi(null_empty), 0);
  EXPECT_EQ(stof(null_empty), 0.0f);
}

TEST(StringRefFind, FindsStdStringAndStringRef) {
  const StringRef ref("Home Assistant 2026.10.0", 24);
  EXPECT_EQ(ref.find(std::string("Home Assistant")), 0u);
  EXPECT_EQ(ref.find(std::string("Assistant")), 5u);
  EXPECT_EQ(ref.find(std::string("Assistant"), 6), std::string::npos);
  EXPECT_EQ(ref.find(std::string("aioesphomeapi")), std::string::npos);
  EXPECT_EQ(ref.find(StringRef("2026", 4)), 15u);
  // Matches std::string for an empty needle
  EXPECT_EQ(ref.find(std::string()), 0u);
  EXPECT_EQ(ref.find(std::string(), 24), 24u);
  EXPECT_EQ(ref.find(std::string(), 25), std::string::npos);
}

TEST(StringRefFind, StaysWithinLength) {
  // The view ends before "def", so a match past its length is not found
  const char *text = "abcdef";
  const StringRef ref(text, 3);
  EXPECT_EQ(ref.find(std::string("cd")), std::string::npos);
  EXPECT_EQ(ref.find(StringRef("bc", 2)), 1u);
  // The needle does not need a null terminator either
  EXPECT_EQ(ref.find(StringRef(text + 1, 1)), 1u);
  // A literal needle is bounded the same way
  EXPECT_EQ(ref.find("cd"), std::string::npos);
  EXPECT_EQ(ref.find("c"), 2u);
}

TEST(StringRefFind, LiteralMatchesStdStringForEmptyNeedle) {
  const StringRef ref("abc", 3);
  EXPECT_EQ(ref.find("", 3), std::string("abc").find("", 3));
  EXPECT_EQ(ref.find("", 4), std::string::npos);
}

TEST(StringRefAccessors, DataPointsAtTheViewedBytes) {
  const char text[] = "hello world";
  const StringRef ref(text + 6, 5);
  EXPECT_EQ(ref.data(), text + 6);
  EXPECT_EQ(ref.data(), ref.c_str());
  EXPECT_EQ(std::string(ref.data(), ref.size()), "world");
}

TEST(StringRefAccessors, FrontAndBackStayWithinLength) {
  // The view ends before the buffer does, so back() must not read past it
  const StringRef ref("abcdef", 3);
  EXPECT_EQ(ref.front(), 'a');
  EXPECT_EQ(ref.back(), 'c');
  const StringRef single("x", 1);
  EXPECT_EQ(single.front(), 'x');
  EXPECT_EQ(single.back(), 'x');
}

TEST(StringRefAccessors, UsableInConstantExpressions) {
  static constexpr StringRef REF = StringRef::from_lit("abc");
  static_assert(REF.data()[1] == 'b');
  static_assert(REF.front() == 'a');
  static_assert(REF.back() == 'c');
}

// The std::string members StringRef copies, checked against std::string over every haystack, needle and pos.
// Each view sits in a buffer that goes on past its end with characters that also appear in some needles, so a
// read past the view shows up as a wrong result.
static const char *const HAYSTACKS[] = {"", "a", "hello world", "abcabc", "aaa", "#"};
static const char *const NEEDLES[] = {"", "o", "lo", "l o", "xyz", "abc", "hello world", "hello world!", "#", "a#"};
static constexpr size_t POSITIONS[] = {0, 1, 2, 4, 5, 10, 11, 12, std::string::npos};

class StringRefStdMembers : public ::testing::TestWithParam<const char *> {
 protected:
  void SetUp() override {
    this->expected_ = GetParam();
    this->buffer_ = this->expected_ + "#a o";
    this->ref_ = StringRef(this->buffer_.data(), this->expected_.size());
  }
  std::string expected_;
  std::string buffer_;
  StringRef ref_;
};

TEST_P(StringRefStdMembers, SearchesMatchStdString) {
  const std::string &exp = this->expected_;
  const StringRef &ref = this->ref_;
  for (const char *needle_text : NEEDLES) {
    const std::string needle = needle_text;
    const StringRef needle_ref(needle);
    for (size_t pos : POSITIONS) {
      SCOPED_TRACE(::testing::Message() << "haystack '" << exp << "' needle '" << needle << "' pos " << pos);
      EXPECT_EQ(ref.rfind(needle_ref, pos), exp.rfind(needle, pos));
      EXPECT_EQ(ref.rfind(needle_text, pos), exp.rfind(needle_text, pos));
      EXPECT_EQ(ref.rfind(needle, pos), exp.rfind(needle, pos));
      EXPECT_EQ(ref.find_first_of(needle_ref, pos), exp.find_first_of(needle, pos));
      EXPECT_EQ(ref.find_first_of(needle_text, pos), exp.find_first_of(needle_text, pos));
      EXPECT_EQ(ref.find_first_of(needle, pos), exp.find_first_of(needle, pos));
      EXPECT_EQ(ref.find_last_of(needle_ref, pos), exp.find_last_of(needle, pos));
      EXPECT_EQ(ref.find_last_of(needle_text, pos), exp.find_last_of(needle_text, pos));
      EXPECT_EQ(ref.find_last_of(needle, pos), exp.find_last_of(needle, pos));
      EXPECT_EQ(ref.find_first_not_of(needle_ref, pos), exp.find_first_not_of(needle, pos));
      EXPECT_EQ(ref.find_first_not_of(needle_text, pos), exp.find_first_not_of(needle_text, pos));
      EXPECT_EQ(ref.find_first_not_of(needle, pos), exp.find_first_not_of(needle, pos));
      EXPECT_EQ(ref.find_last_not_of(needle_ref, pos), exp.find_last_not_of(needle, pos));
      EXPECT_EQ(ref.find_last_not_of(needle_text, pos), exp.find_last_not_of(needle_text, pos));
      EXPECT_EQ(ref.find_last_not_of(needle, pos), exp.find_last_not_of(needle, pos));
      for (size_t count = 0; count <= needle.size(); count++) {
        EXPECT_EQ(ref.find(needle_text, pos, count), exp.find(needle_text, pos, count));
        EXPECT_EQ(ref.rfind(needle_text, pos, count), exp.rfind(needle_text, pos, count));
        EXPECT_EQ(ref.find_first_of(needle_text, pos, count), exp.find_first_of(needle_text, pos, count));
        EXPECT_EQ(ref.find_last_of(needle_text, pos, count), exp.find_last_of(needle_text, pos, count));
        EXPECT_EQ(ref.find_first_not_of(needle_text, pos, count), exp.find_first_not_of(needle_text, pos, count));
        EXPECT_EQ(ref.find_last_not_of(needle_text, pos, count), exp.find_last_not_of(needle_text, pos, count));
      }
    }
  }
  for (char c : std::string("ahlo #")) {
    for (size_t pos : POSITIONS) {
      SCOPED_TRACE(::testing::Message() << "haystack '" << exp << "' char '" << c << "' pos " << pos);
      EXPECT_EQ(ref.rfind(c, pos), exp.rfind(c, pos));
      EXPECT_EQ(ref.find_first_of(c, pos), exp.find_first_of(c, pos));
      EXPECT_EQ(ref.find_last_of(c, pos), exp.find_last_of(c, pos));
      EXPECT_EQ(ref.find_first_not_of(c, pos), exp.find_first_not_of(c, pos));
      EXPECT_EQ(ref.find_last_not_of(c, pos), exp.find_last_not_of(c, pos));
    }
  }
}

static int sign(int v) { return (v > 0) - (v < 0); }

TEST_P(StringRefStdMembers, AffixesAndCompareMatchStdString) {
  const std::string &exp = this->expected_;
  const StringRef &ref = this->ref_;
  for (const char *needle_text : NEEDLES) {
    const std::string needle = needle_text;
    const StringRef needle_ref(needle);
    SCOPED_TRACE(::testing::Message() << "haystack '" << exp << "' needle '" << needle << "'");
    EXPECT_EQ(ref.ends_with(needle_ref), exp.ends_with(needle));
    EXPECT_EQ(ref.ends_with(needle_text), exp.ends_with(needle_text));
    EXPECT_EQ(ref.ends_with(needle), exp.ends_with(needle));
    for (size_t pos = 0; pos <= exp.size(); pos++) {
      for (size_t count : POSITIONS) {
        EXPECT_EQ(sign(ref.compare(pos, count, needle_ref)), sign(exp.compare(pos, count, needle)));
        EXPECT_EQ(sign(ref.compare(pos, count, needle_text)), sign(exp.compare(pos, count, needle_text)));
        EXPECT_EQ(sign(ref.compare(pos, count, needle)), sign(exp.compare(pos, count, needle)));
        for (size_t pos2 = 0; pos2 <= needle.size(); pos2++) {
          EXPECT_EQ(sign(ref.compare(pos, count, needle_ref, pos2, 2)), sign(exp.compare(pos, count, needle, pos2, 2)));
          EXPECT_EQ(sign(ref.compare(pos, count, needle, pos2)), sign(exp.compare(pos, count, needle, pos2)));
          EXPECT_EQ(sign(ref.compare(pos, count, needle_text, pos2)), sign(exp.compare(pos, count, needle_text, pos2)));
        }
      }
    }
  }
  for (char c : std::string("ahd#")) {
    EXPECT_EQ(ref.starts_with(c), exp.starts_with(c));
    EXPECT_EQ(ref.ends_with(c), exp.ends_with(c));
  }
}

TEST_P(StringRefStdMembers, AtReadsTheSameByteAsTheIndexOperator) {
  for (size_t i = 0; i < this->expected_.size(); i++) {
    EXPECT_EQ(&this->ref_.at(i), &this->ref_[i]);
    EXPECT_EQ(this->ref_.at(i), this->expected_.at(i));
  }
}

INSTANTIATE_TEST_SUITE_P(Haystacks, StringRefStdMembers, ::testing::ValuesIn(HAYSTACKS));

TEST(StringRefStdMembers, ComparePastTheEndComparesAnEmptyString) {
  const StringRef ref("abc", 3);
  EXPECT_EQ(ref.compare(4, 1, ""), 0);
  EXPECT_LT(ref.compare(4, 1, "a"), 0);
  EXPECT_EQ(ref.compare(4, 1, StringRef("abc"), 9), 0);
}

TEST(StringRefStdMembers, NullViewIsEmpty) {
  const StringRef null_ref(static_cast<const char *>(nullptr), 0);
  EXPECT_EQ(null_ref.rfind("a"), std::string::npos);
  EXPECT_EQ(null_ref.rfind(""), 0u);
  EXPECT_EQ(null_ref.find_last_not_of("a"), std::string::npos);
  EXPECT_FALSE(null_ref.ends_with('a'));
  EXPECT_TRUE(null_ref.ends_with(""));
  EXPECT_EQ(null_ref.compare(0, 1, ""), 0);
}

// StringRef converts to std::string only. A second conversion to a string view type makes list initialization pick
// std::string's explicit string_view constructor (an error on GCC) and makes the overload pair below ambiguous.
struct BracedMember {
  std::string text;
};
static std::string take_string(const std::string &s) { return s; }
static int overloaded(const std::string & /*s*/) { return 1; }
static int overloaded(std::string_view /*v*/) { return 2; }  // NOLINT

TEST(StringRefStringConversion, BracedFormsAndStringViewOverloadsStillCompile) {
  const StringRef ref("abcdef", 3);
  std::string copy_list = {ref};
  EXPECT_EQ(copy_list, "abc");
  std::string assigned;
  assigned = {ref};
  EXPECT_EQ(assigned, "abc");
  auto make = [&ref]() -> std::string { return {ref}; };
  EXPECT_EQ(make(), "abc");
  EXPECT_EQ(take_string({ref}), "abc");
  std::vector<std::string> list;
  list.push_back({ref});
  EXPECT_EQ(list.at(0), "abc");
  BracedMember member{{ref}};
  EXPECT_EQ(member.text, "abc");
  EXPECT_EQ(overloaded(ref), 1);
}

// A count that makes pos + count wrap past SIZE_MAX is clamped to the end, as std::string does.
TEST(StringRefSubstr, CountThatWrapsIsClampedToTheEnd) {
  const std::string text = "a:23456789";
  const StringRef ref(text);
  EXPECT_EQ(ref.substr(4, ref.find(':') - 4), text.substr(4, text.find(':') - 4));
  EXPECT_EQ(ref.substr(4, std::string::npos - 1), "456789");
  EXPECT_EQ(ref.substr(9, 2), "9");
}

}  // namespace esphome::core::testing
