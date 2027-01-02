"""Tests for optional MIPI-CSI IPA configuration."""

from __future__ import annotations

from collections.abc import Callable
import json
from pathlib import Path

import pytest

from esphome.components.esp32 import KEY_EXTRA_BUILD_FILES, KEY_SDKCONFIG_OPTIONS
from esphome.components.mipi_csi import _resolve_sensor, _validate_ipa_configuration
from esphome.components.mipi_csi.const import (
    CONF_IPA_CONFIGURATION_FILE,
    CONF_SENSOR_DRIVER,
)
from esphome.components.mipi_csi.sensors import SENSORS
from esphome.config import read_config
import esphome.config_validation as cv
from esphome.const import CONF_SENSOR, KEY_ESP32
from esphome.core import CORE


@pytest.mark.parametrize("alias", [False, True], ids=["canonical", "alias"])
@pytest.mark.parametrize(
    "source",
    [
        pytest.param(None, id="vendor_default"),
        pytest.param("sc202cs_calibrated", id="bundled_preset"),
        pytest.param("calibration/custom.json", id="local_file"),
    ],
)
def test_ipa_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    source: str | None,
    alias: bool,
) -> None:
    """Check the real YAML-relative path and generated build settings."""
    config_dir = tmp_path / "device"
    config_dir.mkdir()
    yaml_path = config_dir / "camera.yaml"
    yaml_text = """\
esphome:
  name: p4-ipa-test

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:
  speed: 200MHz

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: Camera
  sensor: SC202CS
  resolution: 1280x720
  sccb_frequency: 100kHz
"""
    if alias:
        yaml_text = yaml_text.replace(
            "  sensor: SC202CS\n", "  sensor: sc2356\n  sensor_driver: SC202CS\n"
        )
    if source is not None:
        yaml_text += f"  ipa_configuration_file: {source}\n"
    if source == "calibration/custom.json":
        local_file = config_dir / source
        local_file.parent.mkdir()
        local_file.write_text(
            json.dumps({"version": 1, "SC202CS": {}}), encoding="utf-8"
        )
    yaml_path.write_text(yaml_text, encoding="utf-8")

    main = generate_main(yaml_path)
    assert '"SC202CS"' in main
    assert '"SC2356"' not in main
    data = CORE.data[KEY_ESP32]
    sdkconfig = data[KEY_SDKCONFIG_OPTIONS]
    files = data[KEY_EXTRA_BUILD_FILES]
    filename = "mipi_csi/sc202cs_ipa.json"
    prefix = "CONFIG_CAMERA_SC202CS"
    assert sdkconfig[prefix] is True
    assert sdkconfig[f"{prefix}_MIPI_RAW8_1280X720_30FPS"] is True
    assert not any(key.startswith("CONFIG_CAMERA_SC2356") for key in sdkconfig)
    default = f"{prefix}_DEFAULT_IPA_JSON_CONFIGURATION_FILE"
    custom = f"{prefix}_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE"
    custom_path = f"{custom}_PATH"

    if source is None:
        assert default not in sdkconfig
        assert custom not in sdkconfig
        assert custom_path not in sdkconfig
        assert filename not in files
        return

    assert sdkconfig[default] is False
    assert sdkconfig[custom] is True
    assert (
        sdkconfig[custom_path]
        == CORE.relative_build_path(filename).resolve().as_posix()
    )
    selected = files[filename]["path"]
    if source == "sc202cs_calibrated":
        assert selected.name == "sc202cs.json"
        assert selected.parent.name == "cfg"
        assert json.loads(selected.read_text(encoding="utf-8"))["version"] == 1
    else:
        assert selected == local_file


