"""Tests for the esphome OTA platform final_validate logic."""

from __future__ import annotations

from collections.abc import Callable
import logging
from typing import Any

import pytest

from esphome import config_validation as cv
from esphome.components.esphome.ota import (
    AUTO_LOAD,
    CONF_ALLOW_PARTITION_ACCESS,
    CONFIG_SCHEMA,
    FILTER_SOURCE_FILES,
    _encryption_schema,
    _validate_no_password_with_encryption,
    ota_esphome_final_validate,
)
from esphome.components.noise import encryption_schema, static_encryption_key
from esphome.components.nrf52.const import BOOTLOADER_ADAFRUIT_NRF52_NO_SD
from esphome.components.zephyr.const import KEY_BOOTLOADER, KEY_ZEPHYR
from esphome.const import (
    CONF_API,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_ID,
    CONF_KEY,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_VERSION,
    KEY_CORE,
    KEY_TARGET_PLATFORM,
    PlatformFramework,
)
from esphome.core import CORE, ID
from esphome.espota2 import CONF_ALLOW_PLAINTEXT_UPLOAD, CONF_OLD_KEY
import esphome.final_validate as fv
from tests.component_tests.types import SetCoreConfigCallable


def _make_ota_config(port: int = 3232, **kwargs: Any) -> dict[str, Any]:
    config: dict[str, Any] = {
        CONF_PLATFORM: CONF_ESPHOME,
        CONF_ID: ID(f"ota_esphome_{port}", is_manual=False),
        CONF_VERSION: 2,
        CONF_PORT: port,
    }
    config.update(kwargs)
    return config


def test_single_esphome_ota_instance_accepted() -> None:
    """A single ESPHome OTA config passes final_validate untouched."""
    full_conf = {CONF_OTA: [_make_ota_config(port=3232)]}
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert len(updated[CONF_OTA]) == 1
        assert updated[CONF_OTA][0][CONF_PORT] == 3232
    finally:
        fv.full_config.reset(token)


def test_same_port_configs_merge(caplog: pytest.LogCaptureFixture) -> None:
    """Two ESPHome OTA configs on the same port merge into one instance."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_PASSWORD: "pw"}),
            _make_ota_config(port=3232),
        ]
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert len(updated[CONF_OTA]) == 1
        assert updated[CONF_OTA][0][CONF_PORT] == 3232
        assert any("Found and merged" in record.message for record in caplog.records), (
            "Expected merge warning not found in log"
        )
    finally:
        fv.full_config.reset(token)


def test_multiple_ports_rejected() -> None:
    """Two ESPHome OTA configs on different ports raise cv.Invalid."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232),
            _make_ota_config(port=3233),
        ]
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(
            cv.Invalid,
            match=r"Only a single port is supported for 'ota' 'platform: esphome'",
        ):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize(
    ("second", "match"),
    [
        pytest.param({CONF_VERSION: 1}, "version is inconsistent", id="version"),
        pytest.param(
            {CONF_ID: ID("ota_b", is_manual=True)}, "id is inconsistent", id="id"
        ),
        pytest.param(
            {CONF_PASSWORD: "other"}, "password is inconsistent", id="password"
        ),
    ],
)
def test_same_port_conflict_rejected(second: dict[str, Any], match: str) -> None:
    """Same-port configs that disagree are refused instead of merged."""
    first = _make_ota_config(
        port=3232,
        **{CONF_ID: ID("ota_a", is_manual=True), CONF_PASSWORD: "pw"},
    )
    full_conf = {CONF_OTA: [first, _make_ota_config(port=3232, **second)]}
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match=match):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_partition_access_rejected_off_esp32(
    set_core_config: SetCoreConfigCallable,
) -> None:
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    full_conf = {
        CONF_OTA: [_make_ota_config(port=8266, **{CONF_ALLOW_PARTITION_ACCESS: True})]
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="only supported on the esp32"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_non_esphome_ota_unaffected() -> None:
    """Non-esphome OTA platforms are not subject to the single-instance rule."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
            {CONF_PLATFORM: "http_request", CONF_ID: ID("ota_hr", is_manual=False)},
        ]
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert len(updated[CONF_OTA]) == 3
    finally:
        fv.full_config.reset(token)


API_KEY = "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8="
OTHER_KEY = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA="


def test_encryption_key_inherited_from_api() -> None:
    """A bare encryption block resolves to the api encryption key."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_ENCRYPTION: {}})],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == API_KEY
    finally:
        fv.full_config.reset(token)


def test_encryption_explicit_key_matching_api_accepted() -> None:
    """An explicit ota key equal to the api key validates."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: API_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == API_KEY
    finally:
        fv.full_config.reset(token)


def test_encryption_key_differing_from_api_rejected() -> None:
    """There is one key per device; an ota key differing from the api key raises."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="must match the 'api' encryption key"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_encryption_explicit_key_without_api_encryption_accepted() -> None:
    """An explicit ota key with a plaintext api has nothing to match; it stands."""
    full_conf = {
        CONF_API: {},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == OTHER_KEY
    finally:
        fv.full_config.reset(token)


def test_encryption_without_any_key_rejected() -> None:
    """A bare encryption block with no api key to inherit raises."""
    full_conf = {
        CONF_API: {},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_ENCRYPTION: {}})],
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="no 'api' encryption key to inherit"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_encryption_schema_allow_plaintext_upload() -> None:
    """The opt in is an ota only option with no default, so a merged block
    that does not mention it cannot clear it; the shared api schema does not
    know it."""
    assert _encryption_schema(None) == {}
    assert _encryption_schema({CONF_ALLOW_PLAINTEXT_UPLOAD: True}) == {
        CONF_ALLOW_PLAINTEXT_UPLOAD: True
    }
    assert _encryption_schema({CONF_KEY: API_KEY}) == {CONF_KEY: API_KEY}
    with pytest.raises(cv.Invalid):
        _encryption_schema(False)
    with pytest.raises(cv.Invalid):
        encryption_schema({CONF_ALLOW_PLAINTEXT_UPLOAD: True})


