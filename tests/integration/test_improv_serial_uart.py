"""Integration test for improv_serial over a mocked UART bus.

Drives the improv serial protocol end to end on the host platform:
the fixture wires improv_serial to a uart_mock bus and shadows the wifi
component with a host stub. The test injects improv frames through an API
action and asserts on the framed responses that uart_mock logs as TX lines.

Covered:
  1. Get Current State reports AUTHORIZED
  2. Get Device Info returns the firmware/device info RPC response
  3. Get Wi-Fi Networks returns deduplicated scan results and a terminator
  4. Wi-Fi Settings for a network that cannot be joined reports an error
     when the third attempt starts, without waiting for the timer
  5. Wi-Fi Settings for a network joined on the third attempt provisions:
     a connection at the cutoff wins, the credentials are saved and
     PROVISIONED is reported

Between 1 and 2, a 255 byte payload, malformed input, two frames back to back
without a newline and a frame cut off past the timeout must each leave the
parser ready for the next request.
"""

from __future__ import annotations

import asyncio

import pytest

from .log_utils import LineWaiter
from .state_utils import require_service
from .types import APIClientConnectedFactory, RunCompiledFunction

# Improv serial framing (improv_serial_component.h)
IMPROV_HEADER = b"IMPROV"
IMPROV_VERSION = 1
TYPE_CURRENT_STATE = 0x01
TYPE_ERROR_STATE = 0x02
TYPE_RPC = 0x03
TYPE_RPC_RESPONSE = 0x04

# improv::Command values
CMD_GET_CURRENT_STATE = 0x02
CMD_GET_DEVICE_INFO = 0x03
CMD_GET_WIFI_NETWORKS = 0x04
CMD_WIFI_SETTINGS = 0x01

# improv::Error values
ERROR_INVALID_RPC = 0x01
ERROR_UNABLE_TO_CONNECT = 0x03


def build_rpc_frame(command: int, data: bytes = b"") -> list[int]:
    """Build a full improv serial frame carrying one RPC command."""
    payload = bytes([command, len(data)]) + data
    frame = IMPROV_HEADER + bytes([IMPROV_VERSION, TYPE_RPC, len(payload)]) + payload
    checksum = sum(frame) & 0xFF
    return list(frame + bytes([checksum]) + b"\n")


def state_frame_hex(state: int, frame_type: int = TYPE_CURRENT_STATE) -> str:
    """Full 12 byte one-value frame as hex, checksum and newline included."""
    frame = IMPROV_HEADER + bytes([IMPROV_VERSION, frame_type, 1, state])
    checksum = sum(frame) & 0xFF
    return ":".join(f"{b:02X}" for b in frame + bytes([checksum]) + b"\n")


def rpc_footer_hex(payload: bytes) -> str:
    """Checksum and newline footer written after an RPC response payload."""
    header = IMPROV_HEADER + bytes([IMPROV_VERSION, TYPE_RPC_RESPONSE, len(payload)])
    checksum = (sum(header) + sum(payload)) & 0xFF
    return f"{checksum:02X}:0A"


def wifi_settings_data(ssid: str, password: str) -> bytes:
    ssid_b = ssid.encode()
    pass_b = password.encode()
    return bytes([len(ssid_b)]) + ssid_b + bytes([len(pass_b)]) + pass_b


def hex_of(text: str) -> str:
    """Colon separated uppercase hex as logged by format_hex_pretty."""
    return ":".join(f"{b:02X}" for b in text.encode())


