"""A serial proxy on host tells clients which of its ports are there.

Clients leave out a port that reports a USB source without the connected flag. The
USB details come from sysfs, which a test cannot provide; the uart unit tests cover them.
"""

from __future__ import annotations

import asyncio
from collections.abc import AsyncIterator, Callable
import contextlib
import os
import pathlib
import sys

from aioesphomeapi import APIClient, SerialProxyIdentity, SerialProxyIdentitySource
import pytest

from .types import APIClientConnectedFactory, RunCompiledFunction


async def _read_identities(client: APIClient) -> dict[int, SerialProxyIdentity]:
    """Return what a newly subscribed client is told about both ports."""
    identities: dict[int, SerialProxyIdentity] = {}
    complete = asyncio.Event()

    def on_identity(identity: SerialProxyIdentity) -> None:
        identities[identity.instance] = identity
        if len(identities) == 2:
            complete.set()

    client.subscribe_serial_proxy_identity(on_identity)
    await asyncio.wait_for(complete.wait(), timeout=5)
    return identities


@contextlib.asynccontextmanager
async def _run_with_pty(
    yaml_config: str, run_compiled: RunCompiledFunction
) -> AsyncIterator[Callable[[], None]]:
    """Run the proxy with its open port on a new pty; yield a function that hangs it up."""
    controller_fd, device_fd = os.openpty()
    controller_fds = [controller_fd]
    # uart's validate_port wants a two segment device path; Linux ptys live at
    # /dev/pts/N, so hand the config a /tmp symlink instead.
    pty_link = pathlib.Path(f"/tmp/serial-proxy-identity-{os.getpid()}")
    pty_link.symlink_to(os.ttyname(device_fd))

    def hang_up() -> None:
        # Closing the controller hangs up the pty, as unplugging does to a USB port.
        os.close(controller_fds.pop())

    try:
        async with run_compiled(yaml_config.replace("PTY_PATH", str(pty_link))):
            yield hang_up
    finally:
        pty_link.unlink()
        for fd in controller_fds:
            os.close(fd)
        os.close(device_fd)


@pytest.mark.asyncio
async def test_serial_proxy_host_identity(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A missing port is an empty USB port; an open non-USB port has no identity."""
    async with (
        _run_with_pty(yaml_config, run_compiled),
        api_client_connected() as client,
    ):
        identities = await _read_identities(client)
    assert identities[0].source == SerialProxyIdentitySource.NONE
    assert identities[0].flags == 0
    assert identities[1].source == SerialProxyIdentitySource.USB
    assert identities[1].flags == 0


@pytest.mark.skipif(
    sys.platform != "linux", reason="macOS keeps answering for a hung-up pty"
)
@pytest.mark.asyncio
async def test_serial_proxy_host_identity_removed_port(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A port whose device went away is an empty USB port."""
    async with _run_with_pty(yaml_config, run_compiled) as hang_up:
        hang_up()
        async with api_client_connected() as client:
            identities = await _read_identities(client)
    assert identities[0].source == SerialProxyIdentitySource.USB
    assert identities[0].flags == 0
