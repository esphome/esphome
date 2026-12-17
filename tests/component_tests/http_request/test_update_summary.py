"""Update defines: notes kept for MQTT, the web server and on_update_available, client checks with api, plaintext with open OTA."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components.http_request.update import FILTER_SOURCE_FILES
from esphome.core import CORE


@pytest.mark.parametrize(
    ("config", "summary", "client_check", "plaintext"),
    [
        ("update_base.yaml", False, False, False),
        # No client can be a checker on a plaintext api without an open OTA, so the feature is left out
        ("update_api.yaml", False, False, False),
        ("update_api_encrypted.yaml", False, True, False),
        ("update_api_open_ota.yaml", False, True, True),
        ("update_api_ota_password.yaml", False, False, False),
        ("update_api_encrypted_open_ota.yaml", False, True, False),
        ("update_api_ota_encryption.yaml", False, False, False),
        # The client's download would not enforce the device's own CA
        ("update_api_custom_ca.yaml", False, False, False),
        ("update_mqtt.yaml", True, False, False),
        ("update_web_server.yaml", True, False, False),
        # captive_portal loads the ota.web_server platform but not the web UI
        ("update_captive_portal.yaml", False, True, False),
        ("update_automation.yaml", True, False, False),
    ],
)
def test_update_defines(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    config: str,
    summary: bool,
    client_check: bool,
    plaintext: bool,
) -> None:
    generate_main(component_config_path(config))
    names = {define.name for define in CORE.defines}
    assert ("USE_UPDATE_SUMMARY" in names) is summary
    assert ("USE_UPDATE_CLIENT_CHECK" in names) is client_check
    # The client check source is compiled only with the feature
    assert (
        "http_request_update_client_check.cpp" in FILTER_SOURCE_FILES()
    ) is not client_check
    # A plaintext checker only where an OTA without a password already accepts any firmware
    assert ("USE_UPDATE_CLIENT_CHECK_PLAINTEXT" in names) is plaintext
