"""Integration test for constant_brightness with gamma correction.

Tests constant_brightness: true, false and color_temperature_priority cwww
lights with gamma correction in a single compilation to verify:
- constant_brightness: true maintains constant total CW+WW power output
- constant_brightness: false correctly varies total power across color temps
- constant_brightness: color_temperature_priority keeps total CW+WW power
  constant up to half (linear) brightness and drives both channels fully at
  full brightness where the color temperature allows
- a color_temperature_priority light with a cold_to_warm_ratio of 0.7077
  (channels giving 0.92 and 1.30) drives both channels fully where their light
  balances and keeps the light (0.92 * cold + 1.30 * warm) constant at low
  brightness

This is a regression test for https://github.com/esphome/esphome/issues/15040
where the gamma LUT refactor (#14123) broke constant_brightness by applying
gamma after the balancing formula instead of before it.
"""

from __future__ import annotations

import re
from typing import Any

from aioesphomeapi import LightInfo, LightState
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity, subscribe_after_initial_states
from .types import APIClientConnectedFactory, RunCompiledFunction

CB_CW_RE = re.compile(r"(?<!N)CB_CW_OUTPUT:([\d.]+)")
CB_WW_RE = re.compile(r"(?<!N)CB_WW_OUTPUT:([\d.]+)")
NCB_CW_RE = re.compile(r"NCB_CW_OUTPUT:([\d.]+)")
NCB_WW_RE = re.compile(r"NCB_WW_OUTPUT:([\d.]+)")
CTP_CW_RE = re.compile(r"CTP_CW_OUTPUT:([\d.]+)")
CTP_WW_RE = re.compile(r"CTP_WW_OUTPUT:([\d.]+)")
WEIGHTED_CW_RE = re.compile(r"WEIGHTED_CW_OUTPUT:([\d.]+)")
WEIGHTED_WW_RE = re.compile(r"WEIGHTED_WW_OUTPUT:([\d.]+)")
RGBWW_CW_RE = re.compile(r"RGBWW_CW_OUTPUT:([\d.]+)")
RGBWW_WW_RE = re.compile(r"RGBWW_WW_OUTPUT:([\d.]+)")
# Only the ratio is configured (0.7077); these two are in the same ratio
COLD_RELATIVE = 0.92
WARM_RELATIVE = 1.30
COLD_MIREDS = 153.0
WARM_MIREDS = 500.0


def mireds_for(cold_fraction: float) -> float:
    """Mireds at which the cold channel's linear share of the light is cold_fraction."""
    return WARM_MIREDS - cold_fraction * (WARM_MIREDS - COLD_MIREDS)


