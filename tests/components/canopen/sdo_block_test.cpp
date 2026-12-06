#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <numeric>
#include <set>
#include <thread>
#include <utility>
#include <vector>

// canopen.h first: it reads defines.h (the CO_CONFIG_* values) before any CANopenNode header
#include "esphome/components/canopen/canopen.h"

#include "301/crc16-ccitt.h"
#include "fake_canbus.h"

namespace esphome::canopen::testing {

// SDO block download (CiA 301) to the hub's server, played by hand as a client on the fake bus. The unit test
// build enables block transfer with a download block size of 16 (tests/components/canopen/__init__.py).
static constexpr uint32_t SDO_RX = 0x610;  // client -> server (0x600 + node 0x10)
static constexpr uint32_t SDO_TX = 0x590;  // server -> client

// 1..n
static std::vector<uint8_t> seqnos(uint8_t n) {
  std::vector<uint8_t> out(n);
  std::iota(out.begin(), out.end(), 1);
  return out;
}

// test data that is not the same byte everywhere
static std::vector<uint8_t> pattern(size_t n) {
  std::vector<uint8_t> out(n);
  for (size_t i = 0; i < n; i++)
    out[i] = i * 7 + 3;
  return out;
}

// the abort code of an abort frame
static uint32_t abort_code(const std::vector<uint8_t> &r) { return encode_uint32(r[7], r[6], r[5], r[4]); }

// a domain without storage, collected in chunks by its handler (like a firmware image)
struct Domain : OdObject {
  std::vector<uint8_t> data;
  std::vector<size_t> sizes;  // stream.size() at each call
  OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
    this->sizes.push_back(stream.size());
    const auto *bytes = static_cast<const uint8_t *>(buf);
    this->data.insert(this->data.end(), bytes, bytes + count);
    stream.set_offset(stream.offset() + count);
    *done = count;
    // the size is 0 until the last chunk (end of transfer), then the total
    return stream.size() == 0 ? OdResult::OD_RESULT_PARTIAL : OdResult::OD_RESULT_OK;
  }
};

// the hub with `obj` at `index`, set up and past its first loop()
template<typename T> static void setup_hub(TestHub &hub, uint16_t index, T *obj, OD_attr_t access) {
  hub.get_od().add_var(index, access, nullptr, 0);
  hub.get_od().set_object(index, obj);
  hub.setup();
  ASSERT_FALSE(hub.is_failed());
  hub.loop();
}

class BlockClient {
 public:
  BlockClient(TestHub &hub, FakeCanbus &bus) : hub_(hub), bus_(bus) {}

  // the last frame the server sent
  std::vector<uint8_t> reply() {
    this->hub_.loop();
    const FakeCanbus::Frame *last = nullptr;
    for (const auto &f : this->bus_.sent) {
      if (f.can_id == SDO_TX)
        last = &f;
    }
    return last != nullptr ? last->data : std::vector<uint8_t>{};
  }
  void send(const std::vector<uint8_t> &data) {
    this->bus_.sent.clear();
    this->hub_.frame(SDO_RX, data);
  }

