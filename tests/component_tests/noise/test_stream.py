"""Tests for the noise stream helpers: the link key schema, the checks and codegen."""

from __future__ import annotations

from typing import Any
from unittest.mock import patch

import pytest

from esphome import config_validation as cv
from esphome.automation import ACTION_REGISTRY
import esphome.codegen as cg
from esphome.components import noise
from esphome.const import (
    CONF_API,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_ID,
    CONF_KEY,
    CONF_ON_BOOT,
    CONF_OTA,
    CONF_PLATFORM,
    CONF_PRIORITY,
    CONF_SETUP_PRIORITY,
    CONF_THEN,
    PlatformFramework,
)
from esphome.core import CORE, ID
from esphome.helpers import fnv1_hash
from esphome.types import ConfigType
from tests.component_tests.types import SetCoreConfigCallable

LINK_KEY = "MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY="
OTHER_KEY = "ZmVkY2JhOTg3NjU0MzIxMGZlZGNiYTk4NzY1NDMyMTA="
ZERO_KEY = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="

check = noise.final_validate_stream_key("my_link")


def _check(
    set_core_config: SetCoreConfigCallable,
    link: ConfigType,
    full_config: dict[str, Any] | None = None,
) -> ConfigType:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full_config or {})
    return check(link)


def _link(key: str) -> ConfigType:
    return {CONF_ID: ID("link"), CONF_ENCRYPTION: {CONF_KEY: key}}


def test_the_link_key_is_accepted() -> None:
    assert noise.STREAM_ENCRYPTION_SCHEMA({CONF_KEY: LINK_KEY})[CONF_KEY] == LINK_KEY


def test_the_link_key_may_be_left_out() -> None:
    # It is then set at runtime
    assert noise.STREAM_ENCRYPTION_SCHEMA(None) == {}
    assert noise.STREAM_ENCRYPTION_SCHEMA({}) == {}
    # The block itself stays a block
    with pytest.raises(cv.Invalid, match="expected a dictionary"):
        noise.STREAM_ENCRYPTION_SCHEMA(False)


@pytest.mark.parametrize(
    ("config", "message"),
    [
        # The key may be left out, so the error suggests it
        (
            {CONF_KEY: ZERO_KEY},
            "all-zeros key is reserved and provides no protection; omit the key",
        ),
        ({CONF_KEY: "not base64!"}, "Invalid key format"),
    ],
    ids=["all-zeros", "not-base64"],
)
def test_a_bad_link_key_is_rejected(config: ConfigType, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        noise.STREAM_ENCRYPTION_SCHEMA(config)


def test_only_an_encrypted_entry_loads_noise() -> None:
    auto_load = noise.stream_auto_load("my_link", ["socket"])
    CORE.raw_config = {"my_link": [{CONF_ID: "plain"}]}
    assert auto_load() == ["socket"]
    # A single entry is not a list before validation
    CORE.raw_config = {"my_link": {CONF_ENCRYPTION: {CONF_KEY: LINK_KEY}}}
    assert auto_load() == ["socket", "noise"]
    # A bare block, whose key is set at runtime
    CORE.raw_config = {"my_link": [{CONF_ID: "runtime", CONF_ENCRYPTION: None}]}
    assert auto_load() == ["socket", "noise"]
    # Tooling asks without a config
    CORE.raw_config = None
    assert auto_load() == ["socket", "noise"]


def _ota(key: str) -> list[ConfigType]:
    return [{CONF_PLATFORM: CONF_ESPHOME, CONF_ENCRYPTION: {CONF_KEY: key}}]


@pytest.mark.parametrize(
    ("link", "full_config"),
    [
        ({CONF_ID: ID("link")}, {CONF_API: {CONF_ENCRYPTION: {CONF_KEY: LINK_KEY}}}),
        (
            _link(LINK_KEY),
            {
                CONF_API: {CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}},
                CONF_OTA: _ota(OTHER_KEY),
            },
        ),
        # A key provisioned at runtime cannot be compared
        (_link(LINK_KEY), {CONF_API: {CONF_ENCRYPTION: {}}}),
    ],
    ids=["no-encryption", "different-keys", "runtime-api-key"],
)
def test_the_link_key_check_accepts(
    set_core_config: SetCoreConfigCallable, link: ConfigType, full_config: ConfigType
) -> None:
    _check(set_core_config, link, full_config)


