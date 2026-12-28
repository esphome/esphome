#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>

#include "esphome/components/aes_ccm/aes_ccm.h"

namespace esphome::aes_ccm::testing {

// Reference vector generated with Python `cryptography` AESCCM(tag_length=4),
// using the same AES-128-CCM parameters BTHome advertisements use: a 16-byte
// key, a 13-byte nonce, a 4-byte authentication tag and no associated data.
namespace {
const uint8_t KEY[16] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                         0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};
const uint8_t NONCE[13] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c};
const uint8_t CIPHERTEXT[7] = {0x68, 0xb4, 0xf6, 0xc5, 0x2b, 0xf8, 0xaf};
const uint8_t TAG[4] = {0x48, 0x4d, 0xaa, 0x56};
const uint8_t PLAINTEXT[7] = {0x02, 0x01, 0x64, 0x03, 0x10, 0x8a, 0x01};
}  // namespace

// Xiaomi's parameters differ from BTHome's: a 12-byte nonce and a 1-byte AAD
// (0x11). Generated the same way.
namespace {
const uint8_t NONCE_XIAOMI[12] = {0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b};
const uint8_t AAD_XIAOMI[1] = {0x11};
const uint8_t CIPHERTEXT_XIAOMI[5] = {0xc3, 0x7e, 0x0a, 0x1d, 0x23};
const uint8_t TAG_XIAOMI[4] = {0x98, 0x79, 0x87, 0xc6};
const uint8_t PLAINTEXT_XIAOMI[5] = {0x04, 0x10, 0x02, 0xd4, 0x00};
}  // namespace

// FIPS 197 appendix C.1
TEST(AesCcm, EncryptsOneBlock) {
  const uint8_t in[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                          0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
  const uint8_t expected[16] = {0x69, 0xc4, 0xe0, 0xd8, 0x6a, 0x7b, 0x04, 0x30,
                                0xd8, 0xcd, 0xb7, 0x80, 0x70, 0xb4, 0xc5, 0x5a};
  uint8_t out[16] = {};
  aes128_encrypt_block(KEY, in, out);
  EXPECT_EQ(0, memcmp(out, expected, sizeof(out)));
}

struct KnownVector {
  const char *name;
  const uint8_t *key;
  const uint8_t *nonce;
  size_t nonce_len;
  const uint8_t *aad;
  size_t aad_len;
  const uint8_t *ciphertext;
  size_t ct_len;
  const uint8_t *tag;
  size_t tag_len;
  const uint8_t *plaintext;
};

// NIST SP 800-38C example 1. The length field is wider than 32 bits only with a short nonce.
namespace {
const uint8_t NIST_KEY[16] = {0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47,
                              0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f};
const uint8_t NIST_NONCE[7] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16};
const uint8_t NIST_AAD[8] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
const uint8_t NIST_CIPHERTEXT[4] = {0x71, 0x62, 0x01, 0x5b};
const uint8_t NIST_TAG[4] = {0x4d, 0xac, 0x25, 0x5d};
const uint8_t NIST_PLAINTEXT[4] = {0x20, 0x21, 0x22, 0x23};
}  // namespace

// RFC 3610 packet vector 1: several blocks and an 8-byte tag
namespace {
const uint8_t RFC_KEY[16] = {0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
                             0xc8, 0xc9, 0xca, 0xcb, 0xcc, 0xcd, 0xce, 0xcf};
const uint8_t RFC_NONCE[13] = {0x00, 0x00, 0x00, 0x03, 0x02, 0x01, 0x00, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5};
const uint8_t RFC_AAD[8] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
const uint8_t RFC_CIPHERTEXT[23] = {0x58, 0x8c, 0x97, 0x9a, 0x61, 0xc6, 0x63, 0xd2, 0xf0, 0x66, 0xd0, 0xc2,
                                    0xc0, 0xf9, 0x89, 0x80, 0x6d, 0x5f, 0x6b, 0x61, 0xda, 0xc3, 0x84};
const uint8_t RFC_TAG[8] = {0x17, 0xe8, 0xd1, 0x2c, 0xfd, 0xf9, 0x26, 0xe0};
const uint8_t RFC_PLAINTEXT[23] = {0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13,
                                   0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e};
}  // namespace