@pytest.mark.asyncio
async def test_light_constant_brightness(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test constant_brightness true, false and color_temperature_priority with gamma."""
    waiter = LineWaiter()

    def latest(pattern: re.Pattern[str]) -> float:
        """Return the last output value logged so far, or 0.0 if none."""
        for line in reversed(waiter.lines):
            if match := pattern.search(line):
                return float(match[1])
        return 0.0

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        cb_light = require_entity(entities, "test_cb_light", LightInfo, exact=True)
        ncb_light = require_entity(entities, "test_ncb_light", LightInfo, exact=True)
        ctp_light = require_entity(entities, "test_ctp_light", LightInfo, exact=True)
        weighted_light = require_entity(
            entities, "test_weighted_light", LightInfo, exact=True
        )
        rgbww_light = require_entity(
            entities, "test_rgbww_light", LightInfo, exact=True
        )

        sub = await subscribe_after_initial_states(client, entities)

        async def send_and_wait(light_key: int, **kwargs: Any) -> LightState:
            """Send a light command and return the light's next state."""
            next_light = sub.waiter.next_state(light_key, LightState)
            client.light_command(key=light_key, **kwargs)
            return await next_light

        # --- Test constant_brightness: true ---

        # Turn on CB light at full brightness
        await send_and_wait(
            cb_light.key,
            state=True,
            brightness=1.0,
            color_temperature=153.0,
            transition_length=0,
        )

        test_mireds = [
            153.0,  # Pure cold white
            200.0,  # Mostly cold
            280.0,  # Mixed
            326.5,  # Midpoint
            400.0,  # Mostly warm
            500.0,  # Pure warm white
        ]

        cb_totals: list[tuple[float, float, float]] = []
        for mireds in test_mireds:
            await send_and_wait(
                cb_light.key, color_temperature=mireds, transition_length=0
            )
            cb_totals.append((mireds, latest(CB_CW_RE), latest(CB_WW_RE)))

        # All totals should be approximately equal (constant brightness)
        reference_total = next((cw + ww for _, cw, ww in cb_totals if cw + ww > 0), 0)
        assert reference_total > 0, (
            f"Reference total power is zero, CB light outputs not working. "
            f"Values: {cb_totals}"
        )

        for mireds, cw, ww in cb_totals:
            total = cw + ww
            assert total == pytest.approx(reference_total, rel=0.05), (
                f"constant_brightness: Total power at {mireds} mireds "
                f"({total:.4f}) differs from reference ({reference_total:.4f}) "
                f"by more than 5%. CW={cw:.4f}, WW={ww:.4f}. "
                f"All values: {cb_totals}"
            )

        # --- Test constant_brightness: false ---

        # Turn on NCB light at full brightness
        await send_and_wait(
            ncb_light.key,
            state=True,
            brightness=1.0,
            color_temperature=153.0,
            transition_length=0,
        )

        ncb_totals: list[tuple[float, float, float]] = []
        for mireds in test_mireds:
            await send_and_wait(
                ncb_light.key, color_temperature=mireds, transition_length=0
            )
            ncb_totals.append((mireds, latest(NCB_CW_RE), latest(NCB_WW_RE)))

        extreme_cw = ncb_totals[0]  # 153 mireds - pure cold
        extreme_ww = ncb_totals[-1]  # 500 mireds - pure warm
        midpoint = ncb_totals[3]  # 326.5 mireds - midpoint

        # At pure cold white, WW should be ~0
        assert extreme_cw[2] == pytest.approx(0.0, abs=0.01), (
            f"Pure cold white should have WW~0, got WW={extreme_cw[2]:.4f}"
        )
        # At pure warm white, CW should be ~0
        assert extreme_ww[1] == pytest.approx(0.0, abs=0.01), (
            f"Pure warm white should have CW~0, got CW={extreme_ww[1]:.4f}"
        )

        # At midpoint, both channels should be non-zero
        assert midpoint[1] > 0.05, f"Midpoint CW should be >0.05, got {midpoint[1]:.4f}"
        assert midpoint[2] > 0.05, f"Midpoint WW should be >0.05, got {midpoint[2]:.4f}"

        # Total power at midpoint should be higher than at the extremes
        midpoint_total = midpoint[1] + midpoint[2]
        extreme_cw_total = extreme_cw[1] + extreme_cw[2]
        extreme_ww_total = extreme_ww[1] + extreme_ww[2]

        assert midpoint_total > extreme_cw_total, (
            f"Midpoint total ({midpoint_total:.4f}) should be > pure CW total "
            f"({extreme_cw_total:.4f}). All values: {ncb_totals}"
        )
        assert midpoint_total > extreme_ww_total, (
            f"Midpoint total ({midpoint_total:.4f}) should be > pure WW total "
            f"({extreme_ww_total:.4f}). All values: {ncb_totals}"
        )

        # --- Test constant_brightness: color_temperature_priority ---

        async def outputs(
            light_key: int,
            cold_re: re.Pattern[str],
            warm_re: re.Pattern[str],
            **kwargs: Any,
        ) -> tuple[float, float]:
            """Send a command and return the cold/warm levels its write logs."""
            cold = waiter.expect(cold_re)
            warm = waiter.expect(warm_re)
            client.light_command(key=light_key, transition_length=0, **kwargs)
            return float((await waiter.wait(cold))[1]), float(
                (await waiter.wait(warm))[1]
            )

        async def ctp_outputs(**kwargs: Any) -> tuple[float, float]:
            return await outputs(ctp_light.key, CTP_CW_RE, CTP_WW_RE, **kwargs)

        # Full brightness at the midpoint drives both channels fully
        cw, ww = await ctp_outputs(state=True, brightness=1.0, color_temperature=326.5)
        assert cw == pytest.approx(1.0, abs=0.01)
        assert ww == pytest.approx(1.0, abs=0.01)

        # Full brightness at pure cold white drives only the cold channel fully
        cw, ww = await ctp_outputs(color_temperature=153.0)
        assert cw == pytest.approx(1.0, abs=0.01)
        assert ww == pytest.approx(0.0, abs=0.01)

        # Half linear brightness (0.5 ** (1 / 2.8) before gamma) sums to full output,
        # split by the linear color temperature fractions
        await ctp_outputs(brightness=0.7807, color_temperature=WARM_MIREDS)
        for mireds in test_mireds:
            cw, ww = await ctp_outputs(color_temperature=mireds)
            cold_fraction = (WARM_MIREDS - mireds) / (WARM_MIREDS - COLD_MIREDS)
            assert cw == pytest.approx(cold_fraction, abs=0.02), (
                f"color_temperature_priority: CW at {mireds} mireds is {cw:.4f}, "
                f"expected {cold_fraction:.4f} (WW={ww:.4f})"
            )
            assert ww == pytest.approx(1.0 - cold_fraction, abs=0.02), (
                f"color_temperature_priority: WW at {mireds} mireds is {ww:.4f}, "
                f"expected {1.0 - cold_fraction:.4f} (CW={cw:.4f})"
            )

        # --- color_temperature_priority with unequal channels ---

        async def weighted_outputs(**kwargs: Any) -> tuple[float, float]:
            return await outputs(
                weighted_light.key, WEIGHTED_CW_RE, WEIGHTED_WW_RE, **kwargs
            )

        # Full brightness drives both channels fully where their light balances
        balanced = mireds_for(COLD_RELATIVE / (COLD_RELATIVE + WARM_RELATIVE))
        cw, ww = await weighted_outputs(
            state=True, brightness=1.0, color_temperature=balanced
        )
        assert cw == pytest.approx(1.0, abs=0.02)
        assert ww == pytest.approx(1.0, abs=0.02)

        # At 40% linear brightness (0.4 ** (1 / 2.8) before gamma) the light is
        # constant: the weaker cold strip alone can give it up to
        # 0.92 / (0.92 + 1.30) = 41%, beyond that the cold end runs out
        expected_light = 0.4 * (COLD_RELATIVE + WARM_RELATIVE)
        await weighted_outputs(
            brightness=0.4 ** (1 / 2.8), color_temperature=WARM_MIREDS
        )
        for mireds in test_mireds:
            cw, ww = await weighted_outputs(color_temperature=mireds)
            light_out = COLD_RELATIVE * cw + WARM_RELATIVE * ww
            assert light_out == pytest.approx(expected_light, rel=0.03), (
                f"Light at {mireds} mireds is {light_out:.4f}, expected "
                f"{expected_light:.4f} (CW={cw:.4f}, WW={ww:.4f})"
            )

        # --- Plain rgbww: cold white only at the cold end ---
        cw, ww = await outputs(
            rgbww_light.key,
            RGBWW_CW_RE,
            RGBWW_WW_RE,
            state=True,
            brightness=1.0,
            color_temperature=153.0,
        )
        assert cw == pytest.approx(1.0, abs=0.01)
        assert ww == pytest.approx(0.0, abs=0.01)
