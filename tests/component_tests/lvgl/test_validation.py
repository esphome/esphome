"""Tests for LVGL final_validation display metadata checks."""

from __future__ import annotations

from contextlib import nullcontext

import pytest

from esphome.components.const import BYTE_ORDER_BIG, BYTE_ORDER_LITTLE, CONF_BYTE_ORDER
from esphome.components.display import add_metadata
from esphome.components.lvgl import draws_on_display, final_validation
from esphome.components.lvgl.defines import get_lv_images_used
from esphome.config import Config
from esphome.config_validation import Invalid
from esphome.const import (
    CONF_ID,
    CONF_TYPE,
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
)
from esphome.core import CORE, ID
from esphome.final_validate import full_config


@pytest.fixture(autouse=True)
def _setup_core():
    """Ensure CORE.data has enough context for final_validation."""
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: "host",
        KEY_TARGET_FRAMEWORK: "",
    }
    full_config.set(Config())
    yield
    CORE.reset()


def _register_displays(*display_ids: str) -> None:
    """Register display IDs in full_config so get_path_for_id works."""
    fc = full_config.get()
    display_list = [{"id": ID(d, True)} for d in display_ids]
    fc["display"] = display_list
    for i, disp_id in enumerate(display_ids):
        fc.declare_ids.append((ID(disp_id, True), ["display", i, "id"]))


def _make_lvgl_config(
    display_ids: list[str],
    byte_order: str | None = None,
) -> dict:
    """Build a minimal LVGL config dict for final_validation."""
    _register_displays(*display_ids)
    config = {
        "displays": [ID(d, True) for d in display_ids],
        "log_level": "WARN",
        "color_depth": 16,
        "transparency_key": 0x000400,
        "draw_rounding": 2,
        "buffer_size": 0,
    }
    if byte_order is not None:
        config[CONF_BYTE_ORDER] = byte_order
    return config


class TestByteOrderAutoConfig:
    """Test that LVGL auto-configures byte_order from display metadata."""

    def test_inherits_big_endian_from_display(self) -> None:
        """LVGL should inherit big_endian from display metadata."""
        add_metadata(ID("my_disp"), 320, 240, byte_order=BYTE_ORDER_BIG)
        configs = [_make_lvgl_config(["my_disp"])]
        final_validation(configs)
        assert configs[0][CONF_BYTE_ORDER] == BYTE_ORDER_BIG

    def test_inherits_little_endian_from_display(self) -> None:
        """LVGL should inherit little_endian from display metadata."""
        add_metadata(ID("my_disp"), 320, 240, byte_order=BYTE_ORDER_LITTLE)
        configs = [_make_lvgl_config(["my_disp"])]
        final_validation(configs)
        assert configs[0][CONF_BYTE_ORDER] == BYTE_ORDER_LITTLE

    def test_defaults_to_big_endian_when_no_metadata(self) -> None:
        """LVGL should default to big_endian when display has no metadata."""
        configs = [_make_lvgl_config(["my_disp"])]
        final_validation(configs)
        assert configs[0][CONF_BYTE_ORDER] == BYTE_ORDER_BIG


class TestByteOrderExplicitMismatchError:
    """Test that LVGL rejects explicit byte_order mismatch with display."""

    def test_raises_on_mismatch(self) -> None:
        """Explicit LVGL byte_order different from display should raise."""
        add_metadata(ID("my_disp"), 320, 240, byte_order=BYTE_ORDER_LITTLE)
        configs = [_make_lvgl_config(["my_disp"], byte_order=BYTE_ORDER_BIG)]
        with pytest.raises(
            Invalid, match="LVGL byte order must match the display byte order"
        ):
            final_validation(configs)

    def test_no_error_when_matching(self) -> None:
        """Explicit LVGL byte_order matching display should pass."""
        add_metadata(ID("my_disp"), 320, 240, byte_order=BYTE_ORDER_BIG)
        configs = [_make_lvgl_config(["my_disp"], byte_order=BYTE_ORDER_BIG)]
        final_validation(configs)


class TestByteOrderMultipleDisplays:
    """Test byte_order validation with multiple displays."""

    def test_consistent_displays_inherit(self) -> None:
        """All displays with same byte_order should set LVGL byte_order."""
        add_metadata(ID("disp_a"), 320, 240, byte_order=BYTE_ORDER_LITTLE)
        add_metadata(ID("disp_b"), 128, 64, byte_order=BYTE_ORDER_LITTLE)
        configs = [_make_lvgl_config(["disp_a", "disp_b"])]
        final_validation(configs)
        assert configs[0][CONF_BYTE_ORDER] == BYTE_ORDER_LITTLE

    def test_inconsistent_displays_raises(self) -> None:
        """Displays with different byte_order should raise an error."""
        add_metadata(ID("disp_a"), 320, 240, byte_order=BYTE_ORDER_BIG)
        add_metadata(ID("disp_b"), 128, 64, byte_order=BYTE_ORDER_LITTLE)
        configs = [_make_lvgl_config(["disp_a", "disp_b"])]
        with pytest.raises(Invalid, match="same byte_order"):
            final_validation(configs)


