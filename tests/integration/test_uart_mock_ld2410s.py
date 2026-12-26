"""Integration tests for the LD2410S component with mock UART.

test_uart_mock_ld2410s:
  1. Init sequence - 3.5 s after boot (no frame comes earlier), config-mode start, version read, parameter read, output-mode
     switch and config-mode end go out in order, each after the previous one is
     acknowledged, then the component logs "Setup done" and clears its warning;
     the version and parameter answers are parsed and logged; the version read answered
     with the wake-up acknowledgement of a sleeping module is sent again
  1a. The numbers show the values read at init in their own units (gates of 0.7 m,
     seconds, tenths of a hertz) and the response speed select shows Normal
  1b. Setting the max distance number to 7.3 m writes all six parameters (gate 10
     plus the values read at init) inside a configuration-mode session and reads
     them back, and the number reports the 7 m the module got, not 7.3 m
  1c. Selecting the Fast response speed writes speed 10 with the same values and
     the select reports Fast
  1d. Setting no delay to 20 s reports 20 s at once; the module rejects the write,
     so the values are read back and the number shows the module's own value again
  2. Presence from short frames (states 0/1 off, 2/3 on) and from a standard
     data frame
  3. Resync - a noise byte or a partial header directly before a short frame
     does not hide that frame
  4. A short frame and a standard frame whose state byte is above 3 are
     dropped without publishing, and the short frame after each still publishes

test_uart_mock_ld2410s_recovery (the mock never answers the init commands):
  0. A number or select changed before the module answered logs that the change
     is ignored and publishes nothing
  1. Config-mode start is resent after the acknowledgement timeout
  2. Once the retries run out, config-mode end is sent and the component warns
     that it is starting over
  3. A standard frame whose length field exceeds the receive buffer is dropped
  4. A truncated standard frame swallows the bytes after it up to its declared
     length and fails the footer check; the swallowed bytes are rescanned, so
     the short frames hidden in them still publish
  5. A command frame with a bad footer is dropped
  6. 100 bytes that never start a header are skipped
  7. A standard frame of the largest size that fits (86 byte payload) is accepted

test_uart_mock_ld2410s_engineering:
  1. Picking Engineering on the output mode select sends the output mode 2 in a session of its own; the engineering
     frame after it shows the hold time left (80 frames of 1/8 s = 10 s) and the absence check progress (12 of 24
     frames = 50 %)
  2. Minimal frames 2.5 s later mean the module restarted: the init runs again and sends the output mode 2
  3. The lock_state action writes only the state lock parameter (0x11 for state 1), unlock_state writes 0

test_uart_mock_ld2410s_link_lost (the mock reports firmware 1.2.3):
  0. Firmware other than 1.1.1 logs a warning and the parameters are not read
  1. Short frames arriving for longer than the 5 s link timeout keep the link up; one of them carries a state locked
     from the vendor's tool (0x12), which counts as state 2
  1a. The error text the module prints when it stops is logged once as an error
  2. 5 s of silence logs "No data for 5 s (0 frames dropped), starting over", sets the warning flag
     and sends a new config-mode start
"""

from __future__ import annotations

import asyncio
from collections.abc import Callable
import re

from aioesphomeapi import (
    APIClient,
    ButtonInfo,
    EntityInfo,
    EntityState,
    NumberInfo,
    NumberState,
    SelectInfo,
    SelectState,
)
import pytest

from .log_utils import LineWaiter
from .state_utils import (
    SensorStateCollector,
    require_entity,
    subscribe_after_initial_states,
)
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

