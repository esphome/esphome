#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/network/uplink_health.h"

namespace esphome::network::testing {

static constexpr uint8_t FAILURES = 3;
static constexpr uint8_t SUCCESSES = 2;

/// Records `rounds` (true = passed) and returns the verdict after each one.
static std::vector<bool> verdicts(UplinkHealth &health, const std::vector<bool> &rounds) {
  std::vector<bool> result;
  result.reserve(rounds.size());
  for (bool passed : rounds) {
    health.record(passed, FAILURES, SUCCESSES);
    result.push_back(health.healthy);
  }
  return result;
}

TEST(UplinkHealth, StartsHealthy) {
  UplinkHealth health;
  EXPECT_TRUE(health.healthy);
}

TEST(UplinkHealth, TurnsUnhealthyAfterConsecutiveFailures) {
  UplinkHealth health;
  EXPECT_EQ(verdicts(health, {false, false, false}), (std::vector<bool>{true, true, false}));
}

TEST(UplinkHealth, PassedRoundClearsTheFailureStreak) {
  UplinkHealth health;
  EXPECT_EQ(verdicts(health, {false, false, true, false, false}), (std::vector<bool>{true, true, true, true, true}));
}

TEST(UplinkHealth, RecoversAfterConsecutiveSuccesses) {
  UplinkHealth health;
  verdicts(health, {false, false, false});
  EXPECT_EQ(verdicts(health, {true, false, true, true}), (std::vector<bool>{false, false, false, true}));
}

TEST(UplinkHealth, ReportsOnlyChanges) {
  UplinkHealth health;
  EXPECT_FALSE(health.record(true, FAILURES, SUCCESSES));
  EXPECT_FALSE(health.record(false, FAILURES, SUCCESSES));
  EXPECT_FALSE(health.record(false, FAILURES, SUCCESSES));
  EXPECT_TRUE(health.record(false, FAILURES, SUCCESSES));
  EXPECT_FALSE(health.record(false, FAILURES, SUCCESSES));
  EXPECT_FALSE(health.record(true, FAILURES, SUCCESSES));
  EXPECT_TRUE(health.record(true, FAILURES, SUCCESSES));
}

TEST(UplinkHealth, SingleRoundThresholds) {
  UplinkHealth health;
  EXPECT_TRUE(health.record(false, 1, 1));
  EXPECT_FALSE(health.healthy);
  EXPECT_TRUE(health.record(true, 1, 1));
  EXPECT_TRUE(health.healthy);
}

/// Per-position state of up to three interfaces, position 0 ranking highest.
struct Links {
  std::vector<bool> connected;
  std::vector<bool> healthy;

