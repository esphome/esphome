#include "odtest.h"

#include <algorithm>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome::odtest {

static const char *const TAG = "odt";
static constexpr uint32_t LOCAL_CHECKS_ID = 0;
using canopen::OD_READ;
using canopen::OD_READ_WRITE;
using canopen::OD_WRITE;

static uint32_t sum_bytes(const uint8_t *p, size_t n) {
  uint32_t s = 0;
  for (size_t i = 0; i < n; i++)
    s = s * 31 + p[i];
  return s;
}

OdResult LogObj::od_read(OdStream s, void *buf, size_t count, size_t *done) {
  this->reads++;
  size_t off = s.offset();
  OdResult r = s.read_original(buf, count, done);
  ESP_LOGI(TAG, "H %s R idx=0x%04x sub=%u off=%u size=%u count=%u done=%u ret=%d", this->name, s.index(), s.sub(),
           (unsigned) off, (unsigned) s.size(), (unsigned) count, (unsigned) *done, (int) r);
  return r;
}
OdResult LogObj::od_write(OdStream s, const void *buf, size_t count, size_t *done) {
  this->writes++;
  size_t off = s.offset();
  OdResult r = s.write_original(buf, count, done);
  ESP_LOGI(TAG, "H %s W idx=0x%04x sub=%u off=%u size=%u count=%u done=%u ret=%d", this->name, s.index(), s.sub(),
           (unsigned) off, (unsigned) s.size(), (unsigned) count, (unsigned) *done, (int) r);
  return r;
}

OdResult ErrObj::od_read(OdStream s, void *buf, size_t count, size_t *done) {
  this->reads++;
  OdResult r;
  if (this->next_read != OdResult::OD_RESULT_OK) {
    r = this->next_read;
    this->next_read = OdResult::OD_RESULT_OK;
    *done = 0;
  } else {
    r = s.read_original(buf, count, done);
  }
  ESP_LOGI(TAG, "H err R idx=0x%04x count=%u ret=%d", s.index(), (unsigned) count, (int) r);
  return r;
}
OdResult ErrObj::od_write(OdStream s, const void *buf, size_t count, size_t *done) {
  this->writes++;
  uint32_t v = 0;
  std::memcpy(&v, buf, std::min<size_t>(count, 4));
  OdResult r;
  *done = 0;
  if (v >= 2000) {
    r = OdResult::OD_RESULT_VALUE_HIGH;
  } else if (v == 13) {
    r = OdResult::OD_RESULT_HARDWARE;
  } else if (v == 14) {
    r = OdResult::OD_RESULT_INVALID_VALUE;
  } else {
    if (v == 21)
      this->next_read = OdResult::OD_RESULT_HARDWARE;
    if (v == 22)
      this->next_read = OdResult::OD_RESULT_DATA_TRANSFER;
    r = s.write_original(buf, count, done);
  }
  ESP_LOGI(TAG, "H err W idx=0x%04x value=%u count=%u ret=%d", s.index(), (unsigned) v, (unsigned) count, (int) r);
  return r;
}

OdResult DomObj::od_read(OdStream s, void *buf, size_t count, size_t *done) {
  this->reads++;
  size_t off = s.offset();
  if (off == 0)
    s.set_size(this->read_size);
  size_t n = std::min(count, this->read_size - off);
  auto *out = static_cast<uint8_t *>(buf);
  for (size_t i = 0; i < n; i++)
    out[i] = static_cast<uint8_t>((off + i) * 7 + 3);
  *done = n;
  OdResult r;
  if (off + n < this->read_size) {
    s.set_offset(off + n);
    r = OdResult::OD_RESULT_PARTIAL;
  } else {
    s.set_offset(0);
    r = OdResult::OD_RESULT_OK;
  }
  ESP_LOGI(TAG, "H dom R off=%u size=%u count=%u done=%u ret=%d", (unsigned) off, (unsigned) s.size(), (unsigned) count,
           (unsigned) n, (int) r);
  return r;
}
OdResult DomObj::od_write(OdStream s, const void *buf, size_t count, size_t *done) {
  this->writes++;
  size_t off = s.offset();
  if (off == 0) {
    this->w_total = 0;
    this->w_sum = 0;
  }
  auto *in = static_cast<const uint8_t *>(buf);
  for (size_t i = 0; i < count; i++)
    this->w_sum = this->w_sum * 31 + in[i];
  this->w_total += count;
  *done = count;
  OdResult r;
  if (s.size() != 0 && off + count >= s.size()) {
    this->w_last_size = s.size();
    s.set_offset(0);
    r = OdResult::OD_RESULT_OK;
  } else {
    s.set_offset(off + count);
    r = OdResult::OD_RESULT_PARTIAL;
  }
  ESP_LOGI(TAG, "H dom W off=%u size=%u count=%u ret=%d total=%u sum=%08x", (unsigned) off, (unsigned) s.size(),
           (unsigned) count, (int) r, (unsigned) this->w_total, (unsigned) this->w_sum);
  return r;
}