def test_encryption_old_key_schema() -> None:
    """old_key is validated like key and is an ota only option."""
    conf = _encryption_schema({CONF_KEY: API_KEY, CONF_OLD_KEY: OTHER_KEY})
    assert conf[CONF_OLD_KEY] == OTHER_KEY
    with pytest.raises(cv.Invalid, match="base64"):
        _encryption_schema({CONF_OLD_KEY: "short"})
    with pytest.raises(cv.Invalid):
        encryption_schema({CONF_OLD_KEY: OTHER_KEY})


def test_encryption_old_key_keeps_inherited_key() -> None:
    """A bare block with old_key inherits the api key as the current one."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_OLD_KEY: OTHER_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == API_KEY
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_OLD_KEY] == OTHER_KEY
    finally:
        fv.full_config.reset(token)


def test_encryption_old_key_mismatch_between_merged_configs_rejected() -> None:
    """Same-port blocks that pin different old keys raise like differing keys."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_OLD_KEY: OTHER_KEY}}),
            _make_ota_config(
                port=3232,
                **{
                    CONF_ENCRYPTION: {
                        CONF_OLD_KEY: "AgMEBQYHCAkKCwwNDg8QERITFBUWFxgZGhscHR4fICE="
                    }
                },
            ),
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="old_key is inconsistent"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_encryption_old_key_equal_to_key_rejected() -> None:
    """An old_key that matches key is a leftover from a finished rotation."""
    full_conf = {
        CONF_API: {},
        CONF_OTA: [
            _make_ota_config(
                port=3232,
                **{CONF_ENCRYPTION: {CONF_KEY: API_KEY, CONF_OLD_KEY: API_KEY}},
            )
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="'old_key' is the same as 'key'"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_encryption_key_mismatch_between_merged_configs_rejected() -> None:
    """Same-port configs with different encryption keys raise."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: API_KEY}}),
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}}),
        ]
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="encryption key is inconsistent"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize("keyed_first", [True, False])
def test_encryption_bare_and_keyed_blocks_merge(keyed_first: bool) -> None:
    """A bare encryption block (package/device split) is compatible with a
    keyed one on the same port; the merge resolves to the keyed result."""
    keyed = _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}})
    bare = _make_ota_config(port=3232, **{CONF_ENCRYPTION: {}})
    full_conf = {
        CONF_OTA: [keyed, bare] if keyed_first else [bare, keyed],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert len(updated[CONF_OTA]) == 1
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == OTHER_KEY
    finally:
        fv.full_config.reset(token)


def test_encryption_runtime_provisioned_api_key_not_inheritable() -> None:
    """A keyless api encryption block provisions its key at runtime; a bare
    ota encryption block cannot inherit it and the message says so."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {}},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_ENCRYPTION: {}})],
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="provisioned at runtime"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_encryption_explicit_key_with_runtime_provisioned_api_accepted() -> None:
    """The documented remedy for a runtime-provisioned api key: set an
    explicit ota key."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {}},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert updated[CONF_OTA][0][CONF_ENCRYPTION][CONF_KEY] == OTHER_KEY
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize("component", ["web_server", "prometheus"])
def test_encryption_with_web_server_ota_warns(
    caplog: pytest.LogCaptureFixture, component: str
) -> None:
    """web_server and prometheus keep the shared listener up, so the
    plaintext /update endpoint is always on and the combination warns."""
    full_conf = {
        component: {},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}}),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert any("plaintext /update" in record.message for record in caplog.records)
    finally:
        fv.full_config.reset(token)


def test_encryption_with_captive_portal_does_not_warn(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """captive_portal auto-loads the web_server ota platform without the
    web_server component; its endpoint only exists while the fallback AP is
    active and is the intended recovery path, so there is no warning."""
    full_conf = {
        "captive_portal": {},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}}),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert not any(
            "OTA encryption does not cover" in record.message
            for record in caplog.records
        )
        esphome_conf = next(
            conf
            for conf in fv.full_config.get()[CONF_OTA]
            if conf.get(CONF_PLATFORM) == CONF_ESPHOME
        )
        assert esphome_conf[CONF_ENCRYPTION][CONF_KEY] == OTHER_KEY
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize("extra", [{}, {"prometheus": {}}])
def test_encryption_with_web_server_ota_disabled_does_not_warn(
    caplog: pytest.LogCaptureFixture, extra: dict[str, Any]
) -> None:
    """web_server `ota: false` only serves /update while the captive portal is
    active, on every listener, so there is no plaintext endpoint to warn about."""
    full_conf = {
        "web_server": {CONF_OTA: False},
        **extra,
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}}),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert not any(
            "OTA encryption does not cover" in record.message
            for record in caplog.records
        )
    finally:
        fv.full_config.reset(token)


def test_password_with_api_key_warns(caplog: pytest.LogCaptureFixture) -> None:
    """A static api key makes the device offer encryption and the CLI take
    it, so the password is dead weight; the config validates with a warning."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {CONF_KEY: API_KEY}},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_PASSWORD: "pw"})],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert any("wastes significant flash" in r.message for r in caplog.records)
    finally:
        fv.full_config.reset(token)


def test_password_with_runtime_api_key_warns_differently(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The CLI still needs the password, but the provisioned key also
    authenticates uploads; the warning says so without the flash advice."""
    full_conf = {
        CONF_API: {CONF_ENCRYPTION: {}},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_PASSWORD: "pw"})],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        messages = [r.message for r in caplog.records]
        assert any("provisioned at runtime also authenticates" in m for m in messages)
        assert not any("wastes significant flash" in m for m in messages)
    finally:
        fv.full_config.reset(token)


def test_password_without_api_key_no_warning(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Without an api key there is no offer, so nothing to warn about."""
    full_conf = {
        CONF_API: {},
        CONF_OTA: [_make_ota_config(port=3232, **{CONF_PASSWORD: "pw"})],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert not any("authenticates" in r.message for r in caplog.records)
    finally:
        fv.full_config.reset(token)


def test_web_server_component_without_ota_platform_does_not_warn(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """The web_server component alone has no /update endpoint."""
    full_conf = {
        "web_server": {},
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}})
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert not any(
            "OTA encryption does not cover" in r.message for r in caplog.records
        )
    finally:
        fv.full_config.reset(token)


def test_web_server_ota_platform_alone_does_not_warn(
    caplog: pytest.LogCaptureFixture,
) -> None:
    """Only the web_server component starts the shared listener, so the ota
    platform on its own never exposes /update."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: OTHER_KEY}}),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        with caplog.at_level(logging.WARNING):
            ota_esphome_final_validate({})
        assert not any("plaintext /update" in r.message for r in caplog.records)
    finally:
        fv.full_config.reset(token)


def test_web_server_ota_without_encryption_unaffected() -> None:
    """web_server ota stays valid alongside an unencrypted esphome entry."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232),
            {CONF_PLATFORM: "web_server", CONF_ID: ID("ota_ws", is_manual=False)},
        ],
    }
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        assert len(fv.full_config.get()[CONF_OTA]) == 2
    finally:
        fv.full_config.reset(token)


def test_auto_load_pulls_noise_only_for_encryption() -> None:
    """A plain ota entry must never pull noise-c into the build."""
    assert AUTO_LOAD({CONF_PORT: 3232}) == ["socket"]
    assert "noise" in AUTO_LOAD({CONF_ENCRYPTION: {}})
    # Tooling probes must get the maximal set: None from dependency
    # resolution, {} from the components-graph platform probe
    assert "noise" in AUTO_LOAD(None)
    assert "noise" in AUTO_LOAD({})


def test_auto_load_pulls_sha256_only_for_password() -> None:
    """Only password auth hashes with SHA256, so a plain ota entry leaves it out."""
    assert "sha256" not in AUTO_LOAD({CONF_PORT: 3232})
    assert "sha256" not in AUTO_LOAD({CONF_ENCRYPTION: {}})
    assert "sha256" in AUTO_LOAD({CONF_PASSWORD: ""})
    assert "sha256" in AUTO_LOAD({CONF_PASSWORD: "secret", CONF_ENCRYPTION: {}})
    assert "sha256" in AUTO_LOAD(None)
    assert "sha256" in AUTO_LOAD({})


def test_static_encryption_key() -> None:
    """Only a build-time key counts; a runtime provisioned one does not."""
    assert static_encryption_key({}) is None
    assert static_encryption_key({CONF_ENCRYPTION: {}}) is None
    assert static_encryption_key({CONF_ENCRYPTION: {CONF_KEY: API_KEY}}) == API_KEY


@pytest.mark.parametrize(
    ("yaml_name", "defines_present", "defines_absent"),
    [
        # An api key alone compiles the transport in without requiring it;
        # the ota keeps its own pointer to the key so safe mode, which never
        # constructs the api server, can still use it
        (
            "api_key_offer",
            {"USE_OTA_ENCRYPTION"},
            {"USE_OTA_ENCRYPTION_REQUIRED", "USE_OTA_ENCRYPTION_PROVISIONED"},
        ),
        # A password still guards plaintext uploads on an offering device
        (
            "api_key_offer_password",
            {"USE_OTA_ENCRYPTION", "USE_OTA_PASSWORD"},
            {"USE_OTA_ENCRYPTION_REQUIRED", "USE_OTA_ENCRYPTION_PROVISIONED"},
        ),
        # The migration install keeps the password for the old firmware's
        # prompt but the build it sends is authenticated by the key alone
        (
            "migration_password",
            {"USE_OTA_ENCRYPTION", "USE_OTA_ENCRYPTION_REQUIRED"},
            {"USE_OTA_PASSWORD", "USE_OTA_ENCRYPTION_PROVISIONED"},
        ),
        # The ota encryption block is what makes the device refuse plaintext
        (
            "encryption_required",
            {"USE_OTA_ENCRYPTION", "USE_OTA_ENCRYPTION_REQUIRED"},
            {"USE_OTA_ENCRYPTION_PROVISIONED"},
        ),
        # Without api encryption the ota key is the device's own
        (
            "own_key",
            {"USE_OTA_ENCRYPTION", "USE_OTA_ENCRYPTION_REQUIRED"},
            {"USE_OTA_ENCRYPTION_PROVISIONED"},
        ),
        # A key provisioned at runtime lives in the api server; the device
        # offers with it once provisioned and never requires it
        (
            "runtime_api_key",
            {"USE_OTA_ENCRYPTION", "USE_OTA_ENCRYPTION_PROVISIONED"},
            {"USE_OTA_ENCRYPTION_REQUIRED"},
        ),
        # No api encryption at all keeps the noise glue out of the build
        (
            "plain",
            set(),
            {
                "USE_OTA_ENCRYPTION",
                "USE_OTA_ENCRYPTION_REQUIRED",
                "USE_OTA_ENCRYPTION_PROVISIONED",
            },
        ),
    ],
)
def test_encryption_offer_codegen(
    generate_main: Callable[[str], str],
    yaml_name: str,
    defines_present: set[str],
    defines_absent: set[str],
) -> None:
    main_cpp = generate_main(
        f"tests/component_tests/ota/test_esphome_ota_{yaml_name}.yaml"
    )
    defines = {define.name for define in CORE.defines}
    assert defines_present <= defines
    assert not (defines_absent & defines)
    encrypted = "USE_OTA_ENCRYPTION" in defines_present
    own_key = encrypted and "USE_OTA_ENCRYPTION_PROVISIONED" not in defines_present
    assert ("esphome_esphomeotacomponent_id->set_noise_psk(" in main_cpp) is own_key
    # The api shares the ota's array instead of emitting the same key twice
    assert main_cpp.count("noise_psk[] PROGMEM") == (1 if own_key else 0)
    assert ("set_auth_password(" in main_cpp) is ("USE_OTA_PASSWORD" in defines_present)
    # The noise transport source compiles only when the define is set
    assert FILTER_SOURCE_FILES() == ([] if encrypted else ["ota_esphome_noise.cpp"])


def test_password_with_encryption_rejected() -> None:
    """The password and encryption options are mutually exclusive."""
    config = {CONF_PASSWORD: "pw", CONF_ENCRYPTION: {CONF_KEY: API_KEY}}
    with pytest.raises(cv.Invalid, match="cannot be combined"):
        _validate_no_password_with_encryption(config)


def test_password_with_migration_install_accepted() -> None:
    """The old firmware may still ask for the password on the plaintext
    leg of the migration install."""
    config = {
        CONF_PASSWORD: "pw",
        CONF_ENCRYPTION: {CONF_KEY: API_KEY, CONF_ALLOW_PLAINTEXT_UPLOAD: True},
    }
    assert _validate_no_password_with_encryption(config) is config


def test_password_alone_accepted() -> None:
    """A password without encryption still validates."""
    config = {CONF_PASSWORD: "pw"}
    assert _validate_no_password_with_encryption(config) is config


def test_merged_password_and_encryption_rejected() -> None:
    """A password block and an encryption block merged on one port raise."""
    full_conf = {
        CONF_OTA: [
            _make_ota_config(port=3232, **{CONF_PASSWORD: "pw"}),
            _make_ota_config(port=3232, **{CONF_ENCRYPTION: {CONF_KEY: API_KEY}}),
        ]
    }
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match="cannot be combined"):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_unsupported_platform_rejected(set_core_config: SetCoreConfigCallable) -> None:
    """Platforms without an OTA backend fail validation instead of code generation."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    CORE.data[KEY_CORE][KEY_TARGET_PLATFORM] = "unsupported"
    with pytest.raises(cv.Invalid, match="not supported on unsupported"):
        CONFIG_SCHEMA({})


def test_supported_platform_gets_port_default(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """A supported platform keeps its per-platform port default."""
    set_core_config(PlatformFramework.ESP8266_ARDUINO)
    assert CONFIG_SCHEMA({})[CONF_PORT] == 8266


def test_nrf52_platform_gets_port_default(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Native ESPHome OTA listens on the usual ESPHome port on nRF52."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    assert CONFIG_SCHEMA({})[CONF_PORT] == 3232


def test_nrf52_native_ota_requires_no_sd_bootloader(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Native OTA is only wired for the NO-SD bootloader with the stage2 layout."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    CORE.data[KEY_ZEPHYR] = {KEY_BOOTLOADER: "adafruit_nrf52_sd140_v6"}
    full_conf = {CONF_OTA: [_make_ota_config(port=3232)]}
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(
            cv.Invalid,
            match=r"requires bootloader 'adafruit_nrf52_no_sd'",
        ):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)


def test_nrf52_native_ota_accepts_no_sd_bootloader(
    set_core_config: SetCoreConfigCallable,
) -> None:
    """Native OTA is accepted with the NO-SD Adafruit bootloader."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    CORE.data[KEY_ZEPHYR] = {KEY_BOOTLOADER: BOOTLOADER_ADAFRUIT_NRF52_NO_SD}
    full_conf = {CONF_OTA: [_make_ota_config(port=3232)]}
    token = fv.full_config.set(full_conf)
    try:
        ota_esphome_final_validate({})
        updated = fv.full_config.get()
        assert len(updated[CONF_OTA]) == 1
    finally:
        fv.full_config.reset(token)


@pytest.mark.parametrize(
    ("extra", "match"),
    [
        ({CONF_PASSWORD: "pw"}, "authentication is not supported"),
        ({CONF_ENCRYPTION: {CONF_KEY: API_KEY}}, "is not supported"),
    ],
)
def test_nrf52_native_ota_rejects_password_and_encryption(
    set_core_config: SetCoreConfigCallable,
    extra: dict[str, Any],
    match: str,
) -> None:
    """The nRF52 POC is plaintext only until SHA-256 and noise are ported."""
    set_core_config(PlatformFramework.NRF52_ZEPHYR)
    CORE.data[KEY_ZEPHYR] = {KEY_BOOTLOADER: BOOTLOADER_ADAFRUIT_NRF52_NO_SD}
    full_conf = {CONF_OTA: [_make_ota_config(port=3232, **extra)]}
    token = fv.full_config.set(full_conf)
    try:
        with pytest.raises(cv.Invalid, match=match):
            ota_esphome_final_validate({})
    finally:
        fv.full_config.reset(token)