// NIST SP 800-38C examples 2 and 3 and RFC 3610 packet vectors 4 and 10: AAD longer than 8 bytes, with the same
// published values as the mbedTLS self-test and test suite. Example 4 needs 65536 bytes of AAD, which the API does not
// accept.
namespace {
const uint8_t NIST_NONCE_LONG[12] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b};
const uint8_t NIST_AAD_LONG[20] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
                                   0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13};
const uint8_t NIST_PLAINTEXT_LONG[24] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b,
                                         0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37};
const uint8_t NIST2_CIPHERTEXT[16] = {0xd2, 0xa1, 0xf0, 0xe0, 0x51, 0xea, 0x5f, 0x62,
                                      0x08, 0x1a, 0x77, 0x92, 0x07, 0x3d, 0x59, 0x3d};
const uint8_t NIST2_TAG[6] = {0x1f, 0xc6, 0x4f, 0xbf, 0xac, 0xcd};
const uint8_t NIST3_CIPHERTEXT[24] = {0xe3, 0xb2, 0x01, 0xa9, 0xf5, 0xb7, 0x1a, 0x7a, 0x9b, 0x1c, 0xea, 0xec,
                                      0xcd, 0x97, 0xe7, 0x0b, 0x61, 0x76, 0xaa, 0xd9, 0xa4, 0x42, 0x8a, 0xa5};
const uint8_t NIST3_TAG[8] = {0x48, 0x43, 0x92, 0xfb, 0xc1, 0xb0, 0x99, 0x51};

const uint8_t RFC_AAD_LONG[12] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b};
const uint8_t RFC_PLAINTEXT_LONG[19] = {0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
                                        0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e};
const uint8_t RFC4_NONCE[13] = {0x00, 0x00, 0x00, 0x06, 0x05, 0x04, 0x03, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5};
const uint8_t RFC4_CIPHERTEXT[19] = {0xa2, 0x8c, 0x68, 0x65, 0x93, 0x9a, 0x9a, 0x79, 0xfa, 0xaa,
                                     0x5c, 0x4c, 0x2a, 0x9d, 0x4a, 0x91, 0xcd, 0xac, 0x8c};
const uint8_t RFC4_TAG[8] = {0x96, 0xc8, 0x61, 0xb9, 0xc9, 0xe6, 0x1e, 0xf1};
const uint8_t RFC10_NONCE[13] = {0x00, 0x00, 0x00, 0x0c, 0x0b, 0x0a, 0x09, 0xa0, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5};
const uint8_t RFC10_CIPHERTEXT[19] = {0x07, 0x34, 0x25, 0x94, 0x15, 0x77, 0x85, 0x15, 0x2b, 0x07,
                                      0x40, 0x98, 0x33, 0x0a, 0xbb, 0x14, 0x1b, 0x94, 0x7b};
const uint8_t RFC10_TAG[10] = {0x56, 0x6a, 0xa9, 0x40, 0x6b, 0x4d, 0x99, 0x99, 0x88, 0xdd};
}  // namespace