  // whole download; returns the block sizes the server announced (initiate, then each block ack). `lost` drops
  // segments as a bus would ({block, seqno}, blocks counted from 0 as sent); the client resends what follows the
  // last segment the server acknowledged. `acks` gets the acknowledged seqno of each block.
  std::vector<uint8_t> download(uint16_t index, uint8_t sub, const std::vector<uint8_t> &data,
                                const std::set<std::pair<int, uint8_t>> &lost = {},
                                std::vector<uint8_t> *acks = nullptr) {
    std::vector<uint8_t> blksizes;
    uint32_t size = data.size();
    // initiate: ccs 6, client CRC, size indicated
    this->send({0xC6, uint8_t(index), uint8_t(index >> 8), sub, uint8_t(size), uint8_t(size >> 8), uint8_t(size >> 16),
                uint8_t(size >> 24)});
    auto r = this->reply();
    EXPECT_EQ(r.size(), 8u);
    if (r.size() != 8 || r[0] != 0xA4)  // scs 5, server CRC
      return blksizes;
    uint8_t blksize = r[4];
    blksizes.push_back(blksize);
    size_t pos = 0;
    uint8_t last_len = 0;
    for (int block = 0; pos < data.size(); block++) {
      size_t block_start = pos;
      uint8_t seq = 0;
      while (seq < blksize && pos < data.size()) {
        seq++;
        size_t n = std::min<size_t>(7, data.size() - pos);
        bool last = pos + n == data.size();
        std::vector<uint8_t> frame(8, 0);
        frame[0] = (last ? 0x80 : 0) | seq;
        std::copy(data.begin() + pos, data.begin() + pos + n, frame.begin() + 1);
        pos += n;
        last_len = n;
        if (!lost.contains({block, seq})) {
          this->send(frame);
          if (this->server_replied_())
            break;  // the server ended the block early (a segment out of sequence): stop and read its ack
        }
      }
      r = this->reply();
      if (r.empty()) {
        // the block's last segment was lost: nothing tells the server the block ended but its block timeout
        // (CANopenNode: 70% of the SDO server timeout, 1 s), measured with micros()
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        r = this->reply();
      }
      EXPECT_EQ(r.size(), 8u);
      if (r.size() != 8 || r[0] != 0xA2 || r[1] > seq)  // block ack
        return blksizes;
      if (acks != nullptr)
        acks->push_back(r[1]);
      // resend from the first segment the server didn't acknowledge
      pos = std::min(block_start + r[1] * 7, data.size());
      blksize = r[2];
      blksizes.push_back(blksize);
    }
    // end: bytes of the last segment without data, CRC
    uint16_t crc = crc16_ccitt(data.data(), data.size(), 0);
    this->send({uint8_t(0xC1 | ((7 - last_len) << 2)), uint8_t(crc), uint8_t(crc >> 8), 0, 0, 0, 0, 0});
    r = this->reply();
    EXPECT_EQ(r.size(), 8u);
    if (r.size() == 8)
      EXPECT_EQ(r[0], 0xA1);  // end response
    return blksizes;
  }

  TestHub &hub() { return this->hub_; }
  FakeCanbus &bus() { return this->bus_; }

 protected:
  bool server_replied_() const {
    return std::any_of(this->bus_.sent.begin(), this->bus_.sent.end(),
                       [](const FakeCanbus::Frame &f) { return f.can_id == SDO_TX; });
  }

  TestHub &hub_;
  FakeCanbus &bus_;
};

// 2000 bytes: 286 segments, in blocks of the announced size (CANOPEN_SDO_BLOCK_SIZE, 16); more than the server buffer
// (16 * 7 + 2 bytes), so the handler gets it in several chunks. A lost segment: the server takes the next one as out of
// sequence, ends the block there and acknowledges the last good segment (the block's last segment: after its block
// timeout); the client resends from the lost one, and the handler gets every byte once.
TEST(CanopenSdoBlock, Download) {
  const auto data = pattern(2000);
  struct Case {
    std::set<std::pair<int, uint8_t>> lost;  // {block, seqno}
    uint8_t ack;                             // the server's ack of the block with the loss
  };
  // no loss; block 1 seqno 6 (in the middle); block 17 seqno 14 (the last segment)
  for (const Case &c : {Case{{}, 0}, Case{{{1, 6}}, 5}, Case{{{17, 14}}, 13}}) {
    FakeCanbus bus;
    TestHub hub(&bus);
    Domain image;
    setup_hub(hub, 0x3000, &image, OD_WRITE);
    BlockClient client(hub, bus);
    std::vector<uint8_t> acks;
    auto blksizes = client.download(0x3000, 0, data, c.lost, &acks);
    EXPECT_EQ(image.data, data);
    if (!c.lost.empty()) {
      const int block = c.lost.begin()->first;
      ASSERT_GT(acks.size(), size_t(block)) << "block " << block;
      EXPECT_EQ(acks[block], c.ack) << "block " << block;
      continue;
    }
    ASSERT_GE(blksizes.size(), 3u);
    for (uint8_t b : blksizes)
      EXPECT_EQ(b, CANOPEN_SDO_BLOCK_SIZE);
    // a domain's size isn't known before the last chunk, which has the total (the indicated size isn't passed)
    ASSERT_GE(image.sizes.size(), 3u);
    for (size_t i = 0; i + 1 < image.sizes.size(); i++)
      EXPECT_EQ(image.sizes[i], 0u);
    EXPECT_EQ(image.sizes.back(), data.size());
  }
}