void OdTest::check_(const char *name, bool ok, int got, int exp) {
  if (ok) {
    this->pass_++;
  } else {
    this->fail_++;
  }
  ESP_LOGI(TAG, "CHK %s %s got=%d exp=%d", name, ok ? LOG_STR_LITERAL("PASS") : LOG_STR_LITERAL("FAIL"), got, exp);
}

void OdTest::setup() {
  auto &od = this->hub_->get_od();
  od.add_var(0x2100, OD_READ_WRITE, &this->v2100_, 4);
  od.set_object(0x2100, &this->h2100_);
  if (this->full_) {
    for (size_t i = 0; i < sizeof(this->b2101_); i++)
      this->b2101_[i] = static_cast<uint8_t>(i);
    od.add_var(0x2101, OD_READ_WRITE, this->b2101_, sizeof(this->b2101_));
    od.set_object(0x2101, &this->h2101_);
    od.add_var(0x2102, OD_READ_WRITE, &this->v2102_, 4);
    od.set_object(0x2102, &this->h2102_);
    od.add_var(0x2103, OD_READ, &this->v2103_, 4);
    od.set_object(0x2103, &this->h2103_);
    od.add_var(0x2104, OD_READ_WRITE, &this->v2104_, 4);
    od.set_object(0x2104, &this->h2104_);
    od.add_var(0x2105, OD_READ_WRITE, nullptr, 0);
    od.set_object(0x2105, &this->h2105_);
    od.add_var(0x2106, OD_WRITE, &this->v2106_, 4);
    od.set_object(0x2106, &this->h2106_);
    od.add_record(0x2107, {{0, OD_READ, &this->rec_highest_, 1},
                           {1, OD_READ_WRITE, &this->rec1_, 2},
                           {2, OD_READ_WRITE, &this->rec2_, 2}});
    od.set_object(0x2107, &this->h2107_);
    od.add_var(0x2108, OD_READ_WRITE, this->b2108_, sizeof(this->b2108_));
    od.set_object(0x2108, &this->h2108_);
    // handler before its entry: attached in finalize()
    od.set_object(0x2109, &this->h2109_);
    od.add_var(0x2109, OD_READ_WRITE, &this->v2109_, 4);
    if (this->bad_ >= 16) {
      static uint32_t extra[8] = {0};
      for (int i = 0; i < this->bad_ / 16; i++)
        od.add_var(0x2F01 + i, OD_READ, &extra[i], 4);  // past the request_od() count (and any spare room)
    }
    if ((this->bad_ & 15) == 1)
      od.set_object(0x2F00, &this->h_late_);  // no such entry: the hub's setup fails
    if ((this->bad_ & 15) == 2)
      od.set_object(0x2100, &this->h_late_);  // second handler: the hub's setup fails
    ESP_LOGI(TAG, "BAD mode %d", this->bad_);
    this->hub_->add_frame_listener(this->fl_);
  }
  // before the hub's setup(): no OD yet
  uint32_t v = 5;
  size_t len = 99;
  auto rw = this->hub_->write_od(0x2100, 0, &v, 4);
  auto rr = this->hub_->read_od(0x2100, 0, &v, 4, &len);
  ESP_LOGI(TAG, "PRE write_od=%d read_od=%d len=%u value_size=%u t=%u", (int) rw, (int) rr, (unsigned) len,
           (unsigned) od.value_size(0x2100, 0), (unsigned) millis());
  this->check_("pre-write", rw == OdResult::OD_RESULT_DEVICE_STATE, (int) rw, (int) OdResult::OD_RESULT_DEVICE_STATE);
  this->check_("pre-read", rr == OdResult::OD_RESULT_DEVICE_STATE && len == 0, (int) rr,
               (int) OdResult::OD_RESULT_DEVICE_STATE);
  this->check_("pre-handler-untouched", this->h2100_.reads == 0 && this->h2100_.writes == 0,
               this->h2100_.reads + this->h2100_.writes, 0);
  if (this->full_)
    this->set_timeout(LOCAL_CHECKS_ID, 1000, [this]() { this->local_checks_(); });
}

