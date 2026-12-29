// This component was developed using knowledge gathered by a number
// of people who reverse-engineered the Shelly 3EM:
//
// @AndreKR on GitHub
// Axel (@Axel830 on GitHub)
// Marko (@goodkiller on GitHub)
// Michaël Piron (@michaelpiron on GitHub)
// Theo Arends (@arendst on GitHub)

#include "ade7880.h"

namespace esphome::ade7880 {

// Register types
// unsigned 8-bit (uint8_t)
// signed 10-bit - 16-bit ZP on wire (int16_t, needs sign extension)
// unsigned 16-bit (uint16_t)
// unsigned 20-bit - 32-bit ZP on wire (uint32_t)
// signed 24-bit - 32-bit ZPSE on wire (int32_t, needs sign extension)
// signed 24-bit - 32-bit ZP on wire (int32_t, needs sign extension)
// signed 24-bit - 32-bit SE on wire (int32_t)
// signed 28-bit - 32-bit ZP on wire (int32_t, needs sign extension)
// unsigned 32-bit (uint32_t)
// signed 32-bit (int32_t)

uint8_t ADE7880::read_u8_register16_(uint16_t a_register) {
  uint8_t in{0};
  this->read_byte_reg16(a_register, &in);
  return in;
}

bool ADE7880::read_s16_register16_(uint16_t a_register, int16_t *value) {
  int16_t in;
  if (this->read_register16(a_register, reinterpret_cast<uint8_t *>(&in), sizeof(in)) != i2c::ERROR_OK)
    return false;
  *value = convert_big_endian(in);
  return true;
}

uint16_t ADE7880::read_u16_register16_(uint16_t a_register) {
  uint16_t in;
  this->read_register16(a_register, reinterpret_cast<uint8_t *>(&in), sizeof(in));
  return convert_big_endian(in);
}

bool ADE7880::read_s24zp_register16_(uint16_t a_register, int32_t *value) {
  // s24zp means 24 bit signed value in the lower 24 bits of a 32-bit register
  uint32_t in;
  if (this->read_register16(a_register, reinterpret_cast<uint8_t *>(&in), sizeof(in)) != i2c::ERROR_OK)
    return false;
  *value = sign_extend<24>(convert_big_endian(in));
  return true;
}

bool ADE7880::read_s32_register16_(uint16_t a_register, int32_t *value) {
  int32_t in;
  if (this->read_register16(a_register, reinterpret_cast<uint8_t *>(&in), sizeof(in)) != i2c::ERROR_OK)
    return false;
  *value = convert_big_endian(in);
  return true;
}

uint32_t ADE7880::read_u32_register16_(uint16_t a_register) {
  uint32_t in;
  this->read_register16(a_register, reinterpret_cast<uint8_t *>(&in), sizeof(in));
  return convert_big_endian(in);
}

void ADE7880::write_u8_register16_(uint16_t a_register, uint8_t value) { this->write_byte_reg16(a_register, value); }

void ADE7880::write_s10zp_register16_(uint16_t a_register, int16_t value) {
  int16_t out = convert_big_endian(value & 0x03FF);
  this->write_register16(a_register, reinterpret_cast<uint8_t *>(&out), sizeof(out));
}

void ADE7880::write_u16_register16_(uint16_t a_register, uint16_t value) {
  uint16_t out = convert_big_endian(value);
  this->write_register16(a_register, reinterpret_cast<uint8_t *>(&out), sizeof(out));
}

void ADE7880::write_s24zpse_register16_(uint16_t a_register, int32_t value) {
  // s24zpse means a 24-bit signed value, sign-extended to 28 bits, in the lower 28 bits of a 32-bit register
  int32_t out = convert_big_endian(value & 0x0FFFFFFF);
  this->write_register16(a_register, reinterpret_cast<uint8_t *>(&out), sizeof(out));
}

void ADE7880::write_s32_register16_(uint16_t a_register, int32_t value) {
  int32_t out = convert_big_endian(value);
  this->write_register16(a_register, reinterpret_cast<uint8_t *>(&out), sizeof(out));
}

void ADE7880::write_u32_register16_(uint16_t a_register, uint32_t value) {
  uint32_t out = convert_big_endian(value);
  this->write_register16(a_register, reinterpret_cast<uint8_t *>(&out), sizeof(out));
}

}  // namespace esphome::ade7880
