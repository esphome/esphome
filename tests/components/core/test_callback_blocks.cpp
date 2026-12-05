#include <gtest/gtest.h>

#include <vector>

#include "esphome/core/helpers.h"

namespace esphome::core::testing {

static std::vector<int> calls;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

static void flash_first(const int &x) { calls.push_back(100 + x); }
static void flash_second(const int &x) { calls.push_back(200 + x); }

class TestManager : public LazyCallbackManager<void(int)> {
 public:
  const CallbackBlockHeader *block() const { return this->block_; }
};

using Block = ConstantCallbackBlock<void(int), 2>;

// As generated setup() lays out a block; const in flash on a device, writable here only for the manager
static Block make_block(TestManager *manager) {
  return {manager,
          {CallbackBlockHeader::FLASH | 2u},
          {{&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_first)},
           {&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_second)}}};
}

class CallbackBlocksTest : public ::testing::Test {
 protected:
  void SetUp() override { calls.clear(); }
};

TEST_F(CallbackBlocksTest, FlashThenRuntimeAddsCopyOnce) {
  Block block = make_block(nullptr);
  TestManager manager;
  block.manager = &manager;
  callback_blocks_install(&block, 1);
  EXPECT_EQ(manager.block(), &block.header);
  EXPECT_EQ(manager.size(), 2u);
  for (int i = 1; i <= 3; i++)
    manager.add([i](int x) { calls.push_back(i * 1000 + x); });
  EXPECT_NE(manager.block(), &block.header);
  EXPECT_FALSE(manager.block()->is_flash());
  EXPECT_EQ(manager.size(), 5u);
  manager.call(2);
  EXPECT_EQ(calls, (std::vector<int>{102, 202, 1002, 2002, 3002}));
  // The flash block is untouched
  EXPECT_EQ(block.header.word, CallbackBlockHeader::FLASH | 2u);
}

// An external component's generated code can add before install; both keep running, the flash entries first
TEST_F(CallbackBlocksTest, InstallKeepsCallbacksAddedBefore) {
  Block block = make_block(nullptr);
  TestManager manager;
  block.manager = &manager;
  manager.add([](int x) { calls.push_back(1000 + x); });
  callback_blocks_install(&block, 1);
  EXPECT_FALSE(manager.block()->is_flash());
  EXPECT_EQ(manager.size(), 3u);
  manager.call(4);
  EXPECT_EQ(calls, (std::vector<int>{104, 204, 1004}));
  EXPECT_EQ(block.header.word, CallbackBlockHeader::FLASH | 2u);
}

TEST_F(CallbackBlocksTest, InstallsConsecutiveRecords) {
  // Records outlive the managers that point at them, as in flash
  struct {
    Block a;
    ConstantCallbackBlock<void(int), 1> b;
  } records{make_block(nullptr),
            {nullptr,
             {CallbackBlockHeader::FLASH | 1u},
             {{&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_second)}}}};
  TestManager first, second;
  records.a.manager = &first;
  records.b.manager = &second;
  callback_blocks_install(&records, 2);
  first.call(5);
  second.call(6);
  EXPECT_EQ(calls, (std::vector<int>{105, 205, 206}));
}

// Entities without a constant address keep a null manager in flash and get theirs from the array, in order
TEST_F(CallbackBlocksTest, NullManagersComeFromTheArray) {
  struct {
    ConstantCallbackBlock<void(int), 1> a;
    Block b;
    ConstantCallbackBlock<void(int), 1> c;
  } records{{nullptr,
             {CallbackBlockHeader::FLASH | 1u},
             {{&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_first)}}},
            make_block(nullptr),
            {nullptr,
             {CallbackBlockHeader::FLASH | 1u},
             {{&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_second)}}}};
  TestManager first, second, third;
  records.b.manager = &second;
  void *const managers[] = {&first, &third};
  callback_blocks_install(&records, 3, managers);
  first.call(1);
  second.call(2);
  third.call(3);
  EXPECT_EQ(calls, (std::vector<int>{101, 102, 202, 203}));
  EXPECT_EQ(records.a.manager, nullptr);
}

TEST_F(CallbackBlocksTest, DestructorLeavesTheFlashBlockAlone) {
  Block block = make_block(nullptr);
  {
    TestManager manager;
    block.manager = &manager;
    callback_blocks_install(&block, 1);
  }
  EXPECT_EQ(block.header.word, CallbackBlockHeader::FLASH | 2u);
}

struct Listener {
  int offset;
  void on_value(int x) { calls.push_back(this->offset + x); }
};

struct Padding {
  int unused[3];
};
struct Derived : Padding, Listener {
  explicit Derived(int offset) : Listener{offset} {}
};

struct ConstListener {
  int offset;
  void on_value(int x) const noexcept { calls.push_back(this->offset + x); }
};

// A method of a base that is not the first one is called on that base's subobject; const noexcept methods work too
TEST_F(CallbackBlocksTest, MethodThunks) {
  Listener listener{300};
  Derived derived{401};
  ConstListener const_listener{502};
  ConstantCallbackBlock<void(int), 3> block{
      nullptr,
      {CallbackBlockHeader::FLASH | 3u},
      {{&callback_method_thunk<Listener, &Listener::on_value, int>, &listener},
       {&callback_method_thunk<Derived, &Derived::on_value, int>, &derived},
       {&callback_method_thunk<ConstListener, &ConstListener::on_value, int>, &const_listener}}};
  TestManager manager;
  block.manager = &manager;
  callback_blocks_install(&block, 1);
  manager.call(7);
  EXPECT_EQ(calls, (std::vector<int>{307, 408, 509}));
}

static void on_ref(int &x) { x += 10; }

// A reference parameter keeps its type in the generated function, a value is taken by const reference
TEST_F(CallbackBlocksTest, FunctionThunkKeepsReferenceParameters) {
  ConstantCallbackBlock<void(int &), 1> block{nullptr,
                                              {CallbackBlockHeader::FLASH | 1u},
                                              {{&callback_function_thunk<int &>, reinterpret_cast<void *>(&on_ref)}}};
  LazyCallbackManager<void(int &)> manager;
  block.manager = &manager;
  callback_blocks_install(&block, 1);
  int value = 1;
  manager.call(value);
  EXPECT_EQ(value, 11);
}

}  // namespace esphome::core::testing