def test_ipa_path_with_relative_data_dir(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """CMake runs in another directory, so the staged file needs an absolute path."""
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("ESPHOME_DATA_DIR", "data")
    yaml_path = tmp_path / "camera.yaml"
    yaml_path.write_text(
        """\
esphome:
  name: p4-ipa-test

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: Camera
  sensor: SC202CS
  sccb_frequency: 100kHz
  ipa_configuration_file: sc202cs_calibrated
""",
        encoding="utf-8",
    )
    generate_main(yaml_path)
    path = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_CAMERA_SC202CS_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH"
    ]
    assert "\\" not in path
    assert Path(path) == (
        tmp_path.resolve() / "data/build/p4-ipa-test/mipi_csi/sc202cs_ipa.json"
    )


def test_ipa_validated_value(tmp_path: Path) -> None:
    """A preset stays a name, so the config hash does not depend on the install path."""
    CORE.config_path = tmp_path / "camera.yaml"
    CORE.build_path = tmp_path / "build"
    local_file = tmp_path / "custom.json"
    local_file.write_text(json.dumps({"version": 1, "SC202CS": {}}), encoding="utf-8")
    for source, expected in (
        ("sc202cs_calibrated", "sc202cs_calibrated"),
        ("custom.json", local_file),
    ):
        config = {CONF_SENSOR: "SC202CS", CONF_IPA_CONFIGURATION_FILE: source}
        assert (
            _validate_ipa_configuration(config)[CONF_IPA_CONFIGURATION_FILE] == expected
        )


@pytest.mark.parametrize(
    ("sensor", "contents", "match"),
    [
        pytest.param(
            "OV5645",
            None,
            "Custom IPA configuration is not registered",
            id="wrong_sensor",
        ),
        pytest.param("SC202CS", None, "Cannot read IPA configuration", id="missing"),
        pytest.param(
            "SC202CS", "{", "Cannot read IPA configuration", id="malformed_json"
        ),
        pytest.param(
            "SC202CS", "[]", "Expected a version 1 IPA JSON", id="not_an_object"
        ),
        pytest.param(
            "SC202CS",
            '{"SC202CS": {}}',
            "Expected a version 1 IPA JSON",
            id="missing_version",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 2, "SC202CS": {}}',
            "Expected a version 1 IPA JSON",
            id="wrong_version",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 1, "OV5647": {}}',
            "Expected a version 1 IPA JSON",
            id="missing_sensor",
        ),
        pytest.param(
            "SC202CS",
            '{"version": 1, "SC202CS": []}',
            "Expected a version 1 IPA JSON",
            id="invalid_sensor_object",
        ),
    ],
)
def test_invalid_ipa_configuration(
    tmp_path: Path, sensor: str, contents: str | None, match: str
) -> None:
    """Reject invalid inputs with an error on the new configuration key."""
    CORE.config_path = tmp_path / "camera.yaml"
    if contents is not None:
        (tmp_path / "custom.json").write_text(contents, encoding="utf-8")
    config = {CONF_SENSOR: sensor, CONF_IPA_CONFIGURATION_FILE: "custom.json"}
    with pytest.raises(cv.Invalid, match=match) as error:
        _validate_ipa_configuration(config)
    assert error.value.path == [CONF_IPA_CONFIGURATION_FILE]


@pytest.mark.parametrize(
    "source",
    [
        pytest.param("sc202cs_calibrated", id="bundled_preset"),
        pytest.param("custom.json", id="local_file"),
    ],
)
def test_ipa_build_path_with_whitespace_rejected(tmp_path: Path, source: str) -> None:
    """esp_ipa splits its JSON paths on spaces, so presets and local files both break."""
    CORE.config_path = tmp_path / "camera.yaml"
    CORE.build_path = tmp_path / "my builds" / "camera"
    (tmp_path / "custom.json").write_text(
        json.dumps({"version": 1, "SC202CS": {}}), encoding="utf-8"
    )
    config = {CONF_SENSOR: "SC202CS", CONF_IPA_CONFIGURATION_FILE: source}
    with pytest.raises(cv.Invalid, match="contains whitespace") as error:
        _validate_ipa_configuration(config)
    assert error.value.path == [CONF_IPA_CONFIGURATION_FILE]
    assert "build_path" in str(error.value)


