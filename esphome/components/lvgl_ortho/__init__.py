"""Optional orthogonal renderer for a single ESP32-P4 LVGL display."""

import esphome.codegen as cg
from esphome.components import display
from esphome.components.esp32 import (
    VARIANT_ESP32P4,
    add_idf_component,
    idf_version,
    only_on_variant,
)
import esphome.config_validation as cv
from esphome.const import CONF_DISPLAY_ID, CONF_ID, CONF_ROTATION
from esphome.core import CORE
from esphome.coroutine import CoroPriority, coroutine_with_priority
import esphome.final_validate as fv

CODEOWNERS = ["@youkorr"]
DEPENDENCIES = ["esp32", "lvgl", "psram"]
DOMAIN = "lvgl_ortho"

# Pin the independently validated standalone v0.3.0-rc.2 source.
# Keep this immutable even when newer registry versions become available.
ORTHO_REVISION = "ea4f066c009cacae1466cf01e1318806cb125907"

lvgl_ortho_ns = cg.esphome_ns.namespace("lvgl_ortho")
LvglOrtho = lvgl_ortho_ns.class_("LvglOrtho", cg.Component)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(LvglOrtho),
            cv.Optional(CONF_DISPLAY_ID): cv.use_id(display.Display),
            cv.Required(CONF_ROTATION): cv.one_of(90, 180, 270, int=True),
            cv.Optional("ppa", default=True): cv.boolean,
            cv.Optional("cores", default=1): cv.int_range(min=1, max=2),
            cv.Optional("native_dsi", default=False): cv.boolean,
            cv.Optional("native_optimized", default=False): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    only_on_variant(supported=[VARIANT_ESP32P4]),
)


# Matrix rotation in this pinned renderer is limited to orthogonal display rotation.
# Check declarative styles, animations and update actions, including legacy aliases.
_UNSUPPORTED_TRANSFORMS = {
    "transform_rotation",
    "transform_scale",
    "transform_scale_x",
    "transform_scale_y",
    "transform_skew_x",
    "transform_skew_y",
    "transform_angle",
    "transform_zoom",
}


def _validate_lvgl_options(value, in_lvgl=False):
    if isinstance(value, dict):
        in_lvgl = in_lvgl or value.get("platform") == "lvgl"
        for key, child in value.items():
            if (
                key == "lvgl.pause"
                and isinstance(child, dict)
                and child.get("show_snow", False) is not False
            ):
                raise cv.Invalid("lvgl_ortho does not support show_snow")
            if in_lvgl and key == "blur_radius" and child != 0:
                raise cv.Invalid(
                    "lvgl_ortho does not support nonzero or templated blur_radius"
                )
            if (
                in_lvgl
                and key == "indicators"
                and isinstance(child, list)
                and any(isinstance(item, dict) and "image" in item for item in child)
            ):
                raise cv.Invalid("lvgl_ortho does not support meter image indicators")
            if in_lvgl and key in _UNSUPPORTED_TRANSFORMS:
                raise cv.Invalid(f"lvgl_ortho does not support widget {key}")
            _validate_lvgl_options(
                child, in_lvgl or key == "lvgl" or str(key).startswith("lvgl.")
            )
    elif isinstance(value, list):
        for child in value:
            _validate_lvgl_options(child, in_lvgl)


def _final_validate(config):
    version = idf_version()
    if not cv.Version(5, 5, 0) <= version < cv.Version(6, 2, 0):
        raise cv.Invalid("lvgl_ortho requires ESP-IDF >=5.5 and <6.2")
    if config["native_dsi"] and not (
        cv.Version(5, 5, 5) <= version < cv.Version(6, 0, 0)
        or version >= cv.Version(6, 1, 0)
    ):
        raise cv.Invalid("native_dsi requires ESP-IDF 5.5.5+ (5.x) or 6.1+")
    full = fv.full_config.get()
    _validate_lvgl_options(full)
    blocks = full.get("lvgl") or []
    if len(blocks) != 1:
        raise cv.Invalid("lvgl_ortho requires exactly one LVGL instance and display")
    block = blocks[0]
    if block.get("full_refresh"):
        raise cv.Invalid("lvgl_ortho requires full_refresh: false (DIRECT mode)")
    displays = block.get("displays") or []
    if len(displays) != 1:
        raise cv.Invalid("lvgl_ortho requires exactly one LVGL instance and display")
    panel = displays[0]
    if CONF_DISPLAY_ID in config and config[CONF_DISPLAY_ID] != panel:
        raise cv.Invalid("lvgl_ortho display_id must match the LVGL display")
    if CONF_ROTATION in block:
        raise cv.Invalid("Specify rotation only in lvgl_ortho, not lvgl")
    panel_config = full.get_config_for_path(full.get_path_for_id(panel)[:-1])
    if panel_config.get("platform") != "mipi_dsi":
        raise cv.Invalid("lvgl_ortho initially supports only MIPI DSI displays")
    # LVGL may resolve the byte order from the display during final validation.
    byte_order = block.get("byte_order")
    if byte_order is None:
        byte_order = display.get_display_metadata(panel).byte_order
    if byte_order != "little_endian":
        raise cv.Invalid("lvgl_ortho requires little_endian RGB565")
    if panel_config.get(CONF_ROTATION, 0) != 0:
        raise cv.Invalid("Specify rotation only in lvgl_ortho, not display")
    if config["native_optimized"] and (
        not config["native_dsi"] or config["cores"] != 1 or not config["ppa"]
    ):
        raise cv.Invalid("native_optimized requires native_dsi, ppa and cores: 1")
    if config["native_dsi"]:
        if panel_config.get("framebuffers") != 3:
            raise cv.Invalid(
                "native_dsi requires the mipi_dsi display to set framebuffers: 3"
            )
        for key in ("pixel_mode", "color_depth"):
            if str(panel_config.get(key, "")).removesuffix("bit") != "16":
                raise cv.Invalid("native_dsi requires a native RGB565 panel")
        if "lambda" in panel_config or "pages" in panel_config:
            raise cv.Invalid("native_dsi requires exclusive LVGL display ownership")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


@coroutine_with_priority(CoroPriority.FINAL)
async def to_code(config):
    add_idf_component(
        name="youkorr/lv_draw_ortho",
        repo="https://github.com/youkorr/ppa-alternative-.git",
        ref=ORTHO_REVISION,
        path="registry/lv_draw_ortho",
    )
    block = CORE.config["lvgl"][0]
    parent = await cg.get_variable(block[CONF_ID])
    panel = await cg.get_variable(block["displays"][0])
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_parent(parent))
    cg.add(var.set_display(panel))
    cg.add(var.set_rotation(config[CONF_ROTATION]))
    cg.add(var.set_ppa(config["ppa"]))
    cg.add(var.set_cores(config["cores"]))
    cg.add_define("USE_LVGL_ORTHO")
    if config["native_dsi"]:
        cg.add_define("USE_LVGL_ORTHO_NATIVE_DSI")
        cg.add(var.set_native_dsi(panel))