// A slow OD write (a firmware image's flash erase) before a block acknowledgement isn't charged to the next sub-block:
// CANopenNode resets the sub-block timer (70% of the 1 s SDO server timeout) when it queues the acknowledgement, after
// the write. Charged to it, the first segment of the next block arrived after a timeout: the server ended that block
// after 1 segment, and a client reading its acknowledgements late (python-canopen) took that one for the next block's
// and resent a block the server then took twice.
TEST(CanopenSdoBlock, SlowWriteDoesNotEndTheNextBlock) {
  struct SlowDomain : Domain {
    int calls{0};
    OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
      if (++this->calls == 3)
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
      return Domain::od_write(stream, buf, count, done);
    }
  };
  const auto data = pattern(2000);
  FakeCanbus bus;
  TestHub hub(&bus);
  SlowDomain image;
  setup_hub(hub, 0x3000, &image, OD_WRITE);
  BlockClient client(hub, bus);
  std::vector<uint8_t> acks;
  client.download(0x3000, 0, data, {}, &acks);
  EXPECT_EQ(image.data, data);
  ASSERT_GE(image.calls, 3);
  // every block but the last (2000 bytes = 17 full blocks of 16 segments + 14 segments) acknowledged in full
  ASSERT_EQ(acks.size(), 18u);
  for (size_t i = 0; i + 1 < acks.size(); i++)
    EXPECT_EQ(acks[i], CANOPEN_SDO_BLOCK_SIZE) << "block " << i;
  EXPECT_EQ(acks.back(), 14);
}

// The longer sub-block timeout covers only the pass that charged the slow write: the block after it then runs on the
// normal timeout, so its lost last segment is acknowledged after 700 ms, before the SDO server's 1 s timeout. (With the
// longer timeout kept for the whole block, 400 ms + 700 ms, the server aborted the transfer at 1 s first.)
TEST(CanopenSdoBlock, SlowWriteThenLostBlockTail) {
  struct SlowDomain : Domain {
    int calls{0};
    OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
      if (++this->calls == 3)
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
      return Domain::od_write(stream, buf, count, done);
    }
  };
  const auto data = pattern(2000);
  FakeCanbus bus;
  TestHub hub(&bus);
  SlowDomain image;
  setup_hub(hub, 0x3000, &image, OD_WRITE);
  BlockClient client(hub, bus);
  std::vector<uint8_t> acks;
  // the third write is block 2's, before its acknowledgement: block 3 loses its last segment
  client.download(0x3000, 0, data, {{3, 16}}, &acks);
  EXPECT_EQ(image.data, data);
  ASSERT_GT(acks.size(), 3u);
  EXPECT_EQ(acks[2], CANOPEN_SDO_BLOCK_SIZE);
  EXPECT_EQ(acks[3], 15);
}

// Only the sub-block timer is compensated for slow writes: other timers keep the wall-clock time, so a download into a
// handler that's slow on every write doesn't hold back the heartbeat (a peer would take the node for offline).
TEST(CanopenSdoBlock, SlowWritesKeepTheHeartbeat) {
  struct SlowDomain : Domain {
    OdResult od_write(OdStream stream, const void *buf, size_t count, size_t *done) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      return Domain::od_write(stream, buf, count, done);
    }
  };
  const auto data = pattern(2000);  // 18 writes: ~900 ms in the handler, little time outside it
  FakeCanbus bus;
  TestHub hub(&bus);
  hub.set_heartbeat_interval(100);
  SlowDomain image;
  setup_hub(hub, 0x3000, &image, OD_WRITE);
  size_t heartbeats = 0;
  bus.on_send = [&heartbeats](uint32_t can_id) { heartbeats += can_id == 0x710; };
  BlockClient client(hub, bus);
  const auto start = std::chrono::steady_clock::now();
  client.download(0x3000, 0, data);
  const auto elapsed_ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
  EXPECT_EQ(image.data, data);
  // one heartbeat per 100 ms of wall-clock time, at most one per loop pass; give or take the pass a write lands in
  EXPECT_GE(heartbeats, size_t(elapsed_ms / 100 / 2)) << elapsed_ms << " ms";
}

