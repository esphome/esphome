"""A serial proxy on host tells clients which of its ports are there.

Clients leave out a port that reports a USB source without the connected flag. The
USB details come from sysfs, which a test cannot provide; the uart unit tests cover them.
"""

from __future__ import annotations

import asyncio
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


@pytest.mark.asyncio
async def test_serial_proxy_host_identity(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """A missing or removed port is an empty USB port; an open non-USB port has no identity."""
    controller_fd, device_fd = os.openpty()
    # uart's validate_port wants a two segment device path; Linux ptys live at
    # /dev/pts/N, so hand the config a /tmp symlink instead.
    pty_link = pathlib.Path(f"/tmp/serial-proxy-identity-{os.getpid()}")
    pty_link.symlink_to(os.ttyname(device_fd))
    try:
        async with run_compiled(yaml_config.replace("PTY_PATH", str(pty_link))):
            async with api_client_connected() as client:
                identities = await _read_identities(client)
            assert identities[0].source == SerialProxyIdentitySource.NONE
            assert identities[0].flags == 0
            assert identities[1].source == SerialProxyIdentitySource.USB
            assert identities[1].flags == 0

            # Closing the controller hangs up the pty, as unplugging does to a USB port.
            # macOS keeps answering for the pty, so only Linux can show this.
            if sys.platform == "linux":
                os.close(controller_fd)
                controller_fd = -1
                async with api_client_connected() as client:
                    identities = await _read_identities(client)
                assert identities[0].source == SerialProxyIdentitySource.USB
                assert identities[0].flags == 0
    finally:
        pty_link.unlink()
        if controller_fd != -1:
            os.close(controller_fd)
        os.close(device_fd)
