"""Regression tests for unsupported Ortho rendering options."""

from contextlib import nullcontext

import pytest

from esphome.components import lvgl_ortho
from esphome.components.lvgl import defines as df, final_validation
from esphome.components.lvgl_ortho import _final_validate, _validate_lvgl_options
from esphome.config_validation import Invalid, Version
from esphome.const import CONF_ROTATION
from esphome.core import ID
from esphome.final_validate import full_config


@pytest.mark.parametrize(
    ("options", "message"),
    [
        ({"blur_radius": 4}, "blur_radius"),
        ({"transform_rotation": 450}, "transform_rotation"),
        ({"indicators": [{"image": {"src": "needle"}}]}, "image indicators"),
    ],
)
def test_unsupported_nested_options(options, message):
    with pytest.raises(Invalid, match=message):
        _validate_lvgl_options({"lvgl": [{"widgets": [options]}]})


@pytest.mark.parametrize(
    "options",
    [
        {"blur_radius": 0},
        {"indicators": [{"line": {"width": 2}}]},
        {"image": {"src": "icon"}},
    ],
)
def test_supported_options(options):
    _validate_lvgl_options({"lvgl": [{"widgets": [options]}]})


def test_snow_rejected():
    with pytest.raises(Invalid, match="show_snow"):
        _validate_lvgl_options({"lvgl.pause": {"show_snow": True}})


@pytest.fixture
def ortho_config(monkeypatch):
    """Provide one validated RGB565 MIPI DSI display for boundary tests."""
    monkeypatch.setattr(lvgl_ortho, "idf_version", lambda: Version(6, 1, 0))
    fc = full_config.get()
    panel_id = ID("panel", True)
    panel = {
        "id": panel_id,
        "platform": "mipi_dsi",
        "framebuffers": 3,
        "pixel_mode": 16,
        "color_depth": 16,
    }
    block = {"displays": [panel_id], "byte_order": "little_endian"}
    config = {"native_dsi": True, "native_optimized": False, "cores": 1, "ppa": True}
    fc["display"] = [panel]
    fc["lvgl"] = [block]
    fc["lvgl_ortho"] = config
    fc.declare_ids.append((panel_id, ["display", 0, "id"]))
    return config, panel, block


@pytest.mark.parametrize(
    ("version", "native", "error"),
    [
        ((5, 4, 9), False, "requires ESP-IDF"),
        ((5, 5, 0), False, None),
        ((5, 5, 4), True, "native_dsi requires ESP-IDF"),
        ((5, 5, 5), True, None),
        ((6, 0, 0), False, None),
        ((6, 0, 9), True, "native_dsi requires ESP-IDF"),
        ((6, 1, 0), True, None),
        ((6, 1, 9), True, None),
        ((6, 2, 0), False, "requires ESP-IDF"),
    ],
)
def test_idf_boundaries(monkeypatch, ortho_config, version, native, error):
    config, _, _ = ortho_config
    config["native_dsi"] = native
    monkeypatch.setattr(lvgl_ortho, "idf_version", lambda: Version(*version))
    with pytest.raises(Invalid, match=error) if error else nullcontext():
        assert _final_validate(config) is config


@pytest.mark.parametrize(
    ("native", "ppa", "cores", "valid"),
    [
        (True, True, 1, True),
        (False, True, 1, False),
        (True, False, 1, False),
        (True, True, 2, False),
    ],
)
def test_native_optimized_profile(ortho_config, native, ppa, cores, valid):
    config, _, _ = ortho_config
    config.update(native_optimized=True, native_dsi=native, ppa=ppa, cores=cores)
    with nullcontext() if valid else pytest.raises(Invalid, match="native_optimized"):
        assert _final_validate(config) is config


@pytest.mark.parametrize(
    ("key", "value", "error"),
    [
        ("framebuffers", 1, "framebuffers: 3"),
        ("framebuffers", 2, "framebuffers: 3"),
        ("pixel_mode", 24, "native RGB565"),
        ("color_depth", 24, "native RGB565"),
        ("rotation", 90, "rotation only in lvgl_ortho"),
        ("lambda", "writer", "exclusive LVGL"),
    ],
)
def test_native_panel_constraints(ortho_config, key, value, error):
    config, panel, _ = ortho_config
    panel[key] = value
    with pytest.raises(Invalid, match=error):
        _final_validate(config)


def test_native_byte_order(ortho_config):
    config, _, block = ortho_config
    block["byte_order"] = "big_endian"
    with pytest.raises(Invalid, match="little_endian"):
        _final_validate(config)


def test_runtime_rotation_rejected(ortho_config):
    _, _, block = ortho_config
    df.get_options()[CONF_ROTATION] = True
    with pytest.raises(Invalid, match="runtime LVGL rotation"):
        final_validation([block])