constexpr KnownVector VECTORS[] = {
    {"bthome", KEY, NONCE, sizeof(NONCE), nullptr, 0, CIPHERTEXT, sizeof(CIPHERTEXT), TAG, sizeof(TAG), PLAINTEXT},
    {"xiaomi", KEY, NONCE_XIAOMI, sizeof(NONCE_XIAOMI), AAD_XIAOMI, sizeof(AAD_XIAOMI), CIPHERTEXT_XIAOMI,
     sizeof(CIPHERTEXT_XIAOMI), TAG_XIAOMI, sizeof(TAG_XIAOMI), PLAINTEXT_XIAOMI},
    {"shortest nonce", NIST_KEY, NIST_NONCE, sizeof(NIST_NONCE), NIST_AAD, sizeof(NIST_AAD), NIST_CIPHERTEXT,
     sizeof(NIST_CIPHERTEXT), NIST_TAG, sizeof(NIST_TAG), NIST_PLAINTEXT},
    {"several blocks", RFC_KEY, RFC_NONCE, sizeof(RFC_NONCE), RFC_AAD, sizeof(RFC_AAD), RFC_CIPHERTEXT,
     sizeof(RFC_CIPHERTEXT), RFC_TAG, sizeof(RFC_TAG), RFC_PLAINTEXT},
    {"16-byte aad", NIST_KEY, NIST_NONCE_LONG, 8, NIST_AAD_LONG, 16, NIST2_CIPHERTEXT, sizeof(NIST2_CIPHERTEXT),
     NIST2_TAG, sizeof(NIST2_TAG), NIST_PLAINTEXT_LONG},
    {"20-byte aad", NIST_KEY, NIST_NONCE_LONG, sizeof(NIST_NONCE_LONG), NIST_AAD_LONG, sizeof(NIST_AAD_LONG),
     NIST3_CIPHERTEXT, sizeof(NIST3_CIPHERTEXT), NIST3_TAG, sizeof(NIST3_TAG), NIST_PLAINTEXT_LONG},
    {"12-byte aad", RFC_KEY, RFC4_NONCE, sizeof(RFC4_NONCE), RFC_AAD_LONG, sizeof(RFC_AAD_LONG), RFC4_CIPHERTEXT,
     sizeof(RFC4_CIPHERTEXT), RFC4_TAG, sizeof(RFC4_TAG), RFC_PLAINTEXT_LONG},
    {"12-byte aad, 10-byte tag", RFC_KEY, RFC10_NONCE, sizeof(RFC10_NONCE), RFC_AAD_LONG, sizeof(RFC_AAD_LONG),
     RFC10_CIPHERTEXT, sizeof(RFC10_CIPHERTEXT), RFC10_TAG, sizeof(RFC10_TAG), RFC_PLAINTEXT_LONG},
};

TEST(AesCcm, DecryptsKnownVectors) {
  for (const KnownVector &v : VECTORS) {
    SCOPED_TRACE(v.name);
    uint8_t out[32] = {};
    EXPECT_TRUE(
        auth_decrypt(v.key, v.nonce, v.nonce_len, v.aad, v.aad_len, v.ciphertext, v.ct_len, out, v.tag, v.tag_len));
    EXPECT_EQ(0, memcmp(out, v.plaintext, v.ct_len));
  }
}

TEST(AesCcm, RejectsKnownVectorsWithAChangedTag) {
  for (const KnownVector &v : VECTORS) {
    SCOPED_TRACE(v.name);
    uint8_t tag[16];
    memcpy(tag, v.tag, v.tag_len);
    tag[v.tag_len - 1] ^= 0x01;
    uint8_t out[32] = {};
    EXPECT_FALSE(
        auth_decrypt(v.key, v.nonce, v.nonce_len, v.aad, v.aad_len, v.ciphertext, v.ct_len, out, tag, v.tag_len));
  }
}

// One changed bit in any input fails the tag check
TEST(AesCcm, RejectsAChangedInput) {
  uint8_t key[sizeof(KEY)];
  uint8_t aad[sizeof(AAD_XIAOMI)];
  uint8_t ciphertext[sizeof(CIPHERTEXT_XIAOMI)];
  uint8_t tag[sizeof(TAG_XIAOMI)];
  memcpy(key, KEY, sizeof(key));
  memcpy(aad, AAD_XIAOMI, sizeof(aad));
  memcpy(ciphertext, CIPHERTEXT_XIAOMI, sizeof(ciphertext));
  memcpy(tag, TAG_XIAOMI, sizeof(tag));
  const struct {
    const char *name;
    uint8_t *byte;
  } changes[] = {{"key", key}, {"aad", aad}, {"ciphertext", ciphertext}, {"tag", tag}};
  uint8_t out[sizeof(PLAINTEXT_XIAOMI)] = {};
  for (const auto &change : changes) {
    SCOPED_TRACE(change.name);
    *change.byte ^= 0x01;
    EXPECT_FALSE(auth_decrypt(key, NONCE_XIAOMI, sizeof(NONCE_XIAOMI), aad, sizeof(aad), ciphertext, sizeof(ciphertext),
                              out, tag, sizeof(tag)));
    *change.byte ^= 0x01;
  }
}