  size_t select() const {
    return select_uplink(
        this->connected.size(), [this](size_t i) { return this->connected[i]; },
        [this](size_t i) { return this->healthy[i]; });
  }
  std::vector<bool> probed() const {
    std::vector<bool> result;
    result.reserve(this->connected.size());
    for (size_t i = 0; i < this->connected.size(); i++) {
      result.push_back(is_probed(
          i, this->connected.size(), [this](size_t j) { return this->connected[j]; },
          [this](size_t j) { return this->healthy[j]; }));
    }
    return result;
  }
};

struct SelectCase {
  const char *name;
  Links links;
  size_t expected;
};

TEST(UplinkHealth, SelectUplink) {
  const SelectCase cases[] = {
      {"both healthy, first wins", {{true, true}, {true, true}}, 0},
      {"first unhealthy, second takes over", {{true, true}, {false, true}}, 1},
      // The verdict is kept while an interface is not probed, so these states occur: the lowest-ranked
      // connected interface can still be unhealthy from a round it failed while something ranked below it
      {"first unhealthy and second down, first kept", {{true, false}, {false, true}}, 0},
      {"both unhealthy, first kept", {{true, true}, {false, false}}, 0},
      {"first down, second unhealthy, second kept", {{false, true}, {true, false}}, 1},
      {"none connected", {{false, false}, {true, true}}, 2},
      {"middle one healthy wins over unhealthy first", {{true, true, true}, {false, true, true}}, 1},
      {"third healthy wins over two unhealthy", {{true, true, true}, {false, false, true}}, 2},
      {"empty order", {{}, {}}, 0},
  };
  for (const auto &c : cases) {
    EXPECT_EQ(c.links.select(), c.expected) << c.name;
  }
}

struct ProbeCase {
  const char *name;
  Links links;
  std::vector<bool> expected;
};

TEST(UplinkHealth, IsProbed) {
  const ProbeCase cases[] = {
      {"first healthy: only the first, the standby costs nothing", {{true, true}, {true, true}}, {true, false}},
      {"first unhealthy: only the first, to see it recover; the fallback holding the route costs nothing",
       {{true, true}, {false, true}},
       {true, false}},
      {"both unhealthy: only the first, nothing ranks below the fallback",
       {{true, true}, {false, false}},
       {true, false}},
      {"lone uplink: nothing to fail over to", {{true, false}, {true, true}}, {false, false}},
      {"lone fallback: nothing to fail over to", {{false, true}, {true, true}}, {false, false}},
      {"nothing connected", {{false, false}, {true, true}}, {false, false}},
      {"second healthy holder: the unhealthy first and the holder, not the third",
       {{true, true, true}, {false, true, true}},
       {true, true, false}},
      {"third holds the route: the two unhealthy above it, not the third",
       {{true, true, true}, {false, false, true}},
       {true, true, false}},
      {"first down: the second holds the route, the third is standby",
       {{false, true, true}, {true, true, true}},
       {false, true, false}},
  };
  for (const auto &c : cases) {
    EXPECT_EQ(c.links.probed(), c.expected) << c.name;
  }
}

TEST(UplinkHealth, SelectedInterfaceIsProbedWhenSomethingStandsBelowIt) {
  // Whatever the state, the interface holding the route is probed exactly when a connected
  // interface ranks below it, so a failing uplink is noticed whenever there is a fallback, and
  // the lowest-ranked connected interface never costs probe traffic.
  for (unsigned connected = 0; connected < 8; connected++) {
    for (unsigned healthy = 0; healthy < 8; healthy++) {
      Links links{{}, {}};
      for (size_t i = 0; i < 3; i++) {
        links.connected.push_back((connected >> i) & 1);
        links.healthy.push_back((healthy >> i) & 1);
      }
      const size_t selected = links.select();
      const auto probed = links.probed();
      if (selected >= 3) {
        EXPECT_EQ(probed, (std::vector<bool>{false, false, false}));
        continue;
      }
      bool fallback_below = false;
      for (size_t i = selected + 1; i < 3; i++)
        fallback_below |= static_cast<bool>(links.connected[i]);
      EXPECT_EQ(probed[selected], fallback_below) << "connected " << connected << " healthy " << healthy;
      size_t last_connected = 3;
      for (size_t i = 0; i < 3; i++) {
        if (links.connected[i])
          last_connected = i;
      }
      EXPECT_FALSE(probed[last_connected]) << "connected " << connected << " healthy " << healthy;
    }
  }
}

TEST(UplinkHealth, DeadInterfaceStaysPassedOverAfterReconnecting) {
  // Wi-Fi first, modem second. Wi-Fi fails its rounds and the modem takes the route.
  Links links{{true, true}, {true, true}};
  UplinkHealth wifi;
  for (int i = 0; i < FAILURES; i++)
    wifi.record(false, FAILURES, SUCCESSES);
  links.healthy[0] = wifi.healthy;
  EXPECT_EQ(links.select(), 1u);
  // Wi-Fi drops and comes back: it keeps its verdict, so the route stays on the modem, and it is
  // probed again to notice its recovery.
  links.connected[0] = false;
  EXPECT_EQ(links.select(), 1u);
  links.connected[0] = true;
  EXPECT_EQ(links.select(), 1u);
  EXPECT_EQ(links.probed(), (std::vector<bool>{true, false}));
  // Once it passes enough rounds, it takes the route back.
  for (int i = 0; i < SUCCESSES; i++)
    wifi.record(true, FAILURES, SUCCESSES);
  links.healthy[0] = wifi.healthy;
  EXPECT_EQ(links.select(), 0u);
}

TEST(UplinkHealth, LastConnectedInterfaceKeepsTheRouteWhenFoundDead) {
  // Wi-Fi was found dead while the modem stood by, then the modem dropped: Wi-Fi is not probed
  // (nothing to fail over to) and keeps the route, as a doubtful route beats none.
  Links links{{true, false}, {false, true}};
  EXPECT_EQ(links.select(), 0u);
  EXPECT_EQ(links.probed(), (std::vector<bool>{false, false}));
}

}  // namespace esphome::network::testing