def test_ipa_build_path_with_whitespace_in_config_dir(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    """The default build directory sits under the configuration's own directory."""
    config_dir = tmp_path / "my device"
    config_dir.mkdir()
    yaml = """\
esphome:
  name: p4-ipa-test

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: Camera
  sensor: SC202CS
  sccb_frequency: 100kHz
"""
    plain = config_dir / "plain.yaml"
    plain.write_text(yaml, encoding="utf-8")
    CORE.config_path = plain
    assert read_config({}) is not None, "without IPA the path does not matter"

    CORE.reset()
    with_ipa = config_dir / "camera.yaml"
    with_ipa.write_text(
        yaml + "  ipa_configuration_file: sc202cs_calibrated\n", encoding="utf-8"
    )
    CORE.config_path = with_ipa
    assert read_config({}) is None
    assert "contains whitespace" in capsys.readouterr().out


@pytest.mark.parametrize("sensor", ["SC2356", "CUSTOM_SENSOR", "OV5647"])
def test_sensor_without_explicit_driver_is_unchanged(sensor: str) -> None:
    """Existing scalar sensor configurations keep their meaning."""
    assert _resolve_sensor({CONF_SENSOR: sensor})[CONF_SENSOR] == sensor


@pytest.mark.parametrize(
    ("sensor", "hint"),
    [
        pytest.param("SC2356", "Set 'sensor_driver: SC202CS'", id="alias"),
        pytest.param("SC2335", "did you mean 'SC2336'?", id="typo"),
        pytest.param("CUSTOM_SENSOR", None, id="unknown"),
    ],
)
def test_external_sensor_warning(
    sensor: str, hint: str | None, caplog: pytest.LogCaptureFixture
) -> None:
    """The warning names the built-in driver of an alias, not a similar sensor."""
    _resolve_sensor({CONF_SENSOR: sensor})
    assert f"Sensor '{sensor}' is not built into esp_cam_sensor" in caplog.text
    for other in ("sensor_driver", "did you mean"):
        assert (other in caplog.text) is (hint is not None and other in hint)
    assert hint is None or hint in caplog.text


def test_explicit_alias_resolves_to_builtin_driver() -> None:
    """The module alias uses the canonical driver only when requested."""
    config = {CONF_SENSOR: "SC2356", CONF_SENSOR_DRIVER: "SC202CS"}
    assert _resolve_sensor(config)[CONF_SENSOR] == "SC202CS"


def test_unrelated_driver_rejected() -> None:
    """An arbitrary incompatible driver must not be silently selected."""
    with pytest.raises(cv.Invalid, match="not a registered alias") as error:
        _resolve_sensor({CONF_SENSOR: "SC2356", CONF_SENSOR_DRIVER: "OV5647"})
    assert error.value.path == [CONF_SENSOR_DRIVER]


def test_external_sensor_codegen(
    generate_main: Callable[[str | Path], str], tmp_path: Path
) -> None:
    """A pre-existing external SC2356 driver still receives its original name."""
    yaml_path = tmp_path / "external.yaml"
    yaml_path.write_text(
        """\
esphome:
  name: p4-external-sensor

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:
  speed: 100MHz

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: External Camera
  sensor: SC2356
  resolution: 1280x720
  sccb_frequency: 100kHz
""",
        encoding="utf-8",
    )
    main = generate_main(yaml_path)
    assert '"SC2356"' in main
    sdkconfig = CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS]
    assert not any(
        key.startswith(("CONFIG_CAMERA_SC2356", "CONFIG_CAMERA_SC202CS"))
        for key in sdkconfig
    )


# Expected support in the pinned esp_cam_sensor 2.7.0 release, checked against
# project_include.cmake, the sensor Kconfig and vendor JSON headers. Keep this
# independent of SENSORS so an accidentally omitted or extra capability fails.
IPA_SENSORS = (
    "GC2053",
    "GC2607",
    "GC4053",
    "MIRA220",
    "MIT245",
    "OS02N10",
    "OS04C10",
    "OV2710",
    "OV5647",
    "OV9281",
    "SC035HGS",
    "SC132GS",
    "SC1346",
    "SC202CS",
    "SC2331",
    "SC2336",
    "SC2337P",
)