TEST(AesCcm, DecryptsSeveralBlocksInPlace) {
  uint8_t buf[sizeof(RFC_CIPHERTEXT)];
  memcpy(buf, RFC_CIPHERTEXT, sizeof(buf));
  ASSERT_TRUE(auth_decrypt(RFC_KEY, RFC_NONCE, sizeof(RFC_NONCE), RFC_AAD, sizeof(RFC_AAD), buf, sizeof(buf), buf,
                           RFC_TAG, sizeof(RFC_TAG)));
  EXPECT_EQ(0, memcmp(buf, RFC_PLAINTEXT, sizeof(buf)));
}

TEST(AesCcm, EncryptsKnownVectors) {
  for (const KnownVector &v : VECTORS) {
    SCOPED_TRACE(v.name);
    uint8_t out[32] = {};
    uint8_t tag[16] = {};
    EXPECT_TRUE(
        encrypt_and_tag(v.key, v.nonce, v.nonce_len, v.aad, v.aad_len, v.plaintext, v.ct_len, out, tag, v.tag_len));
    EXPECT_EQ(0, memcmp(out, v.ciphertext, v.ct_len));
    EXPECT_EQ(0, memcmp(tag, v.tag, v.tag_len));
  }
}

TEST(AesCcm, EncryptsWhenTheTagReusesThePlaintextBuffer) {
  uint8_t buf[sizeof(RFC_PLAINTEXT)];
  memcpy(buf, RFC_PLAINTEXT, sizeof(buf));
  uint8_t out[sizeof(RFC_CIPHERTEXT)] = {};
  ASSERT_TRUE(encrypt_and_tag(RFC_KEY, RFC_NONCE, sizeof(RFC_NONCE), RFC_AAD, sizeof(RFC_AAD), buf, sizeof(buf), out,
                              buf, sizeof(RFC_TAG)));
  EXPECT_EQ(0, memcmp(out, RFC_CIPHERTEXT, sizeof(out)));
  EXPECT_EQ(0, memcmp(buf, RFC_TAG, sizeof(RFC_TAG)));
}

TEST(AesCcm, EncryptsWhenTheNonceIsInTheCiphertextBuffer) {
  uint8_t buf[sizeof(RFC_CIPHERTEXT)];
  memcpy(buf, RFC_NONCE, sizeof(RFC_NONCE));
  uint8_t tag[sizeof(RFC_TAG)] = {};
  ASSERT_TRUE(encrypt_and_tag(RFC_KEY, buf, sizeof(RFC_NONCE), RFC_AAD, sizeof(RFC_AAD), RFC_PLAINTEXT,
                              sizeof(RFC_PLAINTEXT), buf, tag, sizeof(tag)));
  EXPECT_EQ(0, memcmp(buf, RFC_CIPHERTEXT, sizeof(buf)));
  EXPECT_EQ(0, memcmp(tag, RFC_TAG, sizeof(tag)));
}

TEST(AesCcm, DecryptsWhenTheNonceIsInThePlaintextBuffer) {
  uint8_t buf[sizeof(RFC_PLAINTEXT)];
  memcpy(buf, RFC_NONCE, sizeof(RFC_NONCE));
  ASSERT_TRUE(auth_decrypt(RFC_KEY, buf, sizeof(RFC_NONCE), RFC_AAD, sizeof(RFC_AAD), RFC_CIPHERTEXT,
                           sizeof(RFC_CIPHERTEXT), buf, RFC_TAG, sizeof(RFC_TAG)));
  EXPECT_EQ(0, memcmp(buf, RFC_PLAINTEXT, sizeof(buf)));
}

