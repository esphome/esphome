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

from .types import APIClientConnectedFactory, RunCompiledFunction

CFLAG = 2
ISPEED = 4
OSPEED = 5


@pytest.mark.asyncio
async def test_serial_proxy_configure(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Settings change on an open port, and get an error on one that isn't open."""
    controller_fd, device_fd = os.openpty()
    # uart's validate_port wants a two segment device path; Linux ptys live at
    # /dev/pts/N, so hand the config a /tmp symlink instead.
    pty_link = pathlib.Path(f"/tmp/serial-proxy-pty-{os.getpid()}")
    try:
        pty_link.unlink(missing_ok=True)
        pty_link.symlink_to(os.ttyname(device_fd))
        async with (
            run_compiled(yaml_config.replace("PTY_PATH", str(pty_link))),
            api_client_connected() as client,
        ):
            attrs = termios.tcgetattr(device_fd)
            assert attrs[ISPEED] == attrs[OSPEED] == termios.B9600
            assert not attrs[CFLAG] & (termios.CSTOPB | termios.CRTSCTS)

            await client.serial_proxy_subscribe_await_response(0)
            # A Linux pty always reports 8 data bits and no parity, so those are not checked
            result = await client.serial_proxy_configure_await_response(
                0, 57600, flow_control=True, stop_bits=2
            )
            assert result is not None
            assert result.status == SerialProxyStatus.OK
            attrs = termios.tcgetattr(device_fd)
            assert attrs[ISPEED] == attrs[OSPEED] == termios.B57600
            assert attrs[CFLAG] & termios.CSTOPB
            assert attrs[CFLAG] & termios.CRTSCTS

            # And back again
            result = await client.serial_proxy_configure_await_response(0, 9600)
            assert result is not None
            assert result.status == SerialProxyStatus.OK
            attrs = termios.tcgetattr(device_fd)
            assert attrs[ISPEED] == attrs[OSPEED] == termios.B9600
            assert not attrs[CFLAG] & (termios.CSTOPB | termios.CRTSCTS)

            # Linux has no 250000 baud, macOS takes any number. Asking twice checks
            # that the refused settings aren't taken for the current ones.
            if sys.platform == "linux":
                for _ in range(2):
                    result = await client.serial_proxy_configure_await_response(
                        0, 250000, stop_bits=2
                    )
                    assert result is not None
                    assert result.status == SerialProxyStatus.ERROR
                attrs = termios.tcgetattr(device_fd)
                assert attrs[ISPEED] == attrs[OSPEED] == termios.B9600
                assert not attrs[CFLAG] & termios.CSTOPB

            # The second port doesn't exist, so even its YAML settings aren't applied
            await client.serial_proxy_subscribe_await_response(1)
            result = await client.serial_proxy_configure_await_response(1, 9600)
            assert result is not None
            assert result.status == SerialProxyStatus.ERROR
    finally:
        pty_link.unlink(missing_ok=True)
        os.close(controller_fd)
        os.close(device_fd)