def test_registered_ipa_capabilities() -> None:
    """Only drivers with all required upstream IPA options may opt in."""
    assert {name for name, sensor in SENSORS.items() if sensor.ipa is not None} == set(
        IPA_SENSORS
    )


@pytest.mark.parametrize("sensor", IPA_SENSORS)
@pytest.mark.parametrize("custom", [False, True], ids=["vendor_default", "local_file"])
def test_sensor_ipa_codegen(
    generate_main: Callable[[str | Path], str],
    tmp_path: Path,
    sensor: str,
    custom: bool,
) -> None:
    """Check all verified drivers' build settings and unmodified defaults."""
    yaml_path = tmp_path / "camera.yaml"
    yaml_text = f"""\
esphome:
  name: p4-ipa-sensor

esp32:
  board: esp32-p4-evboard
  framework:
    type: esp-idf

psram:
  speed: 100MHz

i2c:
  scl: GPIO8
  sda: GPIO7

mipi_csi:
  name: Camera
  sensor: {sensor}
  sccb_frequency: 100kHz
"""
    local_file = tmp_path / "custom.json"
    if custom:
        # Structural codegen fixture, not a sensor calibration or firmware.
        local_file.write_text(json.dumps({"version": 1, sensor: {}}), encoding="utf-8")
        yaml_text += "  ipa_configuration_file: custom.json\n"
    yaml_path.write_text(yaml_text, encoding="utf-8")
    main = generate_main(yaml_path)
    assert f'"{sensor}"' in main

    data = CORE.data[KEY_ESP32]
    options = data[KEY_SDKCONFIG_OPTIONS]
    files = data[KEY_EXTRA_BUILD_FILES]
    prefix = f"CONFIG_CAMERA_{sensor}"
    default = f"{prefix}_DEFAULT_IPA_JSON_CONFIGURATION_FILE"
    customized = f"{prefix}_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE"
    filename = f"mipi_csi/{sensor.lower()}_ipa.json"
    assert options[prefix] is True
    if custom:
        assert options[default] is False
        assert options[customized] is True
        assert (
            options[f"{customized}_PATH"]
            == CORE.relative_build_path(filename).resolve().as_posix()
        )
        assert files[filename]["path"] == local_file
    else:
        assert default not in options
        assert customized not in options
        assert f"{customized}_PATH" not in options
        assert filename not in files


@pytest.mark.parametrize(
    "sensor",
    [
        "GC2145",
        "LT6911",
        "OV5640",
        "OV5645",
        "SC121AT",
        "STI2250",
        "TC358743",
        "SC2356",
    ],
)
def test_unregistered_ipa_rejected(sensor: str) -> None:
    """Do not generate unsupported Kconfig symbols, even for an external driver."""
    with pytest.raises(cv.Invalid, match="Custom IPA configuration is not registered"):
        _validate_ipa_configuration(
            {CONF_SENSOR: sensor, CONF_IPA_CONFIGURATION_FILE: "custom.json"}
        )


@pytest.mark.parametrize("sensor", ["OV5647", "SC2336"])
def test_other_sensor_calibration_rejected(tmp_path: Path, sensor: str) -> None:
    """Do not apply SC202CS's JSON to an unrelated driver."""
    CORE.config_path = tmp_path / "camera.yaml"
    (tmp_path / "custom.json").write_text(
        json.dumps({"version": 1, "SC202CS": {}}), encoding="utf-8"
    )
    with pytest.raises(cv.Invalid, match=f"with a {sensor} configuration object"):
        _validate_ipa_configuration(
            {CONF_SENSOR: sensor, CONF_IPA_CONFIGURATION_FILE: "custom.json"}
        )