void OdTest::local_checks_() {
  using R = OdResult;
  ESP_LOGI(TAG, "PHASE local t=%u", (unsigned) millis());
  size_t len = 0;
  uint32_t v = 0x11223344, out = 0;
  uint32_t w0 = this->h2100_.writes, r0 = this->h2100_.reads;
  auto r = this->hub_->write_od(0x2100, 0, &v, 4);
  this->check_("w2100", r == R::OD_RESULT_OK && this->v2100_ == v && this->h2100_.writes == w0 + 1, (int) r, 0);
  r = this->hub_->read_od(0x2100, 0, &out, 4, &len);
  this->check_("r2100", r == R::OD_RESULT_OK && out == v && len == 4 && this->h2100_.reads == r0 + 1, (int) out,
               (int) v);
  r = this->hub_->read_od(0x2100, 0, &out, 2, &len);
  this->check_("r2100-max2-DATA_LONG", r == R::OD_RESULT_DATA_LONG && len == 2, (int) r, (int) R::OD_RESULT_DATA_LONG);
  uint16_t s16 = 1;
  uint64_t s64 = 1;
  r = this->hub_->write_od(0x2100, 0, &s16, 2);
  this->check_("w2100-short", r == R::OD_RESULT_DATA_SHORT, (int) r, (int) R::OD_RESULT_DATA_SHORT);
  r = this->hub_->write_od(0x2100, 0, &s64, 8);
  this->check_("w2100-long", r == R::OD_RESULT_DATA_LONG, (int) r, (int) R::OD_RESULT_DATA_LONG);
  this->check_("w2100-size-errors-skip-handler", this->h2100_.writes == w0 + 1, this->h2100_.writes - w0, 1);

  uint8_t big[160];
  uint32_t hr = this->h2101_.reads;
  r = this->hub_->read_od(0x2101, 0, big, sizeof(big), &len);
  bool pat = len == 120;
  for (size_t i = 0; pat && i < 120; i++)
    pat = big[i] == static_cast<uint8_t>(i);
  this->check_("r2101-120", r == R::OD_RESULT_OK && pat, (int) len, 120);
  ESP_LOGI(TAG, "r2101 handler calls %u", (unsigned) (this->h2101_.reads - hr));
  r = this->hub_->read_od(0x2101, 0, big, 50, &len);
  this->check_("r2101-max50-DATA_LONG", r == R::OD_RESULT_DATA_LONG && len == 50, (int) len, 50);
  for (size_t i = 0; i < 120; i++)
    big[i] = static_cast<uint8_t>(200 - i);
  r = this->hub_->write_od(0x2101, 0, big, 120);
  this->check_("w2101-120", r == R::OD_RESULT_OK && this->b2101_[0] == 200 && this->b2101_[119] == 81, (int) r, 0);

  uint32_t hw = this->h2103_.writes;
  v = 1;
  r = this->hub_->write_od(0x2103, 0, &v, 4);
  this->check_("w2103-READ_ONLY",
               r == R::OD_RESULT_READ_ONLY && this->h2103_.writes == hw && this->v2103_ == 0x5A5A0003, (int) r,
               (int) R::OD_RESULT_READ_ONLY);
  uint32_t hr6 = this->h2106_.reads;
  r = this->hub_->read_od(0x2106, 0, &out, 4, &len);
  this->check_("r2106-WRITE_ONLY", r == R::OD_RESULT_WRITE_ONLY && this->h2106_.reads == hr6 && len == 0, (int) r,
               (int) R::OD_RESULT_WRITE_ONLY);
  r = this->hub_->read_od(0x2199, 0, &out, 4, &len);
  this->check_("r2199-NOT_EXIST", r == R::OD_RESULT_NOT_EXIST, (int) r, (int) R::OD_RESULT_NOT_EXIST);
  r = this->hub_->read_od(0x2100, 5, &out, 4, &len);
  this->check_("r2100s5-SUB_NOT_EXIST", r == R::OD_RESULT_SUB_NOT_EXIST, (int) r, (int) R::OD_RESULT_SUB_NOT_EXIST);

  v = 2000;
  r = this->hub_->write_od(0x2102, 0, &v, 4);
  this->check_("w2102-2000-VALUE_HIGH", r == R::OD_RESULT_VALUE_HIGH && this->v2102_ == 0, (int) r,
               (int) R::OD_RESULT_VALUE_HIGH);
  v = 21;
  r = this->hub_->write_od(0x2102, 0, &v, 4);
  this->check_("w2102-21", r == R::OD_RESULT_OK, (int) r, 0);
  r = this->hub_->read_od(0x2102, 0, &out, 4, &len);
  this->check_("r2102-HARDWARE", r == R::OD_RESULT_HARDWARE, (int) r, (int) R::OD_RESULT_HARDWARE);
  r = this->hub_->read_od(0x2102, 0, &out, 4, &len);
  this->check_("r2102-21", r == R::OD_RESULT_OK && out == 21, (int) out, 21);
  v = 0;
  this->hub_->write_od(0x2102, 0, &v, 4);

  uint16_t rv = 0x5151;
  uint32_t hw7 = this->h2107_.writes;
  r = this->hub_->write_od(0x2107, 2, &rv, 2);
  uint16_t ro = 0;
  auto r2 = this->hub_->read_od(0x2107, 2, &ro, 2, &len);
  this->check_("rec2107s2",
               r == R::OD_RESULT_OK && r2 == R::OD_RESULT_OK && ro == 0x5151 && this->rec2_ == 0x5151 &&
                   this->h2107_.writes == hw7 + 1,
               ro, 0x5151);

  uint8_t dom[512];
  r = this->hub_->read_od(0x2105, 0, dom, sizeof(dom), &len);
  bool dpat = len == 300;
  for (size_t i = 0; dpat && i < 300; i++)
    dpat = dom[i] == static_cast<uint8_t>(i * 7 + 3);
  this->check_("r2105-domain-300", r == R::OD_RESULT_OK && dpat, (int) len, 300);
  r = this->hub_->read_od(0x2105, 0, dom, 100, &len);
  this->check_("r2105-max100-DATA_LONG", r == R::OD_RESULT_DATA_LONG && len == 100, (int) r,
               (int) R::OD_RESULT_DATA_LONG);
  for (size_t i = 0; i < 200; i++)
    dom[i] = static_cast<uint8_t>(i ^ 0x5A);
  r = this->hub_->write_od(0x2105, 0, dom, 200);
  this->check_("w2105-domain-200",
               r == R::OD_RESULT_OK && this->h2105_.w_total == 200 && this->h2105_.w_last_size == 200 &&
                   this->h2105_.w_sum == sum_bytes(dom, 200),
               (int) this->h2105_.w_total, 200);
  this->check_("value_size",
               this->hub_->get_od().value_size(0x2101, 0) == 120 && this->hub_->get_od().value_size(0x2105, 0) == 0,
               (int) this->hub_->get_od().value_size(0x2101, 0), 120);

  // plain OdObject (no overrides): storage
  v = 0x12344321;
  r = this->hub_->write_od(0x2104, 0, &v, 4);
  r2 = this->hub_->read_od(0x2104, 0, &out, 4, &len);
  this->check_("plain2104", r == R::OD_RESULT_OK && r2 == R::OD_RESULT_OK && this->v2104_ == v && out == v, (int) r, 0);
  v = 0x44440000;
  this->hub_->write_od(0x2104, 0, &v, 4);

  // after setup: logged, ignored
  this->hub_->get_od().set_object(0x2100, &this->h_late_);
  w0 = this->h2100_.writes;
  v = 0x20202000;
  this->hub_->write_od(0x2100, 0, &v, 4);
  this->check_("late-set_object-ignored", this->h2100_.writes == w0 + 1 && this->h_late_.writes == 0,
               this->h_late_.writes, 0);
  // set_object() before add_var()
  uint32_t w9 = this->h2109_.writes, r9 = this->h2109_.reads;
  v = 0x99887766;
  r = this->hub_->write_od(0x2109, 0, &v, 4);
  r2 = this->hub_->read_od(0x2109, 0, &out, 4, &len);
  this->check_("set-before-add-2109",
               r == R::OD_RESULT_OK && r2 == R::OD_RESULT_OK && out == v && this->h2109_.writes == w9 + 1 &&
                   this->h2109_.reads == r9 + 1,
               (int) (this->h2109_.writes - w9), 1);
  v = 0x09090909;
  this->hub_->write_od(0x2109, 0, &v, 4);
  ESP_LOGI(TAG, "LOCAL DONE pass=%u fail=%u t=%u", (unsigned) this->pass_, (unsigned) this->fail_, (unsigned) millis());
}

