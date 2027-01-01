#include "aes_ccm.h"

#include <algorithm>
#include <cstring>
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::aes_ccm {

namespace {

// AES-128 forward cipher only — CCM uses the block cipher in the encrypt
// direction for both the CTR keystream and the CBC-MAC.
constexpr uint8_t SBOX[256] PROGMEM = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,  //
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,  //
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,  //
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,  //
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,  //
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,  //
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,  //
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,  //
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,  //
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,  //
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,  //
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,  //
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,  //
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,  //
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,  //
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,  //
};

inline uint8_t sub_byte(uint8_t x) { return progmem_read_byte(&SBOX[x]); }

constexpr uint8_t RCON[11] PROGMEM = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};

inline uint8_t xtime(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x & 0x80) ? 0x1b : 0x00)); }

// AES-128 forward cipher with on-the-fly key schedule.
class Aes128 {
 public:
  explicit Aes128(const uint8_t key[16]) {
    memcpy(this->rk_, key, 16);
    for (size_t i = 16; i < 176; i += 4) {
      uint8_t t[4] = {this->rk_[i - 4], this->rk_[i - 3], this->rk_[i - 2], this->rk_[i - 1]};
      if (i % 16 == 0) {
        const uint8_t tmp = t[0];
        t[0] = static_cast<uint8_t>(sub_byte(t[1]) ^ progmem_read_byte(&RCON[i / 16]));
        t[1] = sub_byte(t[2]);
        t[2] = sub_byte(t[3]);
        t[3] = sub_byte(tmp);
      }
      for (size_t j = 0; j < 4; j++)
        this->rk_[i + j] = static_cast<uint8_t>(this->rk_[i - 16 + j] ^ t[j]);
    }
  }

  void encrypt(const uint8_t in[16], uint8_t out[16]) const {
    uint8_t s[16];
    memcpy(s, in, 16);
    for (size_t i = 0; i < 16; i++)
      s[i] ^= this->rk_[i];

    for (size_t round = 1; round < 10; round++) {
      for (uint8_t &b : s)
        b = sub_byte(b);
      shift_rows(s);
      for (size_t c = 0; c < 4; c++) {
        uint8_t *col = s + c * 4;
        const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
        const uint8_t h = static_cast<uint8_t>(a0 ^ a1 ^ a2 ^ a3);
        col[0] ^= static_cast<uint8_t>(h ^ xtime(static_cast<uint8_t>(a0 ^ a1)));
        col[1] ^= static_cast<uint8_t>(h ^ xtime(static_cast<uint8_t>(a1 ^ a2)));
        col[2] ^= static_cast<uint8_t>(h ^ xtime(static_cast<uint8_t>(a2 ^ a3)));
        col[3] ^= static_cast<uint8_t>(h ^ xtime(static_cast<uint8_t>(a3 ^ a0)));
      }
      for (size_t i = 0; i < 16; i++)
        s[i] ^= this->rk_[round * 16 + i];
    }

    for (uint8_t &b : s)
      b = sub_byte(b);
    shift_rows(s);
    for (size_t i = 0; i < 16; i++)
      s[i] ^= this->rk_[160 + i];
    memcpy(out, s, 16);
  }

 protected:
  static void shift_rows(uint8_t s[16]) {
    uint8_t t = s[1];
    s[1] = s[5];
    s[5] = s[9];
    s[9] = s[13];
    s[13] = t;
    t = s[2];
    s[2] = s[10];
    s[10] = t;
    t = s[6];
    s[6] = s[14];
    s[14] = t;
    t = s[3];
    s[3] = s[15];
    s[15] = s[11];
    s[11] = s[7];
    s[7] = t;
  }

  uint8_t rk_[176];
};

}  // namespace

void aes128_encrypt_block(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  Aes128 aes(key);
  aes.encrypt(in, out);
}

namespace {

// CCM (RFC 3610) for one message
class Ccm {
 public:
  // A copy of the nonce, so that writing the output cannot change it when the buffers overlap
  Ccm(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, size_t tag_len)
      : aes_(key), nonce_len_(nonce_len), tag_len_(tag_len) {
    memcpy(this->nonce_, nonce, nonce_len);
  }

  static bool sizes_allowed(size_t nonce_len, size_t tag_len) {
    return nonce_len >= 7 && nonce_len <= 13 && tag_len >= 4 && tag_len <= 16 && tag_len % 2 == 0;
  }

