"""Validate per-display API metadata with the normal component schema and ID pass."""

from collections.abc import Callable, Generator
from pathlib import Path
import sys

import pytest

from esphome import loader
from esphome.components import mipi_dsi
from esphome.core import CORE


@pytest.mark.parametrize(
    ("depth", "byte_order", "transform", "readback"),
    [
        (16, "little_endian", True, True),
        (16, "big_endian", False, True),
        (24, "little_endian", False, False),
    ],
)
def test_owned_metadata_matches_the_display_format(
    depth: int,
    byte_order: str,
    transform: bool,
    readback: bool,
    tmp_path: Path,
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    config = component_config_path("owned.yaml").read_text()
    config = config.replace("color_depth: 16", f"color_depth: {depth}")
    config = config.replace("byte_order: little_endian", f"byte_order: {byte_order}")
    path = tmp_path / "format.yaml"
    path.write_text(config)
    main = generate_main(path)
    metadata = mipi_dsi.get_data()
    assert (
        any(str(value) == "panel" for value in metadata.rgb565_transform_ids)
        is transform
    )
    assert (
        any(str(value) == "panel" for value in metadata.framebuffer_readback_ids)
        is readback
    )
    assert "lvgl::ROTATION_SOFTWARE" in main
    assert (
        "USE_MIPI_DSI_RGB565_OWNED_TRANSFORM" in {d.name for d in CORE.defines}
    ) is False
    assert "mipi_dsi::MipiDsi" in main


def test_lvgl_rotation_with_another_display(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main = generate_main(component_config_path("lvgl-mixed.yaml"))
    assert "lvgl::ROTATION_SOFTWARE" in main


@pytest.fixture
def unload_transform_consumer() -> Generator[None]:
    yield
    loader._COMPONENT_CACHE.pop("fake_mipi_consumer", None)
    sys.modules.pop("esphome.components.fake_mipi_consumer", None)
    loader.clear_component_meta_finders()


@pytest.mark.usefixtures("unload_transform_consumer")
def test_consumer_requests_only_its_selected_display(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main = generate_main(component_config_path("consumer.yaml"))
    assert "panel->show_test_card();" not in main
    assert "other->show_test_card();" in main
    assert "panel->set_rgb565_transform_enabled();" in main
    assert "other->set_rgb565_transform_enabled();" not in main
    assert "USE_MIPI_DSI_RGB565_OWNED_TRANSFORM" in {d.name for d in CORE.defines}
    assert [str(value) for value in mipi_dsi.get_data().requested_transform_ids] == [
        "panel"
    ]