TEST(CanopenSdoBlock, WrongCrcAborts) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Domain image;
  setup_hub(hub, 0x3000, &image, OD_WRITE);

  BlockClient client(hub, bus);
  // one segment of 5 bytes, then an end with a wrong CRC
  client.send({0xC6, 0x00, 0x30, 0, 5, 0, 0, 0});
  auto r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  ASSERT_EQ(r[0], 0xA4);
  client.send({0x81, 1, 2, 3, 4, 5, 0, 0});
  r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  ASSERT_EQ(r[0], 0xA2);
  client.send({0xC1 | (2 << 2), 0x12, 0x34, 0, 0, 0, 0, 0});
  r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  EXPECT_EQ(r[0], 0x80);                  // abort
  EXPECT_EQ(abort_code(r), 0x05040004u);  // CRC error
}

// a domain read in chunks with the size indicated at the first read, consumed as it's read (like remote logs)
struct Source : OdObject {
  std::vector<uint8_t> data;
  size_t remaining{0};
  size_t pos{0};
  OdResult od_read(OdStream stream, void *buf, size_t count, size_t *done) {
    if (stream.offset() == 0) {
      this->remaining = this->data.size() - this->pos;
      stream.set_size(this->remaining);
    }
    size_t n = std::min(count, this->remaining);
    std::copy(this->data.begin() + this->pos, this->data.begin() + this->pos + n, static_cast<uint8_t *>(buf));
    this->pos += n;
    this->remaining -= n;
    stream.set_offset(stream.offset() + n);
    *done = n;
    return this->remaining != 0 ? OdResult::OD_RESULT_PARTIAL : OdResult::OD_RESULT_OK;
  }
};

// block upload as python-canopen's BlockUploadStream does it (no CRC, pst 0), blksize 16; returns the data, or
// stops at the first unexpected frame (abort code in *abort)
static std::vector<uint8_t> block_upload(BlockClient &client, uint16_t index, uint8_t sub, uint32_t *abort) {
  std::vector<uint8_t> out;
  *abort = 0;
  auto check_abort = [&](const std::vector<uint8_t> &r) {
    if (r.size() == 8 && r[0] == 0x80) {
      *abort = abort_code(r);
      return true;
    }
    return false;
  };
  client.send({0xA0, uint8_t(index), uint8_t(index >> 8), sub, 16, 0, 0, 0});
  auto r = client.reply();
  if (r.size() != 8 || check_abort(r) || (r[0] & 0xF9) != 0xC0)
    return out;
  client.send({0xA3, 0, 0, 0, 0, 0, 0, 0});
  for (int blocks = 0; blocks < 100; blocks++) {
    // the server sends a block (all of it right away while the bus takes the frames, see UploadBlockInOnePass)
    uint8_t seq = 0;
    bool last = false;
    for (int i = 0; i < 200 && !last; i++) {
      client.hub().loop();
      for (const auto &f : client.bus().sent) {
        if (f.can_id != SDO_TX)
          continue;
        if (check_abort(f.data))
          return out;
        seq = f.data[0] & 0x7F;
        last = (f.data[0] & 0x80) != 0;
        out.insert(out.end(), f.data.begin() + 1, f.data.end());
      }
      client.bus().sent.clear();
      if (seq == 16)
        break;
    }
    if (last) {
      client.send({0xA2, seq, 16, 0, 0, 0, 0, 0});
      r = client.reply();
      if (r.size() != 8 || check_abort(r) || (r[0] & 0xE3) != 0xC1)
        return out;
      out.resize(out.size() - ((r[0] >> 2) & 7));  // bytes without data in the last segment
      client.send({0xA1, 0, 0, 0, 0, 0, 0, 0});
      return out;
    }
    client.send({0xA2, seq, 16, 0, 0, 0, 0, 0});
  }
  return out;
}

