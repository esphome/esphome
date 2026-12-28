#include <gtest/gtest.h>

#include <string>

#include "esphome/components/emontx/update/flash_result.h"

namespace esphome::emontx::testing {

struct FlashFailureCase {
  const char *name;
  FlashResult result;
  const char *message;
};

class FlashFailureMessage : public ::testing::TestWithParam<FlashFailureCase> {};

TEST_P(FlashFailureMessage, TellsWhetherTheOldFirmwareIsKept) {
  EXPECT_STREQ(LOG_STR_ARG(flash_failure_message(GetParam().result)), GetParam().message);
}

INSTANTIATE_TEST_SUITE_P(
    EmonTxFlash, FlashFailureMessage,
    ::testing::Values(
        // emonlock, no power, or busy past the bootloader timeout: nothing was erased
        FlashFailureCase{"BootloaderNeverAnswers", FlashResult::FLASH_RESULT_FAILED_UNTOUCHED,
                         "Firmware flash FAILED before erasing; this attempt changed nothing on the emonTx."},
        FlashFailureCase{"FailedAfterErase", FlashResult::FLASH_RESULT_FAILED_ERASED,
                         "Firmware flash FAILED. The emonTx may have no working firmware now: flash it again."}),
    [](const ::testing::TestParamInfo<FlashFailureCase> &info) { return std::string(info.param.name); });

}  // namespace esphome::emontx::testing