CONFIG_START_TX = "FD:FC:FB:FA:04:00:FF:00:01:00:04:03:02:01"
VERSION_READ_TX = "FD:FC:FB:FA:02:00:00:00:04:03:02:01"
SERIAL_NUMBER_READ_TX = "FD:FC:FB:FA:02:00:11:00:04:03:02:01"
PARAMETERS_READ_TX = (
    "FD:FC:FB:FA:0E:00:71:00:0A:00:05:00:06:00:02:00:0C:00:0B:00:04:03:02:01"
)
OUTPUT_MODE_TX = "FD:FC:FB:FA:08:00:7A:00:00:00:00:00:00:00:04:03:02:01"
CONFIG_END_TX = "FD:FC:FB:FA:02:00:FE:00:04:03:02:01"
INIT_TX = [
    CONFIG_START_TX,
    # The fixture answers the first version read with a wake-up acknowledgement
    VERSION_READ_TX,
    VERSION_READ_TX,
    SERIAL_NUMBER_READ_TX,
    # The fixture cuts the first answer short, so the read goes out again
    PARAMETERS_READ_TX,
    PARAMETERS_READ_TX,
    OUTPUT_MODE_TX,
    CONFIG_END_TX,
]


def _parameters_write_tx(no_delay: int, speed: int) -> str:
    """The 0x0070 write with min gate 0, max gate 10 and both frequencies 80."""
    values = [(0x0A, 0), (0x05, 10), (0x06, no_delay), (0x02, 80), (0x0C, 80)]
    body = "".join(f"{key:02X}:00:{value:02X}:00:00:00:" for key, value in values)
    return f"FD:FC:FB:FA:26:00:70:00:{body}0B:00:{speed:02X}:00:00:00:04:03:02:01"


WRITE_TX = [
    CONFIG_START_TX,
    _parameters_write_tx(10, 5),
    PARAMETERS_READ_TX,
    CONFIG_END_TX,
]
# The same values with response speed 10 (Fast)
SPEED_WRITE_TX = [
    CONFIG_START_TX,
    _parameters_write_tx(10, 10),
    PARAMETERS_READ_TX,
    CONFIG_END_TX,
]
# No delay 20 s; the fixture rejects it, and the init that reads the values back follows
REJECTED_WRITE_TX = [CONFIG_START_TX, _parameters_write_tx(20, 10), CONFIG_START_TX]
# Logged once the version and parameter answers are parsed
PARSED_ANSWERS = [
    "Module woke up, resending command 0000",
    "Firmware 1.1.1",
    "Serial number ICL_LP",
    "Parameter answer too short (4 bytes)",
    "Parameters: gates 0 to 16, no delay 10 s",
]

ANSI_ESCAPE = re.compile(r"\x1b\[[0-9;]*m")
TX_LINE = re.compile(r"uart_mock.*TX .*bytes: ")

# has_target after each injection: short 2, short 0, standard frame state 2,
# short 1, noise + short 2, short 0, partial header + short 3,
# short 7 (dropped) + short 0, standard frame state 7 (dropped) + short 2
EXPECTED_PRESENCE = [True, False, True, False, True, False, True, False, True]
# The short frame and the standard frame with state 7 are logged as dropped
EXPECTED_DROPPED_STATES = ["7", "7"]

# has_target after each recovery phase (see uart_mock_ld2410s_recovery.yaml).
# The truncated frame swallows the state 2 short frame after it plus the header
# byte of the following state 0 short frame; the footer mismatch rescans those
# bytes, which publishes the swallowed frame and resumes the next one.
EXPECTED_RECOVERY_PRESENCE = [
    True,  # baseline short frame
    False,  # short frame right after the oversized length field, still parsed
    True,  # rescued: short frame swallowed by the truncated standard frame
    False,  # short frame whose header byte completed the truncated frame
    True,  # short frame
    False,  # short frame after the command frame with a bad footer
    True,  # short frame after 100 junk bytes
    False,  # short frame
    True,  # maximum-size standard frame
    False,  # short frame
]
# The truncated frame takes the next 6 bytes to reach its declared length
TRUNCATED_FRAME_HEX = "F4:F3:F2:F1:05:00:01:02:2C:6E:02:2C:01:62:6E"
BAD_COMMAND_FRAME_HEX = "FD:FC:FB:FA:04:00:FE:01:00:00:00:00:00:00"


