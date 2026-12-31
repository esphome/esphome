#include <gtest/gtest.h>

#include "esphome/components/web_server/encoded_url.h"

namespace esphome::web_server::testing {

struct EncodedUrlCase {
  const char *encoded;
  const char *text;
  bool equal;
};

class EncodedUrlTest : public ::testing::TestWithParam<EncodedUrlCase> {};

TEST_P(EncodedUrlTest, Compare) {
  const auto &param = GetParam();
  EXPECT_EQ(encoded_url_equals(StringRef(param.encoded), StringRef(param.text)), param.equal)
      << param.encoded << " and " << param.text;
}

INSTANTIATE_TEST_SUITE_P(EncodedUrl, EncodedUrlTest,
                         ::testing::Values(EncodedUrlCase{"Lamp", "Lamp", true}, EncodedUrlCase{"Lamp", "lamp", false},
                                           EncodedUrlCase{"Lam", "Lamp", false}, EncodedUrlCase{"Lamps", "Lamp", false},
                                           EncodedUrlCase{"Living%20Room", "Living Room", true},
                                           EncodedUrlCase{"Living+Room", "Living Room", true},
                                           EncodedUrlCase{"Living Room", "Living Room", true},
                                           EncodedUrlCase{"A%2BB", "A+B", true}, EncodedUrlCase{"A+B", "A+B", false},
                                           // Either case of the hex digits, and bytes above 127
                                           EncodedUrlCase{"K%c3%BCche", "Küche", true},
                                           // A percent sign without two hex digits stands for itself
                                           EncodedUrlCase{"50%", "50%", true}, EncodedUrlCase{"50%2", "50%2", true},
                                           EncodedUrlCase{"50%zz", "50%zz", true}, EncodedUrlCase{"50%25", "50%", true},
                                           // Decoded once only
                                           EncodedUrlCase{"%2520", "%20", true}));

// Hex digits behind the end of the part do not count
TEST(EncodedUrlBoundsTest, StopsAtTheEndOfThePart) {
  EXPECT_TRUE(encoded_url_equals(StringRef("Lamp%20/toggle", 5), StringRef("Lamp%")));
}

}  // namespace esphome::web_server::testing
