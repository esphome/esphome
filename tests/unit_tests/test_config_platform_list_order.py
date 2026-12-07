"""Final validation finds each platform entry by its ID, not by its list index.

A component's final validation may merge same-platform entries of a list (packages
join lists, so a package and the device file can each list the platform). The other
entries' final validation must still get their own config afterwards.
"""

from __future__ import annotations

from collections.abc import Callable
from types import SimpleNamespace
from typing import Any

import pytest

from esphome import config, loader
from esphome.const import CONF_ID, CONF_PLATFORM
from esphome.core import ID
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

BASE_CONFIG: ConfigType = {
    "esphome": {"name": "test-device"},
    "esp32": {"variant": "esp32", "framework": {"type": "esp-idf"}},
    "wifi": {"ssid": "test", "password": "test1234"},
    "api": {},
    "web_server": {},
}


def _record_final_validate(
    monkeypatch: pytest.MonkeyPatch, domain: str, platform: str
) -> list[ConfigType]:
    """Wrap a platform's final validation to record the config it is given."""
    manifest = loader.get_platform(domain, platform)
    original = manifest.final_validate_schema
    seen: list[ConfigType] = []

    def recorder(conf: ConfigType) -> None:
        seen.append(conf)
        if original is not None:
            original(conf)

    override = ComponentManifestOverride(manifest)
    override.final_validate_schema = recorder
    monkeypatch.setitem(loader._COMPONENT_CACHE, f"{platform}.{domain}", override)
    return seen


@pytest.mark.parametrize(
    ("domain", "entries", "watched", "expected_order"),
    [
        pytest.param(
            "ota",
            [
                {CONF_PLATFORM: "esphome"},
                {CONF_PLATFORM: "web_server"},
            ],
            "web_server",
            ["esphome", "web_server"],
            id="esphome_ota_first_nothing_merged",
        ),
        pytest.param(
            "ota",
            [
                {CONF_PLATFORM: "esphome"},
                {CONF_PLATFORM: "esphome", "password": "pw"},
                {CONF_PLATFORM: "web_server"},
            ],
            "web_server",
            ["esphome", "web_server"],
            id="esphome_ota_same_port",
        ),
        pytest.param(
            "ota",
            [
                {CONF_PLATFORM: "web_server"},
                {CONF_PLATFORM: "web_server"},
                {CONF_PLATFORM: "web_server"},
                {CONF_PLATFORM: "esphome"},
            ],
            "esphome",
            ["web_server", "esphome"],
            id="web_server_ota",
        ),
        pytest.param(
            "time",
            [
                {CONF_PLATFORM: "sntp", "servers": ["192.168.1.1"]},
                {CONF_PLATFORM: "sntp", "servers": ["192.168.1.2"]},
                {CONF_PLATFORM: "sntp", "servers": ["192.168.1.3"]},
                {CONF_PLATFORM: "homeassistant"},
            ],
            "homeassistant",
            ["sntp", "homeassistant"],
            id="sntp_time",
        ),
    ],
)
def test_merge_keeps_other_entries_own_config(
    setup_core: Any,
    monkeypatch: pytest.MonkeyPatch,
    domain: str,
    entries: list[ConfigType],
    watched: str,
    expected_order: list[str],
) -> None:
    """Duplicates before another platform merge in place; that platform still gets
    its own entry, however many entries the merge removed."""
    seen = _record_final_validate(monkeypatch, domain, watched)

    result = config.validate_config({**BASE_CONFIG, domain: entries}, {})

    assert not result.errors, result.errors
    assert [conf[CONF_PLATFORM] for conf in result[domain]] == expected_order
    assert [conf.get(CONF_PLATFORM) for conf in seen] == [watched]


def _final_validate_step(
    entries: list[ConfigType], validated: Any, recorder: Callable[[ConfigType], None]
) -> tuple[config.Config, config.FinalValidateValidationStep]:
    result = config.Config()
    result["thing"] = entries
    step = config.FinalValidateValidationStep(
        ["thing", 0],
        SimpleNamespace(final_validate_schema=recorder),
        SimpleNamespace(validated=validated),
    )
    return result, step


@pytest.mark.parametrize(
    "validated",
    [
        pytest.param({CONF_PLATFORM: "a"}, id="no_id"),
        pytest.param(None, id="schema_kept_nothing"),
        pytest.param(
            {CONF_PLATFORM: "a", CONF_ID: ID("other", is_declaration=False)},
            id="reference_id",
        ),
    ],
)
def test_entry_without_id_uses_its_index(validated: Any) -> None:
    seen: list[ConfigType] = []
    entry = {CONF_PLATFORM: "a"}
    result, step = _final_validate_step([entry], validated, seen.append)

    step.run(result)

    assert seen == [entry]


def test_entry_without_id_removed_raises() -> None:
    """A list shrunk under an entry with no ID is a component bug, never a silent {}."""
    seen: list[ConfigType] = []
    result, step = _final_validate_step([], {CONF_PLATFORM: "a"}, seen.append)

    with pytest.raises(IndexError, match="thing.0 has no ID"):
        step.run(result)

    assert seen == []


@pytest.mark.parametrize(
    ("entries", "error"),
    [
        pytest.param(
            [{CONF_PLATFORM: "esphome", CONF_ID: "my_ota"}, {CONF_PLATFORM: "esphome"}],
            None,
            id="manual_then_auto",
        ),
        pytest.param(
            [{CONF_PLATFORM: "esphome"}, {CONF_PLATFORM: "esphome", CONF_ID: "my_ota"}],
            None,
            id="auto_then_manual",
        ),
        pytest.param(
            [
                {CONF_PLATFORM: "esphome", CONF_ID: "my_ota"},
                {CONF_PLATFORM: "esphome"},
                {CONF_PLATFORM: "esphome", CONF_ID: "other_ota"},
            ],
            "id is inconsistent",
            id="manual_auto_manual",
        ),
    ],
)
def test_merge_keeps_manual_id(
    setup_core: Any, entries: list[ConfigType], error: str | None
) -> None:
    """A merge keeps the manual ID, so references to it still resolve and a
    second manual ID further down is still refused."""
    result = config.validate_config({**BASE_CONFIG, "ota": entries}, {})

    if error is not None:
        assert error in str(result.errors)
        return
    assert not result.errors, result.errors
    assert [conf[CONF_ID].id for conf in result["ota"]] == ["my_ota"]