TEST(AesCcm, DecryptsWhatItEncryptedInPlace) {
  // Lengths and AAD around the block borders
  for (size_t aad_len : {0, 1, 14, 15, 30, 31}) {
    for (size_t len : {0, 1, 15, 16, 17, 40}) {
      uint8_t aad[31], buf[40], tag[8];
      for (size_t i = 0; i < sizeof(aad); i++)
        aad[i] = i * 3;
      for (size_t i = 0; i < sizeof(buf); i++)
        buf[i] = i;
      ASSERT_TRUE(encrypt_and_tag(KEY, NONCE, sizeof(NONCE), aad, aad_len, buf, len, buf, tag, sizeof(tag)));
      ASSERT_TRUE(auth_decrypt(KEY, NONCE, sizeof(NONCE), aad, aad_len, buf, len, buf, tag, sizeof(tag)));
      for (size_t i = 0; i < sizeof(buf); i++)
        ASSERT_EQ(buf[i], i);
    }
  }
}

TEST(AesCcm, RejectsSizesOutOfRange) {
  struct Sizes {
    size_t nonce;
    size_t tag;
  };
  const uint8_t zeros[18] = {};
  uint8_t out[sizeof(PLAINTEXT)] = {};
  uint8_t tag[18];
  for (const Sizes &sizes : {Sizes{6, 4}, Sizes{14, 4}, Sizes{13, 2}, Sizes{13, 5}, Sizes{13, 18}}) {
    memset(out, 0xEE, sizeof(out));
    EXPECT_FALSE(
        auth_decrypt(KEY, zeros, sizes.nonce, nullptr, 0, CIPHERTEXT, sizeof(CIPHERTEXT), out, zeros, sizes.tag));
    EXPECT_EQ(out[0], 0xEE) << "nonce " << sizes.nonce << " tag " << sizes.tag;

    memset(tag, 0xEE, sizeof(tag));
    EXPECT_FALSE(
        encrypt_and_tag(KEY, zeros, sizes.nonce, nullptr, 0, PLAINTEXT, sizeof(PLAINTEXT), out, tag, sizes.tag));
    EXPECT_EQ(out[0], 0xEE) << "nonce " << sizes.nonce << " tag " << sizes.tag;
    EXPECT_EQ(tag[0], 0xEE) << "nonce " << sizes.nonce << " tag " << sizes.tag;
  }
}

// More than 255 blocks, AAD that does not fit in one block, and the longest tag. The ciphertext is all zeros, so that
// only the tag has to be stored. Generated the same way, with tag_length=16.
TEST(AesCcm, AuthenticatesLongDataWithEveryTagByte) {
  const uint8_t nonce[10] = {0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29};
  uint8_t tag[16] = {0x1e, 0xda, 0x1b, 0xc3, 0xdd, 0x01, 0x46, 0x46, 0x28, 0x4c, 0xf9, 0x54, 0x29, 0xf1, 0x01, 0xa8};
  uint8_t aad[300];
  for (size_t i = 0; i < sizeof(aad); i++)
    aad[i] = static_cast<uint8_t>(i);
  const uint8_t ciphertext[4112] = {};
  uint8_t out[sizeof(ciphertext)];
  auto decrypt = [&]() {
    return auth_decrypt(KEY, nonce, sizeof(nonce), aad, sizeof(aad), ciphertext, sizeof(ciphertext), out, tag,
                        sizeof(tag));
  };
  EXPECT_TRUE(decrypt());
  for (uint8_t &byte : tag) {
    byte ^= 0x80;
    EXPECT_FALSE(decrypt());
    byte ^= 0x80;
  }
}

}  // namespace esphome::aes_ccm::testing