TEST(CanopenSdoBlock, UploadConsumedDomain) {
  for (size_t size : {100, 500, 1500, 2048}) {
    FakeCanbus bus;
    TestHub hub(&bus);
    Source src;
    src.data = pattern(size);
    setup_hub(hub, 0x3100, &src, OD_READ);
    BlockClient client(hub, bus);
    uint32_t abort = 0;
    auto out = block_upload(client, 0x3100, 0, &abort);
    EXPECT_EQ(abort, 0u) << "size " << size;
    EXPECT_EQ(out, src.data) << "size " << size;
  }
}

// the segments of the upload block the server sent since the last send(), in order
static std::vector<uint8_t> upload_seqnos(const FakeCanbus &bus) {
  std::vector<uint8_t> out;
  for (const auto &f : bus.sent) {
    if (f.can_id == SDO_TX)
      out.push_back(f.data[0] & 0x7F);
  }
  return out;
}

// starts a block upload of 0x3100: the frames after the start are in bus.sent
static void start_block_upload(BlockClient &client) {
  client.send({0xA0, 0x00, 0x31, 0, 16, 0, 0, 0});
  auto r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  ASSERT_EQ(r[0] & 0xF9, 0xC0);  // initiate response
  client.send({0xA3, 0, 0, 0, 0, 0, 0, 0});
}

// CANopenNode sends one upload segment per processing call; a block upload gets no frame until the block ends, so the
// hub's loop() sends the rest of the block in one pass, not one segment per pass. Handling a received frame sends only
// CANopenNode's one segment: one burst, and one time budget, per loop pass.
TEST(CanopenSdoBlock, UploadBlockInOnePass) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Source src;
  src.data.assign(500, 0x5A);
  setup_hub(hub, 0x3100, &src, OD_READ);
  BlockClient client(hub, bus);
  start_block_upload(client);
  EXPECT_EQ(upload_seqnos(bus), (std::vector<uint8_t>{1}));  // the start frame handled: no burst
  hub.loop();
  const auto expected = seqnos(16);
  EXPECT_EQ(upload_seqnos(bus), expected);
}

// The burst stops at a frame the bus refuses (as with full TX buffers): it stays queued, and once the bus takes frames
// again the flush in loop() sends it and the rest of the block follows, in order.
TEST(CanopenSdoBlock, UploadBlockWaitsForTheBus) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Source src;
  src.data.assign(500, 0x5A);
  setup_hub(hub, 0x3100, &src, OD_READ);
  BlockClient client(hub, bus);
  int taken = -1;  // the initiate response goes through the hook too
  bus.on_send = [&](uint32_t can_id) {
    if (can_id == SDO_TX && ++taken > 5)
      bus.busy = true;
  };
  start_block_upload(client);
  hub.loop();
  EXPECT_EQ(upload_seqnos(bus), (std::vector<uint8_t>{1, 2, 3, 4, 5}));
  hub.loop();  // still refused: nothing more
  EXPECT_EQ(upload_seqnos(bus).size(), 5u);
  bus.on_send = nullptr;
  bus.busy = false;
  hub.loop();
  const auto expected = seqnos(16);
  EXPECT_EQ(upload_seqnos(bus), expected);
}