void OdTest::on_trigger_(void *ctx, uint32_t can_id, const uint8_t *data, uint8_t len) {
  auto *self = static_cast<OdTest *>(ctx);
  if (len < 1)
    return;
  auto *hub = self->hub_;
  ESP_LOGI(TAG, "TRIGGER %u t=%u", data[0], (unsigned) millis());
  switch (data[0]) {
    case 1: {
      const uint8_t e20[8] = {0x34, 0x12, 0x01, 1, 2, 3, 4, 5};
      const uint8_t e21[8] = {0x21, 0x21, 0x02, 6, 7, 8, 9, 10};
      const uint8_t e30[8] = {0x30, 0x30, 0x04, 0, 0, 0, 0, 0};
      bool a = hub->send_frame(0xA0, e20, 8);
      bool b = hub->send_frame(0xA1, e21, 8);
      bool c = hub->send_frame(0xB0, e30, 8);
      ESP_LOGI(TAG, "EMCY sent %d %d %d", a, b, c);
      break;
    }
    case 2:
    case 3: {
      const uint8_t z[1] = {0};
      bool a = hub->send_frame(data[0] == 2 ? 0x720 : 0x721, z, 1);
      ESP_LOGI(TAG, "BOOTUP 0x%03x sent %d", data[0] == 2 ? 0x720 : 0x721, a);
      break;
    }
    case 9:
      ESP_LOGI(TAG,
               "SUMMARY h2100 r%u w%u | h2101 r%u w%u | err r%u w%u | h2103 r%u w%u | h2106 r%u w%u | h2107 r%u w%u | "
               "dom r%u w%u total %u sum %08x | late r%u w%u | h2109 r%u w%u",
               (unsigned) self->h2100_.reads, (unsigned) self->h2100_.writes, (unsigned) self->h2101_.reads,
               (unsigned) self->h2101_.writes, (unsigned) self->h2102_.reads, (unsigned) self->h2102_.writes,
               (unsigned) self->h2103_.reads, (unsigned) self->h2103_.writes, (unsigned) self->h2106_.reads,
               (unsigned) self->h2106_.writes, (unsigned) self->h2107_.reads, (unsigned) self->h2107_.writes,
               (unsigned) self->h2105_.reads, (unsigned) self->h2105_.writes, (unsigned) self->h2105_.w_total,
               (unsigned) self->h2105_.w_sum, (unsigned) self->h_late_.reads, (unsigned) self->h_late_.writes,
               (unsigned) self->h2109_.reads, (unsigned) self->h2109_.writes);
      ESP_LOGI(TAG, "STORE 2100=%08x 2102=%u 2103=%08x 2104=%08x 2106=%u rec=%04x/%04x b2101 sum %08x b2108 sum %08x",
               (unsigned) self->v2100_, (unsigned) self->v2102_, (unsigned) self->v2103_, (unsigned) self->v2104_,
               (unsigned) self->v2106_, self->rec1_, self->rec2_, (unsigned) sum_bytes(self->b2101_, 120),
               (unsigned) sum_bytes(self->b2108_, 120));
      break;
  }
}

}  // namespace esphome::odtest
