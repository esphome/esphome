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

TEST_F(CallbackBlocksTest, FlashOnly) {
  TestManager manager;
  Block block = make_block(&manager);
  callback_blocks_install(&block, 1);
  EXPECT_EQ(manager.block(), &block.header);
  EXPECT_EQ(manager.size(), 2u);
  manager.call(1);
  EXPECT_EQ(calls, (std::vector<int>{101, 201}));
}

TEST_F(CallbackBlocksTest, FlashThenRuntimeAddsCopyOnce) {
  TestManager manager;
  Block block = make_block(&manager);
  callback_blocks_install(&block, 1);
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

TEST_F(CallbackBlocksTest, RuntimeOnly) {
  TestManager manager;
  EXPECT_EQ(manager.size(), 0u);
  manager.call(0);
  manager.add([](int x) { calls.push_back(x); });
  manager.add([](int x) { calls.push_back(-x); });
  EXPECT_FALSE(manager.block()->is_flash());
  EXPECT_EQ(manager.size(), 2u);
  manager.call(3);
  EXPECT_EQ(calls, (std::vector<int>{3, -3}));
}

// Generated code never adds before install; live only because script/cpp_unit_test.py builds with -DESPHOME_DEBUG
TEST(CallbackBlocksDeathTest, AddBeforeInstallAsserts) {
  TestManager manager;
  manager.add([](int x) { calls.push_back(x); });
  Block block = make_block(&manager);
  EXPECT_DEATH(callback_blocks_install(&block, 1), "");
}

TEST_F(CallbackBlocksTest, InstallsConsecutiveRecords) {
  TestManager first, second;
  struct {
    Block a;
    ConstantCallbackBlock<void(int), 1> b;
  } records{make_block(&first),
            {&second,
             {CallbackBlockHeader::FLASH | 1u},
             {{&callback_function_thunk<int>, reinterpret_cast<void *>(&flash_second)}}}};
  callback_blocks_install(&records, 2);
  first.call(5);
  second.call(6);
  EXPECT_EQ(calls, (std::vector<int>{105, 205, 206}));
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

TEST_F(CallbackBlocksTest, MethodThunkPassesTheValue) {
  TestManager manager;
  Listener listener{300};
  ConstantCallbackBlock<void(int), 1> block{&manager,
                                            {CallbackBlockHeader::FLASH | 1u},
                                            {{&callback_method_thunk<Listener, &Listener::on_value, int>, &listener}}};
  callback_blocks_install(&block, 1);
  manager.call(7);
  EXPECT_EQ(calls, (std::vector<int>{307}));
}

struct Padding {
  int unused[3];
};
struct Derived : Padding, Listener {
  explicit Derived(int offset) : Listener{offset} {}
};

// A method inherited from a base that is not the first one is called on that base's subobject
TEST_F(CallbackBlocksTest, MethodThunkOnABaseThatIsNotFirst) {
  TestManager manager;
  Derived derived{400};
  ConstantCallbackBlock<void(int), 1> block{&manager,
                                            {CallbackBlockHeader::FLASH | 1u},
                                            {{&callback_method_thunk<Derived, &Derived::on_value, int>, &derived}}};
  callback_blocks_install(&block, 1);
  manager.call(8);
  EXPECT_EQ(calls, (std::vector<int>{408}));
}

struct ConstListener {
  int offset;
  void on_value(int x) const noexcept { calls.push_back(this->offset + x); }
};

TEST_F(CallbackBlocksTest, MethodThunkCallsConstNoexceptMethod) {
  TestManager manager;
  ConstListener listener{500};
  ConstantCallbackBlock<void(int), 1> block{
      &manager,
      {CallbackBlockHeader::FLASH | 1u},
      {{&callback_method_thunk<ConstListener, &ConstListener::on_value, int>, &listener}}};
  callback_blocks_install(&block, 1);
  manager.call(9);
  EXPECT_EQ(calls, (std::vector<int>{509}));
}

static void on_ref(int &x) { x += 10; }

// A reference parameter keeps its type in the generated function, a value is taken by const reference
TEST_F(CallbackBlocksTest, FunctionThunkKeepsReferenceParameters) {
  LazyCallbackManager<void(int &)> manager;
  ConstantCallbackBlock<void(int &), 1> block{&manager,
                                              {CallbackBlockHeader::FLASH | 1u},
                                              {{&callback_function_thunk<int &>, reinterpret_cast<void *>(&on_ref)}}};
  callback_blocks_install(&block, 1);
  int value = 1;
  manager.call(value);
  EXPECT_EQ(value, 11);
}

}  // namespace esphome::core::testing
