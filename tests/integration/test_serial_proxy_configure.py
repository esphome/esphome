"""A serial proxy client's port settings must reach the port on host.

The UART bus is backed by a pty. The pty keeps the settings the device applies,
so the test reads them back from its own end.
"""

from __future__ import annotations

import os
import pathlib
import sys
import termios

from aioesphomeapi import SerialProxyStatus
import pytest

from .log_utils import LineWaiter
from .types import APIClientConnectedFactory, RunCompiledFunction

CFLAG = 2
ISPEED = 4
OSPEED = 5


def assert_port(fd: int, speed: int, two_stop_bits: bool) -> None:
    """Check the speed and stop bits the device applied; RTS/CTS stays off on host."""
    attrs = termios.tcgetattr(fd)
    assert attrs[ISPEED] == attrs[OSPEED] == speed
    assert bool(attrs[CFLAG] & termios.CSTOPB) is two_stop_bits
    assert not attrs[CFLAG] & termios.CRTSCTS


@pytest.mark.asyncio
async def test_serial_proxy_configure(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Settings change on an open port, and get an error on one that isn't open."""
    lines = LineWaiter()
    controller_fd, device_fd = os.openpty()
    # uart's validate_port wants a two segment device path; Linux ptys live at
    # /dev/pts/N, so hand the config a /tmp symlink instead.
    pty_link = pathlib.Path(f"/tmp/serial-proxy-pty-{os.getpid()}")
    try:
        pty_link.unlink(missing_ok=True)
        pty_link.symlink_to(os.ttyname(device_fd))
        async with (
            run_compiled(
                yaml_config.replace("PTY_PATH", str(pty_link)),
                line_callback=lines.callback,
            ),
            api_client_connected() as client,
        ):

            async def configure(
                instance: int, baudrate: int, **kwargs: int | bool
            ) -> SerialProxyStatus:
                result = await client.serial_proxy_configure_await_response(
                    instance, baudrate, **kwargs
                )
                assert result is not None
                return result.status

            assert_port(device_fd, termios.B9600, two_stop_bits=False)

            await client.serial_proxy_subscribe_await_response(0)
            # A Linux pty always reports 8 data bits and no parity, so those are not checked
            # RTS/CTS stays off on host, even when a client asks for it
            assert (
                await configure(0, 57600, flow_control=True, stop_bits=2)
                == SerialProxyStatus.OK
            )
            assert_port(device_fd, termios.B57600, two_stop_bits=True)

            # And back again
            assert await configure(0, 9600) == SerialProxyStatus.OK
            assert_port(device_fd, termios.B9600, two_stop_bits=False)

            # Linux has no 250000 baud, macOS takes any number. Asking twice checks
            # that the refused settings aren't taken for the current ones.
            if sys.platform == "linux":
                for _ in range(2):
                    assert (
                        await configure(0, 250000, stop_bits=2)
                        == SerialProxyStatus.ERROR
                    )
                assert_port(device_fd, termios.B9600, two_stop_bits=False)

            # The second port doesn't exist, so even its YAML settings aren't applied
            await client.serial_proxy_subscribe_await_response(1)
            assert await configure(1, 9600) == SerialProxyStatus.ERROR

            # Only /dev/null opens but refuses its YAML settings, and the config dump says so
            line = await lines.wait_for("refused the last settings", timeout=5)
            assert lines.count("refused the last settings") == 1
            assert "/dev/null refused" in line
    finally:
        pty_link.unlink(missing_ok=True)
        os.close(controller_fd)
        os.close(device_fd)