  // Encrypts or decrypts with the key stream S_1, S_2, ...
  void crypt(const uint8_t *in, size_t len, uint8_t *out) const {
    uint8_t stream[16];
    for (size_t off = 0; off < len; off += 16) {
      this->encrypt_block_(this->length_size_() - 1, off / 16 + 1, stream);
      const size_t n = std::min(static_cast<size_t>(16), len - off);
      for (size_t i = 0; i < n; i++)
        out[off + i] = static_cast<uint8_t>(in[off + i] ^ stream[i]);
    }
  }

  // The tag as it is transmitted; only its first tag_len bytes are meant to be used
  void make_tag(const uint8_t *aad, size_t aad_len, const uint8_t *plaintext, size_t len, uint8_t tag[16]) const {
    // CBC-MAC over B_0 | (formatted AAD) | plaintext
    this->encrypt_block_((aad_len > 0 ? 0x40 : 0x00) | (((this->tag_len_ - 2) / 2) << 3) | (this->length_size_() - 1),
                         len, tag);
    if (aad_len > 0) {
      // Only the < 2^16-2^8 encoding is needed for short AAD.
      uint8_t blk[16] = {0};
      put_be16(blk, aad_len);
      size_t n = std::min(sizeof(blk) - 2, aad_len);
      memcpy(blk + 2, aad, n);
      this->add_block_(tag, blk, sizeof(blk));
      for (size_t off = n; off < aad_len; off += n) {
        n = std::min(sizeof(blk), aad_len - off);
        this->add_block_(tag, aad + off, n);
      }
    }
    for (size_t off = 0; off < len; off += 16)
      this->add_block_(tag, plaintext + off, std::min(static_cast<size_t>(16), len - off));

    // S_0 masks the tag
    uint8_t s0[16];
    this->encrypt_block_(this->length_size_() - 1, 0, s0);
    for (size_t i = 0; i < 16; i++)
      tag[i] ^= s0[i];
  }

 private:
  // L in the RFC: the width of the length and of the block counter
  size_t length_size_() const { return 15 - this->nonce_len_; }

  // The blocks B_0 and A_i: flags | nonce | number (big-endian)
  void encrypt_block_(uint8_t flags, uint32_t number, uint8_t out[16]) const {
    uint8_t block[16] = {flags};
    memcpy(block + 1, this->nonce_, this->nonce_len_);
    // Shifting a 32-bit value by 32 or more is undefined
    const size_t used = std::min(this->length_size_(), sizeof(number));
    for (size_t i = 0; i < used; i++)
      block[15 - i] = static_cast<uint8_t>(number >> (8 * i));
    this->aes_.encrypt(block, out);
  }

  void add_block_(uint8_t mac[16], const uint8_t *data, size_t len) const {
    for (size_t i = 0; i < len; i++)
      mac[i] ^= data[i];
    this->aes_.encrypt(mac, mac);
  }

  const Aes128 aes_;
  uint8_t nonce_[13];
  size_t nonce_len_;
  size_t tag_len_;
};

}  // namespace

bool encrypt_and_tag(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, const uint8_t *aad, size_t aad_len,
                     const uint8_t *plaintext, size_t len, uint8_t *ciphertext, uint8_t *tag, size_t tag_len) {
  if (!Ccm::sizes_allowed(nonce_len, tag_len))
    return false;
  const Ccm ccm(key, nonce, nonce_len, tag_len);
  uint8_t full_tag[16];
  ccm.make_tag(aad, aad_len, plaintext, len, full_tag);
  ccm.crypt(plaintext, len, ciphertext);
  memcpy(tag, full_tag, tag_len);
  return true;
}

bool auth_decrypt(const uint8_t key[16], const uint8_t *nonce, size_t nonce_len, const uint8_t *aad, size_t aad_len,
                  const uint8_t *ciphertext, size_t ct_len, uint8_t *plaintext, const uint8_t *tag, size_t tag_len) {
  if (!Ccm::sizes_allowed(nonce_len, tag_len))
    return false;
  const Ccm ccm(key, nonce, nonce_len, tag_len);
  ccm.crypt(ciphertext, ct_len, plaintext);
  uint8_t expected[16];
  ccm.make_tag(aad, aad_len, plaintext, ct_len, expected);
  return constant_time_equals(expected, tag, tag_len);
}

}  // namespace esphome::aes_ccm
