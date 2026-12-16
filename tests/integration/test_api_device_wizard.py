"""Integration test for the device wizard request and its reply."""

from __future__ import annotations

from aioesphomeapi import SwitchInfo
import pytest

from .types import APIClientConnectedFactory, RunCompiledFunction


@pytest.mark.asyncio
async def test_api_device_wizard(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """The device answers a wizard request with the configured pages."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        capabilities = await client.device_capabilities()
        assert capabilities.wizard.configured

        entities, _ = await client.list_entities_services()
        switch = next(e for e in entities if isinstance(e, SwitchInfo))

        wizard = await client.device_wizard()
        assert len(wizard.pages) == 1
        page = wizard.pages[0]
        assert page.title == "Features"
        assert page.description == "Choose which features to enable"
        assert [(e.key, e.description) for e in page.entities] == [
            (switch.key, "Enable the feature")
        ]