@pytest.mark.asyncio
async def test_improv_serial_uart(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        _entities, services = await client.list_entities_services()
        inject = require_service(services, "uart_inject")

        # 1. Get Current State: expect the complete current-state frame reporting
        # AUTHORIZED (0x02), checksum and newline included
        await client.execute_service(
            inject, {"payload": build_rpc_frame(CMD_GET_CURRENT_STATE)}
        )
        await waiter.wait_for("uart_mock", f"TX 12 bytes: {state_frame_hex(0x02)}")

        authorized = f"TX 12 bytes: {state_frame_hex(0x02)}"
        get_state = build_rpc_frame(CMD_GET_CURRENT_STATE)

        # The largest payload (255 bytes) fills the fixed frame buffer exactly
        reply = waiter.expect(authorized)
        await client.execute_service(
            inject, {"payload": build_rpc_frame(CMD_GET_CURRENT_STATE, bytes(253))}
        )
        await waiter.wait(reply, msg="no reply to a 255 byte payload")

        # A bad checksum is reported, and the next frame parses from the start
        bad = get_state.copy()
        bad[-2] ^= 0xFF
        error = waiter.expect(
            f"TX 12 bytes: {state_frame_hex(ERROR_INVALID_RPC, TYPE_ERROR_STATE)}"
        )
        reply = waiter.expect(authorized)
        await client.execute_service(inject, {"payload": bad + get_state})
        await waiter.wait(error, msg="no error frame for a bad checksum")
        await waiter.wait(reply, msg="no reply after a bad checksum")

        # Two requests back to back without a newline both get a reply
        bare = get_state[:-1]
        want = waiter.count(authorized) + 2
        await client.execute_service(inject, {"payload": bare + bare})
        await waiter.wait_count(
            authorized, want, msg="back to back frames did not both get a reply"
        )

        # A frame cut off for longer than the 100 ms timeout is discarded
        await client.execute_service(inject, {"payload": get_state[:8]})
        await asyncio.sleep(0.3)
        reply = waiter.expect(authorized)
        await client.execute_service(inject, {"payload": get_state})
        await waiter.wait(reply, msg="no reply after a timed out frame")

        # 2. Get Device Info: the always logged 9 byte response header, then the
        # payload with the firmware name (must stay under uart_mock's 64 byte
        # hex dump cap or the payload line reads "too large to log")
        await client.execute_service(
            inject, {"payload": build_rpc_frame(CMD_GET_DEVICE_INFO)}
        )
        await waiter.wait_for("uart_mock", "TX 9 bytes: 49:4D:50:52:4F:56:01:04")
        await waiter.wait_for("uart_mock", "TX ", hex_of("ESPHome"))

        # 3. Get Wi-Fi Networks: stub scan has TestNet twice (dedup keeps the
        # stronger), OpenNet, and a hidden entry (filtered). Expect one response
        # per visible network plus the empty terminator.
        await client.execute_service(
            inject, {"payload": build_rpc_frame(CMD_GET_WIFI_NETWORKS)}
        )
        await waiter.wait_for("uart_mock", hex_of("TestNet"))
        await waiter.wait_for("uart_mock", hex_of("OpenNet"))
        # Terminator: all three writes of the response frame; 9 byte header,
        # payload [0x04, 0x00, 0x00], then the checksum and newline footer
        await waiter.wait_for("uart_mock", "TX 9 bytes: 49:4D:50:52:4F:56:01:04:03")
        await waiter.wait_for("uart_mock", "TX 3 bytes: 04:00:00")
        await waiter.wait_for(
            "uart_mock", f"TX 2 bytes: {rpc_footer_hex(bytes([0x04, 0x00, 0x00]))}"
        )
        testnet_count = sum(
            1
            for line in waiter.lines
            if "uart_mock" in line and "TX " in line and hex_of("TestNet") in line
        )
        assert testnet_count == 1, (
            f"Duplicate scan entry not deduplicated: {testnet_count} TestNet responses"
        )

        # 4. Wi-Fi Settings for a network the stub fails to join: expect the
        # error frame once the third attempt starts, and the credentials dropped,
        # well before the 30 s timer
        error_frame = (
            f"TX 12 bytes: {state_frame_hex(ERROR_UNABLE_TO_CONNECT, TYPE_ERROR_STATE)}"
        )
        third = waiter.expect("start_connecting ssid=BadNet attempt=3")
        error = waiter.expect(error_frame)
        dropped = waiter.expect("clear_sta")
        reply = waiter.expect(authorized)
        await client.execute_service(
            inject,
            {
                "payload": build_rpc_frame(
                    CMD_WIFI_SETTINGS, wifi_settings_data("BadNet", "secret123")
                )
            },
        )
        await waiter.wait(third, msg="no third attempt before the error")
        await waiter.wait(error, msg="no error frame after the attempts failed")
        await waiter.wait(dropped, msg="failed credentials were not dropped")
        await waiter.wait(reply, msg="not back to AUTHORIZED after the failure")
        attempts = [line for line in waiter.lines if "ssid=BadNet attempt=" in line]
        assert len(attempts) == 3, f"expected exactly three attempts: {attempts}"
        errors = waiter.count(error_frame)

        # 5. Wi-Fi Settings for a network joined on the third attempt, the same
        # pass the cutoff is reached: expect the credentials saved, the
        # PROVISIONED state frame (0x04), the settings response and no error
        await client.execute_service(
            inject,
            {
                "payload": build_rpc_frame(
                    CMD_WIFI_SETTINGS, wifi_settings_data("LateNet", "secret123")
                )
            },
        )
        await waiter.wait_for("start_connecting ssid=LateNet attempt=3")
        await waiter.wait_for("save_wifi_sta ssid=LateNet")
        await waiter.wait_for("uart_mock", f"TX 12 bytes: {state_frame_hex(0x04)}")
        # Settings RPC response carries the formatted next_url and its footer
        next_url = b"https://example.com/?device=improv-uart"
        payload = (
            bytes([CMD_WIFI_SETTINGS, len(next_url) + 1, len(next_url)])
            + next_url
            + b"\x00"
        )
        await waiter.wait_for(
            "uart_mock",
            f"TX {len(payload)} bytes: " + ":".join(f"{b:02X}" for b in payload),
        )
        await waiter.wait_for("uart_mock", f"TX 2 bytes: {rpc_footer_hex(payload)}")
        assert waiter.count(error_frame) == errors, (
            "a join at the cutoff was reported as failed"
        )