def _tx_frame(line: str) -> str | None:
    """Return the hex payload of a uart_mock TX log line, or None."""
    if not TX_LINE.search(line):
        return None
    return ANSI_ESCAPE.sub("", line.split("bytes: ", 1)[1]).strip()


async def _start_scenario(
    client: APIClient,
    collector: SensorStateCollector,
    on_state: Callable[[EntityState], None] | None = None,
) -> list[EntityInfo]:
    """Subscribe past the initial states, then start the mock scenario; returns the entities."""
    entities, _ = await client.list_entities_services()
    collector.build_key_mapping(entities)
    await subscribe_after_initial_states(
        client, entities, on_state=on_state or collector.on_state
    )
    start_btn = require_entity(entities, "start_scenario", ButtonInfo)
    client.button_command(start_btn.key)
    return entities


async def _wait_for_presence(
    collector: SensorStateCollector, waiter: asyncio.Future[bool]
) -> None:
    await wait_or_fail(
        waiter,
        5.0,
        "Timeout waiting for presence updates",
        has_target=collector.binary_states["has_target"],
    )


@pytest.mark.asyncio
async def test_uart_mock_ld2410s(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test the LD2410S init sequence, presence parsing and receiver resync."""
    waiter = LineWaiter()
    setup_done = waiter.expect(re.compile(r"\[ld2410s.*Setup done"))
    warning_cleared = waiter.expect("ld2410s cleared Warning flag")

    def tx_frames() -> list[str]:
        return [
            frame for line in waiter.lines if (frame := _tx_frame(line)) is not None
        ]

    collector = SensorStateCollector(
        sensor_names=["distance"], binary_sensor_names=["has_target"]
    )
    number_states: dict[int, list[float]] = {}
    select_states: list[str] = []

    def on_state(state: EntityState) -> None:
        collector.on_state(state)
        if isinstance(state, NumberState):
            number_states.setdefault(state.key, []).append(state.state)
        if isinstance(state, SelectState):
            select_states.append(state.state)

    all_presence = collector.add_waiter(
        lambda: len(collector.binary_states["has_target"]) >= len(EXPECTED_PRESENCE)
    )

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        # The first init waits 3.5 s after boot for the module, which sends no frame here
        await wait_or_fail(
            asyncio.gather(setup_done, warning_cleared),
            10.0,
            "Init sequence did not finish",
            tx_frames=tx_frames,
        )

        init = len(INIT_TX)
        assert tx_frames()[:init] == INIT_TX
        parsed_answers = [
            answer
            for line in waiter.lines
            for answer in PARSED_ANSWERS
            if answer in line
        ]
        assert parsed_answers == PARSED_ANSWERS

        entities, _ = await client.list_entities_services()
        collector.build_key_mapping(entities)
        max_distance_key = require_entity(entities, "max_distance", NumberInfo).key
        sub = await subscribe_after_initial_states(client, entities, on_state=on_state)
        # The values read from the module: gate 16, 10 s, 80 tenths of a hertz, speed 5
        no_delay_key = require_entity(entities, "no_delay", NumberInfo).key
        frequency_key = require_entity(
            entities, "status_reporting_frequency", NumberInfo
        ).key
        speed_key = require_entity(entities, "response_speed", SelectInfo).key
        initial = sub.initial_states
        assert initial[max_distance_key].state == pytest.approx(11.2)
        assert initial[no_delay_key].state == pytest.approx(10)
        assert initial[frequency_key].state == pytest.approx(8.0)
        assert initial[speed_key].state == "Normal"

        # 7.3 m is between gates 10 and 11: gate 10 is written and 7 m reported
        client.number_command(max_distance_key, 7.3)
        await waiter.wait_count(TX_LINE, init + 4, 5.0, "Parameter write not sent")
        assert tx_frames()[init : init + 4] == WRITE_TX, tx_frames()
        # Shown at once, then again from the read after the write
        assert number_states[max_distance_key] == [pytest.approx(7.0)] * 2

        client.select_command(speed_key, "Fast")
        await waiter.wait_count(TX_LINE, init + 8, 5.0, "Response speed write not sent")
        assert tx_frames()[init + 4 : init + 8] == SPEED_WRITE_TX, tx_frames()
        assert select_states[-1] == "Fast"

        start_btn = require_entity(entities, "start_scenario", ButtonInfo)
        client.button_command(start_btn.key)
        await _wait_for_presence(collector, all_presence)
        # Let any unexpected extra update arrive before comparing
        await asyncio.sleep(0.3)

        assert collector.binary_states["has_target"] == EXPECTED_PRESENCE
        dropped_states = [
            ANSI_ESCAPE.sub("", line.split("state ", 1)[1]).strip()
            for line in waiter.lines
            if "Dropping frame with impossible state " in line
        ]
        assert dropped_states == EXPECTED_DROPPED_STATES
        # A target 300 cm away, then none: the distance follows the presence
        assert collector.sensor_states["distance"][:2] == [300, 0]
        # Data frames must not restart the init sequence
        assert len(tx_frames()) == init + 8, tx_frames()

        # A rejected write leaves configuration mode and reads the module's values back
        read_back = waiter.expect("Parameters: gates 0 to 10, no delay 10 s")
        client.number_command(no_delay_key, 20)
        await wait_or_fail(read_back, 5.0, "Values not read back", tx_frames=tx_frames)

        async def republished() -> None:
            while number_states.get(no_delay_key, [None])[-1] != pytest.approx(10):
                await asyncio.sleep(0.01)

        await wait_or_fail(republished(), 5.0, "Read-back values not published")
        assert tx_frames()[init + 8 : init + 11] == REJECTED_WRITE_TX, tx_frames()
        assert number_states[no_delay_key][-2:] == [
            pytest.approx(20),
            pytest.approx(10),
        ]
        # The accepted writes stay
        assert number_states[max_distance_key][-1] == pytest.approx(7.0)
        assert select_states[-1] == "Fast"


@pytest.mark.asyncio
async def test_uart_mock_ld2410s_recovery(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test the unanswered-command retry, and that bad frames do not stop later ones."""
    loop = asyncio.get_running_loop()
    tx_frames: list[tuple[float, str]] = []
    resent = loop.create_future()
    gave_up = loop.create_future()
    footer_mismatches: list[str] = []
    ignored_changes = 0

    def line_callback(line: str) -> None:
        nonlocal ignored_changes
        if (frame := _tx_frame(line)) is not None:
            tx_frames.append((loop.time(), frame))
        if "Parameters not read yet, change ignored" in line:
            ignored_changes += 1
        if "No acknowledgement for command 00FF, resending" in line and not (
            resent.done()
        ):
            resent.set_result(True)
        if (
            "No acknowledgement for command 00FF, starting over in 15 s" in line
            and not gave_up.done()
        ):
            gave_up.set_result(True)
        if "Footer does not match header: " in line:
            footer_mismatches.append(
                ANSI_ESCAPE.sub("", line.split("header: ", 1)[1]).strip()
            )

    collector = SensorStateCollector(
        sensor_names=[], binary_sensor_names=["has_target"]
    )
    all_presence = collector.add_waiter(
        lambda: (
            len(collector.binary_states["has_target"])
            >= len(EXPECTED_RECOVERY_PRESENCE)
        )
    )
    setting_states: list[EntityState] = []

    def on_state(state: EntityState) -> None:
        collector.on_state(state)
        if isinstance(state, (NumberState, SelectState)):
            setting_states.append(state)

    async with (
        run_compiled(yaml_config, line_callback=line_callback),
        api_client_connected() as client,
    ):
        entities = await _start_scenario(client, collector, on_state)
        # The module never answered, so both changes are refused and nothing is published
        client.number_command(
            require_entity(entities, "max_distance", NumberInfo).key, 7.0
        )
        client.select_command(
            require_entity(entities, "response_speed", SelectInfo).key, "Fast"
        )
        await _wait_for_presence(collector, all_presence)
        await wait_or_fail(
            asyncio.gather(resent, gave_up),
            5.0,
            "No resend or give-up warning",
            tx_frames=tx_frames,
        )
        # Let any unexpected extra update arrive before comparing
        await asyncio.sleep(0.3)

        # Recovery shows in the published states alone; the footer log below is
        # only a cross-check that needs the fixture's VERBOSE logger level
        assert collector.binary_states["has_target"] == EXPECTED_RECOVERY_PRESENCE
        assert ignored_changes == 2
        assert setting_states == []
        assert footer_mismatches == [TRUNCATED_FRAME_HEX, BAD_COMMAND_FRAME_HEX]

        frames = [frame for _, frame in tx_frames]
        # First send plus INIT_MAX_TIMEOUTS (2) resends, then config-mode end;
        # the restart after the 15 s pause is out of the test's time window
        assert frames == [CONFIG_START_TX] * 3 + [CONFIG_END_TX]
        # Resends follow the 300 ms acknowledgement timeout
        gaps = [b[0] - a[0] for a, b in zip(tx_frames, tx_frames[1:], strict=False)]
        assert all(0.2 <= gap <= 1.0 for gap in gaps), gaps


# has_target after each short frame in uart_mock_ld2410s_link_lost.yaml
EXPECTED_LINK_PRESENCE = [True, False, True, False, True, False, True]
LINK_TIMEOUT_S = 5.0


@pytest.mark.asyncio
async def test_uart_mock_ld2410s_link_lost(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that short frames keep the link alive and silence restarts the init."""
    loop = asyncio.get_running_loop()
    tx_frames: list[str] = []
    rx_injected_at: list[float] = []
    setup_done = loop.create_future()
    link_lost = loop.create_future()
    warning_set_after_loss = loop.create_future()
    restarted = loop.create_future()
    config_start_before_loss = 0
    other_firmware_warned = False
    error_text_logged = 0

    def line_callback(line: str) -> None:
        nonlocal config_start_before_loss, other_firmware_warned, error_text_logged
        if 'The module stopped with "Error State"' in line:
            error_text_logged += 1
        if "Firmware 1.2.3 is not 1.1.1" in line:
            other_firmware_warned = True
        if (frame := _tx_frame(line)) is not None:
            tx_frames.append(frame)
            if frame == CONFIG_START_TX and link_lost.done() and not restarted.done():
                restarted.set_result(True)
        if "uart_mock" in line and "Injecting " in line and "(injection " in line:
            rx_injected_at.append(loop.time())
        if "[ld2410s" in line and "Setup done" in line and not setup_done.done():
            setup_done.set_result(True)
        if (
            "No data for 5 s (0 frames dropped), starting over" in line
            and not link_lost.done()
        ):
            config_start_before_loss = tx_frames.count(CONFIG_START_TX)
            link_lost.set_result(loop.time())
        if (
            link_lost.done()
            and "ld2410s set Warning flag" in line
            and not warning_set_after_loss.done()
        ):
            warning_set_after_loss.set_result(True)

    collector = SensorStateCollector(
        sensor_names=[], binary_sensor_names=["has_target"]
    )
    all_presence = collector.add_waiter(
        lambda: (
            len(collector.binary_states["has_target"]) >= len(EXPECTED_LINK_PRESENCE)
        )
    )

    async with (
        run_compiled(yaml_config, line_callback=line_callback),
        api_client_connected() as client,
    ):
        await wait_or_fail(
            setup_done, 10.0, "Init sequence did not finish", tx_frames=tx_frames
        )

        await _start_scenario(client, collector)
        await wait_or_fail(
            all_presence,
            10.0,
            "Timeout waiting for presence updates",
            has_target=collector.binary_states["has_target"],
        )
        assert collector.binary_states["has_target"] == EXPECTED_LINK_PRESENCE
        assert other_firmware_warned
        assert PARAMETERS_READ_TX not in tx_frames, tx_frames

        lost_at = await wait_or_fail(
            link_lost, 7.0, "No link-lost warning", tx_frames=tx_frames
        )
        await wait_or_fail(
            asyncio.gather(warning_set_after_loss, restarted),
            1.0,
            "No warning flag or restart after the link was lost",
            tx_frames=tx_frames,
        )

        # The stream ran past the link timeout, so only the silence after it counts
        silence = lost_at - rx_injected_at[-1]
        assert silence >= LINK_TIMEOUT_S - 0.5, (
            f"Link declared lost {silence:.2f} s after the last frame"
        )

        assert error_text_logged == 1

        # The init sequence starts over with a new config-mode start
        assert config_start_before_loss == 1, tx_frames
        assert tx_frames.count(CONFIG_START_TX) == 2, tx_frames


ENGINEERING_MODE_TX = "FD:FC:FB:FA:08:00:7A:00:00:00:02:00:00:00:04:03:02:01"
LOCK_TX = "FD:FC:FB:FA:08:00:70:00:00:00:11:00:00:00:04:03:02:01"
UNLOCK_TX = "FD:FC:FB:FA:08:00:70:00:00:00:00:00:00:00:04:03:02:01"


@pytest.mark.asyncio
async def test_uart_mock_ld2410s_engineering(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test the engineering output mode, its restore after a module restart and the state lock actions."""
    waiter = LineWaiter()
    setup_done = waiter.expect(re.compile(r"\[ld2410s.*Setup done"))

    def tx_frames() -> list[str]:
        return [
            frame for line in waiter.lines if (frame := _tx_frame(line)) is not None
        ]

    collector = SensorStateCollector(
        sensor_names=["detection_state", "hold_remaining", "absence_check_progress"]
    )
    timers = collector.add_waiter(
        lambda: bool(collector.sensor_states["absence_check_progress"])
    )

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        await wait_or_fail(
            setup_done, 10.0, "Init sequence did not finish", tx_frames=tx_frames
        )
        entities, _ = await client.list_entities_services()
        collector.build_key_mapping(entities)
        await subscribe_after_initial_states(
            client, entities, on_state=collector.on_state
        )

        mode_sent = waiter.expect(ENGINEERING_MODE_TX)
        client.select_command(
            require_entity(entities, "output_mode", SelectInfo).key, "Engineering"
        )
        await waiter.wait(mode_sent, msg="Engineering output mode not sent")
        await wait_or_fail(
            timers, 5.0, "No engineering frame read", states=collector.sensor_states
        )
        assert collector.sensor_states["hold_remaining"][-1] == pytest.approx(10)
        assert collector.sensor_states["absence_check_progress"][-1] == pytest.approx(
            50
        )
        assert collector.sensor_states["detection_state"][-1] == pytest.approx(2)

        restarted = waiter.expect("Module back in minimal output, setting it up again")
        mode_again = waiter.expect(ENGINEERING_MODE_TX)
        setup_again = waiter.expect(re.compile(r"\[ld2410s.*Setup done"))
        client.button_command(
            require_entity(entities, "start_scenario", ButtonInfo).key
        )
        await waiter.wait(restarted, timeout=6.0, msg="Module restart not seen")
        await waiter.wait(
            mode_again, msg="Output mode not sent again after the restart"
        )
        await waiter.wait(setup_again, msg="The init after the restart did not finish")

        for button, frame in (("lock_state", LOCK_TX), ("unlock_state", UNLOCK_TX)):
            written = waiter.expect(frame)
            client.button_command(require_entity(entities, button, ButtonInfo).key)
            await waiter.wait(written, msg=f"{button} did not write the state lock")