@pytest.mark.parametrize(
    ("full_config", "owner"),
    [
        ({CONF_API: {CONF_ENCRYPTION: {CONF_KEY: LINK_KEY}}}, CONF_API),
        ({CONF_OTA: _ota(LINK_KEY)}, CONF_OTA),
    ],
    ids=["api", "ota"],
)
def test_the_link_key_check_rejects_a_shared_key(
    set_core_config: SetCoreConfigCallable, full_config: ConfigType, owner: str
) -> None:
    with pytest.raises(
        cv.Invalid,
        match=rf"'my_link' encryption key must differ from the '{owner}' encryption "
        r"key; the peer device holds this key",
    ) as err:
        _check(set_core_config, _link(LINK_KEY), full_config)
    assert err.value.path == [CONF_ENCRYPTION, CONF_KEY]


@pytest.mark.parametrize(
    ("initiator", "spare"), [(True, False), (False, True)], ids=["client", "server"]
)
def test_new_stream_compiles_the_stream(
    set_core_config: SetCoreConfigCallable, initiator: bool, spare: bool
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    # The stream source compiles only on request
    assert noise.FILTER_SOURCE_FILES() == ["noise_stream.cpp"]
    stream = noise.new_stream(
        ID("link", is_declaration=True), LINK_KEY, initiator, "my_link"
    )
    assert noise.FILTER_SOURCE_FILES() == []
    defines = {define.name for define in CORE.defines}
    assert "USE_NOISE_STREAM" in defines
    assert ("USE_NOISE_SPARE_EPHEMERAL" in defines) is spare
    assert ("USE_NOISE_STREAM_INITIATOR" in defines) is initiator
    assert ("USE_NOISE_STREAM_RESPONDER" in defines) is not initiator
    assert str(stream) == "link_noise"


def _set_key_action(entry_id: str, priority: float = 100.0) -> ConfigType:
    # The action as it sits in a validated config, deep inside an automation
    action = {"my_link.set_encryption_key": {CONF_ID: ID(entry_id), CONF_KEY: LINK_KEY}}
    boot = {CONF_PRIORITY: priority, CONF_THEN: [action]}
    return {CONF_ESPHOME: {CONF_ON_BOOT: [boot]}}


def test_the_set_key_action_needs_a_runtime_key(
    set_core_config: SetCoreConfigCallable,
) -> None:
    runtime = {CONF_ID: ID("link"), CONF_ENCRYPTION: {}}
    assert _check(set_core_config, runtime, _set_key_action("link")) == runtime
    for entry in ({CONF_ID: ID("link")}, _link(LINK_KEY)):
        with pytest.raises(
            cv.Invalid,
            match=r"'my_link.set_encryption_key' needs 'encryption:' without a 'key' "
            r"on 'link'",
        ):
            _check(set_core_config, entry, _set_key_action("link"))
    # An action on another entry is that entry's business
    _check(set_core_config, _link(LINK_KEY), _set_key_action("other"))


def test_the_set_key_action_checks_its_key() -> None:
    with patch.dict(ACTION_REGISTRY):
        noise.register_set_key_action("my_link", cg.esphome_ns.class_("MyLink"))
        schema = ACTION_REGISTRY["my_link.set_encryption_key"].schema
    with pytest.raises(cv.Invalid, match="all-zeros key is reserved") as err:
        schema({CONF_ID: "link", CONF_KEY: ZERO_KEY})
    # The action needs its key, so the yaml advice to omit it does not apply
    assert "omit" not in str(err.value)
    assert "openssl rand -base64 32" in str(err.value)
    # A lambda is checked on the device
    conf = schema({CONF_ID: "link", CONF_KEY: cv.Lambda("return key;")})
    assert isinstance(conf[CONF_KEY], cv.Lambda)


def test_an_on_boot_action_runs_after_the_key_is_loaded(
    set_core_config: SetCoreConfigCallable,
) -> None:
    runtime = {CONF_ID: ID("link"), CONF_ENCRYPTION: {}}
    with pytest.raises(
        cv.Invalid,
        match=r"'my_link.set_encryption_key' in 'on_boot' needs a 'priority' below 200",
    ):
        _check(set_core_config, runtime, _set_key_action("link", 600.0))
    assert _check(set_core_config, runtime, _set_key_action("link", 100.0)) == runtime


def test_an_on_boot_action_runs_after_a_setup_priority_from_yaml(
    set_core_config: SetCoreConfigCallable,
) -> None:
    # setup_priority: 100 loads the key at 100 instead of 200
    runtime = {CONF_ID: ID("link"), CONF_ENCRYPTION: {}, CONF_SETUP_PRIORITY: 100.0}
    # 150 is below 200, but runs before the key is loaded at 100
    with pytest.raises(
        cv.Invalid, match=r"needs a 'priority' below 100, the setup priority of 'link'"
    ):
        _check(set_core_config, runtime, _set_key_action("link", 150.0))
    # 50 runs after the key is loaded
    assert _check(set_core_config, runtime, _set_key_action("link", 50.0)) == runtime


def test_an_api_action_without_api_encryption_warns(
    set_core_config: SetCoreConfigCallable, caplog: pytest.LogCaptureFixture
) -> None:
    runtime = {CONF_ID: ID("link"), CONF_ENCRYPTION: {}}
    action = {"my_link.set_encryption_key": {CONF_ID: ID("link"), CONF_KEY: LINK_KEY}}
    api_action = {"actions": [{"then": [action]}]}
    _check(set_core_config, runtime, {CONF_API: api_action})
    assert "crosses the network in plain text" in caplog.text
    # An api with encryption, provisioned or not, and an action outside the api do not warn
    caplog.clear()
    _check(set_core_config, runtime, {CONF_API: {**api_action, CONF_ENCRYPTION: {}}})
    _check(set_core_config, runtime, {**_set_key_action("link"), CONF_API: {}})
    assert "plain text" not in caplog.text


API_ID = ID("api_server", is_declaration=True)


@pytest.mark.parametrize(
    ("device", "api_context", "ota_key"),
    [
        ({}, False, False),
        (
            {
                CONF_API: {CONF_ID: API_ID, CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}},
                CONF_OTA: _ota(LINK_KEY),
            },
            True,
            True,
        ),
        # A bare block takes the api key, which the api context already covers
        (
            {
                CONF_API: {CONF_ID: API_ID, CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}},
                CONF_OTA: [{CONF_PLATFORM: CONF_ESPHOME, CONF_ENCRYPTION: {}}],
            },
            True,
            False,
        ),
    ],
    ids=["alone", "api-and-ota-keys", "ota-takes-the-api-key"],
)
def test_new_stream_without_a_key_takes_it_at_runtime(
    set_core_config: SetCoreConfigCallable,
    device: ConfigType,
    api_context: bool,
    ota_key: bool,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    stream = noise.new_stream(ID("link", is_declaration=True), None, True, "my_link")
    defines = {define.name for define in CORE.defines}
    assert {"USE_NOISE_STREAM", "USE_NOISE_STREAM_RUNTIME_KEY"} <= defines
    assert str(stream) == "link_noise"
    # The preference hash is per entry
    key_hash = fnv1_hash("noise_stream_key:link")
    assert f'noise::NoiseStream("my_link", {key_hash}UL, true)' in CORE.cpp_main_section
    # The keys of this device that the runtime key must differ from
    CORE.config = device
    CORE.register_variable(API_ID, cg.MockObj("api_server", "->"))
    CORE.flush_tasks()
    assert ("link_noise->set_api_context(" in CORE.cpp_main_section) is api_context
    assert ("link_noise->set_ota_key(" in CORE.cpp_main_section) is ota_key


def test_a_key_in_yaml_compiles_no_runtime_key(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    noise.new_stream(ID("link", is_declaration=True), LINK_KEY, True, "my_link")
    defines = {define.name for define in CORE.defines}
    assert "USE_NOISE_STREAM_RUNTIME_KEY" not in defines


def test_new_stream_avoids_an_id_of_the_config(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP32_IDF)
    # A user's id that equals the stream's default name
    CORE.config = {"globals": [{CONF_ID: ID("link_noise")}]}
    stream = noise.new_stream(
        ID("link", is_declaration=True), LINK_KEY, True, "my_link"
    )
    assert str(stream) != "link_noise"
    assert str(stream).startswith("link_noise")
