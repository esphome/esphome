#include <gtest/gtest.h>

#include "esphome/components/emontx/emontx.h"

namespace esphome::emontx::testing {

TEST(EmonTxUartClaim, RefusedWhilePaused) {
  EmonTx sut;
  sut.set_paused(true);
  EXPECT_FALSE(sut.try_claim_uart());
  sut.set_paused(false);
  EXPECT_FALSE(sut.is_paused());  // the refused claim left nothing behind
}

TEST(EmonTxUartClaim, NotReleasedByResume) {
  EmonTx sut;
  ASSERT_TRUE(sut.try_claim_uart());
  EXPECT_TRUE(sut.is_paused());

  sut.set_paused(false);  // emontx.resume during a flash
  EXPECT_TRUE(sut.is_paused());

  sut.set_paused(true);  // emontx.pause during a flash outlives it
  sut.release_uart();
  EXPECT_TRUE(sut.is_paused());
  sut.set_paused(false);
  EXPECT_FALSE(sut.is_paused());
}

}  // namespace esphome::emontx::testing
