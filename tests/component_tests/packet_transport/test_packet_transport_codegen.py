"""Tests for the packet_transport component codegen."""

from collections.abc import Callable
import hashlib
from pathlib import Path
import re

import pytest

# sha256("their key goes here") as little endian uint32 words, as older firmware read its byte key
THEIR_KEY_WORDS = [
    2093142212,
    2159142153,
    2557866194,
    3453409919,
    425258197,
    4166035804,
    255837879,
    320812386,
]


@pytest.fixture
def main_cpp(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> str:
    return generate_main(component_config_path("packet_transport_providers.yaml"))


def _capacity(main_cpp: str, setter: str) -> int:
    match = re.search(rf"transport_udp->{setter}\(std::span<.*?, (\d+)\)\);", main_cpp)
    assert match is not None, setter
    return int(match.group(1))


def _key_array(main_cpp: str, call: str) -> str:
    """The name of the key array passed to *call*, given up to the key argument."""
    match = re.search(rf"transport_udp->{re.escape(call)}(\w+)\);", main_cpp)
    assert match is not None, call
    return match.group(1)


def _key_words(main_cpp: str, call: str) -> list[int]:
    name = _key_array(main_cpp, call)
    match = re.search(
        rf"static constexpr uint32_t {name}\[\] PROGMEM = \{{([^}}]*)\}};", main_cpp
    )
    assert match is not None, name
    return [int(word.strip().removesuffix("UL")) for word in match.group(1).split(",")]


def _legacy_key_words(key: str) -> list[int]:
    digest = hashlib.sha256(key.encode()).digest()
    return [int.from_bytes(digest[i : i + 4], "little") for i in range(0, 32, 4)]


def test_storage_is_sized_from_the_config(main_cpp: str) -> None:
    """Providers are counted once each, remote entities per type; status sensors take no remote slot."""
    assert _capacity(main_cpp, "set_provider_storage") == 2
    assert _capacity(main_cpp, "set_remote_sensor_storage") == 2
    assert _capacity(main_cpp, "set_remote_binary_sensor_storage") == 3


@pytest.mark.parametrize(
    ("setter", "registrations"),
    [
        (
            "set_provider_storage",
            ("add_provider(", "set_provider_encryption(", "add_remote_sensor("),
        ),
        ("set_remote_sensor_storage", ("add_remote_sensor(",)),
        ("set_remote_binary_sensor_storage", ("add_remote_binary_sensor(",)),
    ],
)
def test_storage_is_set_before_registrations(
    main_cpp: str, setter: str, registrations: tuple[str, ...]
) -> None:
    storage = main_cpp.index(f"transport_udp->{setter}(")
    for registration in registrations:
        assert storage < main_cpp.index(f"transport_udp->{registration}"), registration


@pytest.mark.parametrize(
    ("call", "key"),
    [
        ('set_provider_encryption("shared-device", ', "their key goes here"),
        ("set_encryption_key(", "our key goes here"),
    ],
)
def test_key_words_match_the_legacy_byte_key(
    main_cpp: str, call: str, key: str
) -> None:
    """Firmware built before and after the change must keep talking to each other."""
    assert _key_words(main_cpp, call) == _legacy_key_words(key)


def test_known_key_words(main_cpp: str) -> None:
    assert (
        _key_words(main_cpp, 'set_provider_encryption("shared-device", ')
        == THEIR_KEY_WORDS
    )


def test_same_key_shares_one_array(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("packet_transport_shared_key.yaml"))
    own = _key_array(main_cpp, "set_encryption_key(")
    first = _key_array(main_cpp, 'set_provider_encryption("first-device", ')
    second = _key_array(main_cpp, 'set_provider_encryption("second-device", ')
    third = _key_array(main_cpp, 'set_provider_encryption("third-device", ')
    assert own == first == second
    assert third != own
    assert main_cpp.count("static constexpr uint32_t packet_transport_key") == 2
    assert _key_words(main_cpp, "set_encryption_key(") == _legacy_key_words("one key")
    assert _key_words(
        main_cpp, 'set_provider_encryption("third-device", '
    ) == _legacy_key_words("another key")