// The block CRC is ours (CO_CONFIG_CRC16_EXTERNAL): CRC-16-CCITT as CANopenNode's table computes it (the XMODEM check
// value), also in pieces.
TEST(CanopenSdoBlock, Crc16Ccitt) {
  const uint8_t check[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(crc16_ccitt(check, sizeof(check), 0), 0x31C3);
  EXPECT_EQ(crc16_ccitt(check + 4, 5, crc16_ccitt(check, 4, 0)), 0x31C3);
}

// Another local node gets every segment in its 16-frame queue and can't drain it during the burst: the burst stops
// while that queue is half full (the other half for frames sent before the node drains it) and goes on once the node
// has handled its frames, so it loses none.
TEST(CanopenSdoBlock, UploadBlockWaitsForLocalNodes) {
  FakeCanbus bus;
  TestHub hub(&bus);
  TestHub other(&bus, 0x11);
  hub.set_next_local(&other);
  other.set_next_local(&hub);
  std::vector<uint8_t> seen;  // the segments the other node got
  struct Seen {
    std::vector<uint8_t> *seqnos;
    static void on_frame(void *context, uint32_t, const uint8_t *data, uint8_t) {
      static_cast<Seen *>(context)->seqnos->push_back(data[0] & 0x7F);
    }
  } seen_ctx{&seen};
  FrameListener listener{SDO_TX, 0x7FF, Seen::on_frame, &seen_ctx};
  other.add_frame_listener(listener);
  Source src;
  src.data.assign(500, 0x5A);
  other.setup();
  setup_hub(hub, 0x3100, &src, OD_READ);
  other.loop();
  BlockClient client(hub, bus);
  // blksize 16 (the most the buffer holds): more segments than half the other node's queue
  client.send({0xA0, 0x00, 0x31, 0, 16, 0, 0, 0});
  auto r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  ASSERT_EQ(r[0] & 0xF9, 0xC0);
  other.loop();  // the initiate response
  seen.clear();
  client.send({0xA3, 0, 0, 0, 0, 0, 0, 0});
  hub.loop();
  EXPECT_LE(upload_seqnos(bus).size(), 8u);  // stopped at half the other node's queue
  for (int i = 0; i < 10 && upload_seqnos(bus).size() < 16; i++) {
    other.loop();
    hub.loop();
  }
  other.loop();
  const auto expected = seqnos(16);
  EXPECT_EQ(upload_seqnos(bus), expected);
  EXPECT_EQ(seen, expected);  // none lost
}

// The buffer holds one block of the announced size (16 * 7 + 2 bytes) and a block upload keeps the client's whole
// block for retransmission: a client asking for more segments is refused at the start ("invalid block size").
TEST(CanopenSdoBlock, UploadBlockLargerThanTheBufferRefused) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Source src;
  src.data.assign(500, 0x5A);
  setup_hub(hub, 0x3100, &src, OD_READ);
  BlockClient client(hub, bus);
  client.send({0xA0, 0x00, 0x31, 0, 17, 0, 0, 0});
  auto r = client.reply();
  ASSERT_EQ(r.size(), 8u);
  EXPECT_EQ(r[0], 0x80);  // abort
  EXPECT_EQ(abort_code(r), 0x05040002u);
}

// A callback inside a send (logger.on_message) that sets the NMT state doesn't process the node in the middle of the
// burst, which would send the next segment before the current one: the command waits for the next processing.
TEST(CanopenSdoBlock, NmtCommandDuringTheBurstWaits) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Source src;
  src.data.assign(500, 0x5A);
  setup_hub(hub, 0x3100, &src, OD_READ);
  BlockClient client(hub, bus);
  start_block_upload(client);  // segment 1
  int segments = 1;
  bus.on_send = [&](uint32_t can_id) {
    if (can_id == SDO_TX && ++segments == 4)
      hub.set_nmt_state(NMTState::NMT_STATE_PRE_OPERATIONAL);  // SDO goes on in PRE_OPERATIONAL
  };
  hub.loop();
  bus.on_send = nullptr;
  const auto expected = seqnos(16);
  EXPECT_EQ(upload_seqnos(bus), expected);
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_OPERATIONAL);  // not applied during the burst
  hub.loop();
  EXPECT_EQ(hub.get_nmt_state(), NMTState::NMT_STATE_PRE_OPERATIONAL);
}

// A send that waits for room in the controller (esp32_can's tx_enqueue_timeout) doesn't hold the loop for a whole
// block: the burst ends after UPLOAD_BURST_US, the next passes send the rest, in order.
TEST(CanopenSdoBlock, UploadBurstIsTimeBounded) {
  FakeCanbus bus;
  TestHub hub(&bus);
  Source src;
  src.data.assign(500, 0x5A);
  setup_hub(hub, 0x3100, &src, OD_READ);
  BlockClient client(hub, bus);
  bus.on_send = [](uint32_t) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); };
  start_block_upload(client);
  hub.loop();
  EXPECT_LT(upload_seqnos(bus).size(), 16u);  // the burst ended after UPLOAD_BURST_US
  for (int i = 0; i < 20 && upload_seqnos(bus).size() < 16; i++)
    hub.loop();
  bus.on_send = nullptr;
  const auto expected = seqnos(16);
  EXPECT_EQ(upload_seqnos(bus), expected);
}

}  // namespace esphome::canopen::testing