class TestHasWriterCheck:
    """Test that LVGL rejects displays with has_writer set."""

    def test_display_with_writer_raises(self) -> None:
        """Display with lambda/pages/auto_clear should be rejected."""
        add_metadata(ID("my_disp"), 320, 240, has_writer=True)
        configs = [_make_lvgl_config(["my_disp"])]
        with pytest.raises(Invalid, match="not compatible with LVGL"):
            final_validation(configs)

    def test_display_without_writer_passes(self) -> None:
        """Display without writer should pass."""
        add_metadata(ID("my_disp"), 320, 240, has_writer=False)
        configs = [_make_lvgl_config(["my_disp"])]
        final_validation(configs)


@pytest.mark.parametrize(
    ("required", "enabled", "valid"),
    [
        pytest.param(True, False, False, id="required_and_missing"),
        pytest.param(True, True, True, id="required_and_set"),
        pytest.param(False, False, True, id="not_required"),
    ],
)
def test_update_when_display_idle_check(
    required: bool, enabled: bool, valid: bool
) -> None:
    """LVGL rejects a display that requires update_when_display_idle when the option is off."""
    add_metadata(ID("my_disp"), 320, 240, requires_update_when_display_idle=required)
    configs = [_make_lvgl_config(["my_disp"])]
    configs[0]["update_when_display_idle"] = enabled
    with (
        nullcontext()
        if valid
        else pytest.raises(Invalid, match="update_when_display_idle: true")
    ):
        final_validation(configs)


class TestRotationCheck:
    """Test that LVGL rejects displays with non-zero rotation."""

    def test_display_with_rotation_raises(self) -> None:
        """Display with rotation should be rejected."""
        add_metadata(ID("my_disp"), 320, 240, rotation=90)
        configs = [_make_lvgl_config(["my_disp"])]
        with pytest.raises(Invalid, match="rotation.*not compatible with LVGL"):
            final_validation(configs)

    def test_display_without_rotation_passes(self) -> None:
        """Display with rotation=0 should pass."""
        add_metadata(ID("my_disp"), 320, 240, rotation=0)
        configs = [_make_lvgl_config(["my_disp"])]
        final_validation(configs)


class TestDrawRoundingMerge:
    """Test that display draw_rounding is merged into LVGL config."""

    @pytest.mark.parametrize(
        ("display_rounding", "configured", "expected"),
        [
            pytest.param(8, 2, 8, id="display_higher"),
            pytest.param(1, 4, 4, id="display_lower"),
            pytest.param(0, 2, 2, id="display_without_rounding"),
            pytest.param(16, 20, 80, id="neither_a_multiple_of_the_other"),
            pytest.param(4, 0, 4, id="configured_without_rounding"),
            pytest.param(0, 0, 1, id="no_rounding_at_all"),
        ],
    )
    def test_merged_rounding_is_a_common_multiple(
        self, display_rounding: int, configured: int, expected: int
    ) -> None:
        """The merged rounding is a multiple of both, so the display's alignment holds."""
        add_metadata(ID("my_disp"), 320, 240, draw_rounding=display_rounding)
        configs = [_make_lvgl_config(["my_disp"])]
        configs[0]["draw_rounding"] = configured
        final_validation(configs)
        assert configs[0]["draw_rounding"] == expected


def test_draws_on_display() -> None:
    """Only a display listed by an LVGL instance counts as drawn on by LVGL."""
    full_config.get()["lvgl"] = [
        {"displays": [ID("first", True)]},
        {"displays": [ID("second", True), ID("third", True)]},
    ]
    assert draws_on_display(ID("first", True))
    assert draws_on_display(ID("third", True))
    assert not draws_on_display(ID("other", True))


class TestImageTypeValidation:
    """Test the image types LVGL accepts."""

    @pytest.mark.parametrize(
        ("image_type", "expectation"),
        [
            pytest.param(
                "RGB111", pytest.raises(Invalid, match="does not support RGB111")
            ),
            pytest.param("RGB565", nullcontext()),
        ],
    )
    def test_image_type(self, image_type: str, expectation) -> None:
        image_id = ID("my_image", True)
        fc = full_config.get()
        fc["image"] = [{CONF_ID: image_id, CONF_TYPE: image_type}]
        fc.declare_ids.append((image_id, ["image", 0, CONF_ID]))
        get_lv_images_used().add(image_id)

        with expectation:
            final_validation([_make_lvgl_config(["my_disp"])])

    @pytest.mark.parametrize(
        ("image_type", "expectation"),
        [
            pytest.param(
                "RGB111", pytest.raises(Invalid, match="does not support RGB111")
            ),
            pytest.param("RGB565", nullcontext()),
        ],
    )
    def test_nested_image_takes_parent_type(self, image_type: str, expectation) -> None:
        """A sendspin artwork image declares its ID below the slot that holds the type."""
        image_id = ID("album_art", True)
        fc = full_config.get()
        fc["image"] = [{CONF_TYPE: image_type, "current_image": {CONF_ID: image_id}}]
        fc.declare_ids.append((image_id, ["image", 0, "current_image", CONF_ID]))
        get_lv_images_used().add(image_id)

        with expectation:
            final_validation([_make_lvgl_config(["my_disp"])])
