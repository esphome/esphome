"""Integration test for serial_api over a mocked UART.

The fixture gives serial_api a uart_mock port and improv_serial the passthrough
UART. The test injects frames through an API action on its own TCP connection
and reads the frames uart_mock logs as TX lines.

Covered:
  1. OPEN is answered with OPEN and the protocol version
  2. A hello request in a DATA frame reaches the API server, and its response
     comes back in a DATA frame with a valid CRC
  3. An Improv request between two frames is answered while the session is open,
     also one that ends with the first byte of a frame
  4. DATA out of order, DATA with a bad CRC and a frame cut short each close
     the session with CLOSE and the bad-frame reason
  5. DATA without a session is answered with CLOSE and the no-session reason,
     also after the host's own CLOSE
"""

from __future__ import annotations

import asyncio
import re

import pytest

from .log_utils import LineWaiter
from .state_utils import require_service
from .types import APIClientConnectedFactory, RunCompiledFunction

MAGIC = b"ESPAPI"
FRAME_OPEN = 1
FRAME_DATA = 2
FRAME_CLOSE = 3
PROTOCOL_VERSION = 1
CLOSE_BAD_FRAME = 2
CLOSE_NO_SESSION = 3

# Plaintext API frames: zero, payload size, message type, payload
HELLO_REQUEST = bytes([0x00, 0x07, 0x01, 0x0A, 0x01, 0x74, 0x10, 0x01, 0x18, 0x0A])
PING_REQUEST = bytes([0x00, 0x00, 0x07])
PING_RESPONSE = bytes([0x00, 0x00, 0x08])

# improv_serial: Get Current State request, and the AUTHORIZED state it reports
IMPROV_GET_STATE = b"IMPROV" + bytes([1, 3, 2, 2, 0])
IMPROV_AUTHORIZED = b"IMPROV" + bytes([1, 1, 1, 2])
# The same request with one data byte chosen so that the checksum is "E", the first byte of MAGIC
IMPROV_GET_STATE_E = b"IMPROV" + bytes([1, 3, 3, 2, 1, 94])


def crc16(data: bytes) -> int:
    """CRC-16/MODBUS."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc


def frame(frame_type: int, argument: int, payload: bytes = b"") -> bytes:
    body = bytes([frame_type, argument]) + len(payload).to_bytes(2, "little") + payload
    return MAGIC + body + crc16(body).to_bytes(2, "little")


def with_checksum(data: bytes) -> bytes:
    return data + bytes([sum(data) & 0xFF])


def to_hex(data: bytes) -> str:
    """Colon separated uppercase hex as logged by format_hex_pretty."""
    return ":".join(f"{b:02X}" for b in data)


def tx_line(data: bytes) -> str:
    return f"TX {len(data)} bytes: {to_hex(data)}"


@pytest.mark.asyncio
async def test_serial_api(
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
        inject_service = require_service(services, "uart_inject")

        async def inject(data: bytes) -> None:
            await client.execute_service(inject_service, {"payload": list(data)})

        async def open_session() -> None:
            opened = waiter.expect(tx_line(frame(FRAME_OPEN, PROTOCOL_VERSION)))
            await inject(frame(FRAME_OPEN, PROTOCOL_VERSION))
            await waiter.wait(opened, msg="no OPEN reply")

        bad_frame = tx_line(frame(FRAME_CLOSE, CLOSE_BAD_FRAME))
        no_session = tx_line(frame(FRAME_CLOSE, CLOSE_NO_SESSION))

        # 1. and 2. The hello response comes back as the device's first DATA frame
        await open_session()
        data_frame = waiter.expect(
            re.compile(rf"TX \d+ bytes: ({to_hex(MAGIC)}:02:00:[0-9A-F:]+)")
        )
        await inject(frame(FRAME_DATA, 0, HELLO_REQUEST))
        match = await waiter.wait(data_frame, msg="no DATA frame with the response")
        reply = bytes.fromhex(match.group(1).replace(":", ""))
        length = int.from_bytes(reply[8:10], "little")
        assert len(reply) == 12 + length
        assert crc16(reply[6:-2]) == int.from_bytes(reply[-2:], "little")
        payload = reply[10:-2]
        # Hello response (message type 2) that ends with the device name (field 4)
        assert payload[0] == 0x00 and payload[2] == 0x02
        assert payload.endswith(b"\x22\x02sa")

        # 3. An Improv frame, then garbage, then the next DATA frame in one write
        improv = waiter.expect(tx_line(with_checksum(IMPROV_AUTHORIZED) + b"\n"))
        pong = waiter.expect(tx_line(frame(FRAME_DATA, 1, PING_RESPONSE)))
        await inject(
            with_checksum(IMPROV_GET_STATE)
            + b"\nESPx"
            + frame(FRAME_DATA, 1, PING_REQUEST)
        )
        await waiter.wait(improv, msg="no Improv reply during a session")
        await waiter.wait(pong, msg="no ping response after an Improv frame")

        # 3. A last byte that could start a frame is not held past improv_serial's timeout
        assert with_checksum(IMPROV_GET_STATE_E)[-1:] == MAGIC[:1]
        improv = waiter.expect(tx_line(with_checksum(IMPROV_AUTHORIZED) + b"\n"))
        await inject(with_checksum(IMPROV_GET_STATE_E))
        await waiter.wait(improv, msg="no Improv reply to a request ending in E")

        # 4. A repeated sequence number closes the session
        closed = waiter.expect(bad_frame)
        await inject(frame(FRAME_DATA, 1, PING_REQUEST))
        await waiter.wait(closed, msg="no CLOSE for DATA out of order")

        # 5. No session is left
        closed = waiter.expect(no_session)
        await inject(frame(FRAME_DATA, 2, PING_REQUEST))
        await waiter.wait(closed, msg="no CLOSE for DATA without a session")

        # 4. A bad CRC closes the session
        await open_session()
        damaged = bytearray(frame(FRAME_DATA, 0, HELLO_REQUEST))
        damaged[12] ^= 0xFF
        closed = waiter.expect(bad_frame)
        await inject(bytes(damaged))
        await waiter.wait(closed, msg="no CLOSE for a bad CRC")

        # 4. A frame cut short closes the session once the frame timeout passes
        await open_session()
        closed = waiter.expect(bad_frame)
        await inject(frame(FRAME_DATA, 0, HELLO_REQUEST)[:14])
        await waiter.wait(closed, msg="no CLOSE for a frame cut short")

        # 5. The host's CLOSE gets no answer, and DATA after it has no session
        await open_session()
        await inject(frame(FRAME_CLOSE, 0))
        await asyncio.sleep(0.2)
        closed = waiter.expect(no_session)
        await inject(frame(FRAME_DATA, 0, PING_REQUEST))
        await waiter.wait(closed, msg="no CLOSE for DATA after the host closed")
        assert waiter.count(tx_line(frame(FRAME_CLOSE, 0))) == 0
