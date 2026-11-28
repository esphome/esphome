"""The speaker media player offers TLS 1.3 for media and TTS from Home Assistant."""

from collections.abc import Callable
from pathlib import Path

from esphome.components.esp32 import KEY_ESP32, KEY_SDKCONFIG_OPTIONS
from esphome.core import CORE


def test_speaker_media_player_offers_tls13(
    generate_main: Callable[[str | Path], str],
) -> None:
    generate_main("tests/component_tests/speaker/test_speaker_media_player_tls13.yaml")

    options = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert options["CONFIG_MBEDTLS_SSL_PROTO_TLS1_3"] is True
    assert options["CONFIG_MBEDTLS_SSL_KEEP_PEER_CERTIFICATE"] is True
