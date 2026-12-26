import importlib
from pathlib import Path
import pkgutil
import re

from esphome.automation import (
    ApplyCall,
    build_callback_automation,
    build_trigger_callback,
    validate_automation,
)
import esphome.codegen as cg
from esphome.components.const import (
    BYTE_ORDER_BIG,
    CONF_BYTE_ORDER,
    CONF_COLOR_DEPTH,
    CONF_DRAW_ROUNDING,
)
from esphome.components.display import Display, get_display_metadata, validate_rotation
from esphome.components.esp32 import (
    LOOP_TASK_STACK_SIZE_MAX,
    VARIANT_ESP32P4,
    add_idf_component,
    add_idf_sdkconfig_option,
    configured_idf_component,
    get_esp32_variant,
    idf_version,
    loop_task_stack_size,
)
from esphome.components.image import (
    CONF_OPAQUE,
    IMAGE_TYPE,
    ImageBinary,
    ImageGrayscale,
    ImageRGB,
    ImageRGB111,
    ImageRGB565,
    get_image_metadata,
)
from esphome.components.psram import DOMAIN as PSRAM_DOMAIN
from esphome.components.zephyr import zephyr_add_prj_conf_min
import esphome.config_validation as cv
from esphome.const import (
    CONF_BUFFER_SIZE,
    CONF_BUILD_FLAGS,
    CONF_ESPHOME,
    CONF_GROUP,
    CONF_ID,
    CONF_LOG_LEVEL,
    CONF_ON_IDLE,
    CONF_PAGES,
    CONF_PLATFORMIO_OPTIONS,
    CONF_ROTATION,
    CONF_TIMEOUT,
    CONF_TRIGGER_ID,
    CONF_TYPE,
)
from esphome.core import CORE, ID, Lambda
from esphome.cpp_generator import MockObj
from esphome.final_validate import full_config
from esphome.helpers import path_define_flag, write_file_if_changed
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType
from esphome.writer import clean_build
from esphome.yaml_util import load_yaml

from ..lvgl_ortho import DOMAIN as LVGL_ORTHO_DOMAIN
from . import defines as df, lv_validation as lvalid, widgets
from .animation import ANIMATION_SCHEMA, add_animation_triggers, animations_to_code
from .automation import layers_to_code, lvgl_update
from .defines import (
    CONF_ALIGN_TO_LAMBDA_ID,
    CONF_ANIMATIONS,
    LOGGER,
    get_focused_widgets,
    get_lv_images_used,
    get_refreshed_widgets,
)
from .encoders import (
    ENCODERS_CONFIG,
    encoders_to_code,
    get_default_group,
    initial_focus_to_code,
)
from .gradient import GRADIENT_SCHEMA, gradients_to_code
from .keypads import KEYPADS_CONFIG, keypads_to_code
from .lv_validation import lv_bool
from .lvcode import LvContext, LvglComponent, lvgl_static
from .schemas import (
    DISP_BG_SCHEMA,
    FULL_STYLE_SCHEMA,
    SET_STATE_SCHEMA,
    STATE_SCHEMA,
    STYLE_REMAP,
    STYLE_SCHEMA,
    WIDGET_TYPES,
    any_widget_schema,
    apply_style_driven_defines,
    container_schema,
    container_schema_value,
    theme_schema,
)
from .stack import LVGL_IDF_COMPONENT, check_stack_size
from .styles import styles_to_code, theme_to_code
from .touchscreens import touchscreen_schema, touchscreens_to_code
from .trigger import generate_align_tos, generate_triggers
from .types import (
    IdleDetector,
    RotationType,
    lv_font_t,
    lv_group_t,
    lv_lambda_t,
    lv_style_t,
    lvgl_ns,
)
from .widgets import (
    LvScrActType,
    Widget,
    add_widgets,
    get_screen_active,
    set_obj_properties,
)
from .widgets.keyboard import attach_textareas
from .widgets.menu import add_root_back_button_triggers, validate_menu_pages

# Import only what we actually use directly in this file
from .widgets.msgbox import MSGBOX_SCHEMA, msgboxes_to_code
from .widgets.obj import obj_spec  # Used in LVGL_SCHEMA
from .widgets.page import (  # page_spec used in LVGL_SCHEMA
    add_pages,
    generate_page_triggers,
    page_spec,
)

# These style schemas live in .schemas but are imported here so they land in
# this module's namespace, where script/build_language_schema.py registers them
# as *named* schemas and emits `extends` references — instead of inlining the
# ~80-property STYLE_SCHEMA at every widget x part x state, which bloated the
# dumped lvgl schema ~23x (17 MB vs ~750 KB). They are not otherwise used in
# this file; this tuple keeps the imports live (and self-documents why).
_SCHEMA_DUMPER_NAMED_SCHEMAS = (STYLE_SCHEMA, STATE_SCHEMA, SET_STATE_SCHEMA)

# Widget registration happens via WidgetType.__init__ in individual widget files
# The imports below trigger creation of the widget types
# Action registration (lvgl.{widget}.update) happens automatically
# in the WidgetType.__init__ method

for module_info in pkgutil.iter_modules(widgets.__path__):
    importlib.import_module(f".widgets.{module_info.name}", package=__package__)

DOMAIN = "lvgl"
DEPENDENCIES = ["display"]
AUTO_LOAD = ["key_provider"]
CODEOWNERS = ["@clydebarrow"]
HELLO_WORLD_FILE = "hello_world.yaml"


# Each top level automation and the define that compiles its slot in
SIMPLE_TRIGGERS = {
    df.CONF_ON_PAUSE: "USE_LVGL_PAUSE_TRIGGER",
    df.CONF_ON_RESUME: "USE_LVGL_RESUME_TRIGGER",
    df.CONF_ON_DRAW_START: "USE_LVGL_DRAW_START_TRIGGER",
    df.CONF_ON_DRAW_END: "USE_LVGL_DRAW_END_TRIGGER",
    df.CONF_ON_LANDSCAPE: "USE_LVGL_ORIENTATION_TRIGGER",
    df.CONF_ON_PORTRAIT: "USE_LVGL_ORIENTATION_TRIGGER",
}

_IDLE_WHEN = ApplyCall(
    "{}->check({parent}, {})",
    ((CONF_TRIGGER_ID, IdleDetector.operator("ptr")), (CONF_TIMEOUT, cg.uint32)),
)


def as_macro(macro, value):
    if value is None:
        return f"#define {macro}"
    return f"#define {macro} {value}"


LVGL_VERSION = "9.6.1"
LV_CONF_FILENAME = "lv_conf.h"
LV_CONF_H_FORMAT = """\
#pragma once
{}
"""


def generate_lv_conf_h():
    # Get all possible LV_ config defines based on the widgets used in the config, and the standard LVGL options
    all_defines = set(
        df.LV_DEFINES + tuple(f"LV_USE_{w.upper()}" for w in WIDGET_TYPES)
    )
    esphome_config = CORE.config[CONF_ESPHOME]
    # User build flags come from esphome->build_flags and from the deprecated
    # esphome->platformio_options->build_flags (a string or a list).
    # Remove before 2026.12.0

    pio_build_flags = esphome_config.get(CONF_PLATFORMIO_OPTIONS, {}).get(
        CONF_BUILD_FLAGS, []
    )
    if not isinstance(pio_build_flags, list):
        pio_build_flags = [pio_build_flags]
    build_flags = [*esphome_config.get(CONF_BUILD_FLAGS, []), *pio_build_flags]
    # Extract define names from build flags like '-DLV_USE_CHART=1', '-D LV_USE_CHART',
    # or multiple defines in one string.
    define_pattern = r'-D\s*([A-Z_][A-Z0-9_]*)(?:=[^\s\'"\]]*)?'
    defines_from_flags = {
        m.group(1) for flag in build_flags for m in re.finditer(define_pattern, flag)
    }

    # Get the defines that are actually used based on the config,
    lv_defines = df.get_defines()
    clashes = defines_from_flags & lv_defines.keys()
    if clashes:
        LOGGER.warning(
            "Some defines are set both by ESPHome build flags and by LVGL configuration which may lead to unexpected behavior: %s",
            sorted(clashes),
        )
    unused_defines = all_defines - lv_defines.keys() - defines_from_flags

    # Create the content of lv_conf.h with the used defines set to their value, and the unused defines disabled
    definitions = [as_macro(m, v) for m, v in lv_defines.items()] + [
        as_macro(m, "0") for m in unused_defines
    ]
    definitions.sort()
    return LV_CONF_H_FORMAT.format("\n".join(definitions))


def multi_conf_validate(configs: list[dict]):
    displays = [config[df.CONF_DISPLAYS] for config in configs]
    # flatten the display list
    display_list = [disp for disps in displays for disp in disps]
    if len(display_list) != len(set(display_list)):
        raise cv.Invalid("A display ID may be used in only one LVGL instance")
    for config in configs:
        for item in (df.CONF_ENCODERS, df.CONF_KEYPADS):
            for enc in config.get(item, ()):
                if CONF_GROUP not in enc:
                    raise cv.Invalid(
                        f"'{item}' must have an explicit group set when using multiple LVGL instances"
                    )
    # The hidden styles a `theme:` block creates are tracked in a single map shared
    # by all LVGL instances (keyed only by widget type, not by instance), so a
    # second instance's `theme:` would silently lose to whichever instance is
    # processed first instead of doing what its config implies.
    themed_configs = sum(
        1 for config in configs if config.get(df.CONF_THEME) is not None
    )
    if themed_configs > 1:
        raise cv.Invalid(
            "'theme' may only be set on one LVGL instance when using multiple LVGL "
            "instances -- combine both themes into a single instance's 'theme:' block"
        )
    base_config = configs[0]
    for config in configs[1:]:
        for item in (
            CONF_LOG_LEVEL,
            CONF_COLOR_DEPTH,
            CONF_BYTE_ORDER,
            df.CONF_TRANSPARENCY_KEY,
            df.CONF_DEBUG_OUTLINE,
        ):
            if base_config[item] != config[item]:
                raise cv.Invalid(
                    f"Config item '{item}' must be the same for all LVGL instances"
                )


def final_validation(config_list):
    global_config = full_config.get()
    if LVGL_ORTHO_DOMAIN in global_config and df.get_options().get(CONF_ROTATION):
        raise cv.Invalid("lvgl_ortho does not support runtime LVGL rotation")
    # Resolve byte_order from display metadata before multi-config validation
    for config in config_list:
        metas = [get_display_metadata(disp) for disp in config[df.CONF_DISPLAYS]]
        if any(m.has_writer for m in metas):
            raise cv.Invalid(
                "Using lambda:, pages:, auto_clear_enabled: true, or show_test_card: true in display config is not compatible with LVGL"
            )
        if any(m.rotation != 0 for m in metas):
            raise cv.Invalid(
                "use of 'rotation' in the display config is not compatible with LVGL, please set rotation in the LVGL config instead"
            )
        config[CONF_DRAW_ROUNDING] = max(
            [m.draw_rounding for m in metas] + [config[CONF_DRAW_ROUNDING]]
        )
        display_byte_orders = {
            m.byte_order for m in metas if m.byte_order is not cv.UNDEFINED
        }
        if len(display_byte_orders) > 1:
            raise cv.Invalid(
                "All displays configured for an LVGL instance must use the same byte_order"
            )
        if display_byte_orders:
            display_order = next(iter(display_byte_orders))
            if CONF_BYTE_ORDER in config:
                if config[CONF_BYTE_ORDER] != display_order:
                    raise cv.Invalid(
                        "LVGL byte order must match the display byte order",
                        [CONF_BYTE_ORDER],
                    )
            else:
                config[CONF_BYTE_ORDER] = display_order
        if CONF_BYTE_ORDER not in config:
            config[CONF_BYTE_ORDER] = BYTE_ORDER_BIG

        if (pages := config.get(CONF_PAGES)) and all(p[df.CONF_SKIP] for p in pages):
            raise cv.Invalid("At least one page must not be skipped")
        buffer_frac = config[CONF_BUFFER_SIZE]
        if CORE.is_esp32 and buffer_frac > 0.5 and PSRAM_DOMAIN not in global_config:
            df.LOGGER.warning("buffer_size: may need to be reduced without PSRAM")

    if len(config_list) != 1:
        multi_conf_validate(config_list)

    if CORE.is_esp32:
        check_stack_size(
            config_list,
            LVGL_VERSION,
            configured_idf_component(LVGL_IDF_COMPONENT),
            loop_task_stack_size(),
            LOOP_TASK_STACK_SIZE_MAX,
        )

    for img in get_lv_images_used():
        path = global_config.get_path_for_id(img.id)[:-1]
        # An image nested in another platform (sendspin's current_image) takes its type from the parent
        while path:
            image_conf = global_config.get_config_for_path(path)
            if isinstance(image_conf, dict) and CONF_TYPE in image_conf:
                break
            path = path[:-1]
        else:
            continue
        if IMAGE_TYPE.get(image_conf[CONF_TYPE]) is ImageRGB111:
            raise cv.FinalExternalInvalid(
                f"Image '{img}': LVGL does not support RGB111 images, use RGB565 or RGB instead",
                path + [CONF_TYPE],
            )
    for w in get_focused_widgets():
        path = global_config.get_path_for_id(w)
        widget_conf = global_config.get_config_for_path(path[:-1])
        if df.CONF_ADJUSTABLE in widget_conf and not widget_conf[df.CONF_ADJUSTABLE]:
            raise cv.Invalid(
                "A non adjustable arc may not be focused",
                path,
            )
    for w in get_refreshed_widgets():
        path = global_config.get_path_for_id(w)
        widget_conf = global_config.get_config_for_path(path[:-1])
        if not any(isinstance(v, (Lambda, dict)) for v in widget_conf.values()):
            raise cv.Invalid(
                f"Widget '{w}' does not have any dynamic properties to refresh",
            )
    # Do per-widget type final validation for update actions
    for widget_type, update_configs in df.get_updated_widgets().items():
        for conf in update_configs:
            for id_conf in conf.get(CONF_ID, ()):
                name = id_conf[CONF_ID]
                path = global_config.get_path_for_id(name)
                widget_conf = global_config.get_config_for_path(path[:-1])
                widget_type.final_validate(name, conf, widget_conf, path[1:])
    validate_menu_pages(global_config)


async def to_code(configs):
    config_0 = configs[0]
    # Global configuration
    if CORE.is_esp32:
        # Skip compiling lvgl examples
        add_idf_sdkconfig_option("CONFIG_LV_BUILD_EXAMPLES", False)
        add_idf_sdkconfig_option("CONFIG_LV_BUILD_DEMOS", False)
        # Match LV_USE_STDLIB_MALLOC in lv_conf.h. This also drops the builtin malloc
        # options, which LVGL 9.5 builds leave set to deprecated values.
        add_idf_sdkconfig_option("CONFIG_LV_USE_CUSTOM_MALLOC", True)
        if get_esp32_variant() == VARIANT_ESP32P4:
            add_idf_sdkconfig_option("CONFIG_LV_DRAW_BUF_ALIGN", 64)
            # The LVGL PPA driver uses cache functions added in ESP-IDF 6.0
            if LVGL_ORTHO_DOMAIN not in CORE.config and idf_version() >= cv.Version(
                6, 0, 0
            ):
                df.add_define("LV_USE_PPA", "1")
            else:
                df.add_define("LV_USE_PPA", "0")
            df.add_define("LV_DRAW_BUF_ALIGN", "64")
        else:
            df.add_define("LV_DRAW_BUF_ALIGN", "32")
        add_idf_component(name=LVGL_IDF_COMPONENT, ref=LVGL_VERSION)
    else:
        df.add_define("LV_DRAW_BUF_ALIGN", "1")
        cg.add_library("lvgl/lvgl", LVGL_VERSION)
        if CORE.using_zephyr:
            # LVGL draws from the main thread, and its 2 KB default overflows while
            # rendering
            zephyr_add_prj_conf_min("MAIN_STACK_SIZE", 4096)
    df.add_define("LV_DRAW_BUF_STRIDE_ALIGN", "1")
    df.add_define("LV_USE_DRAW_SW", "1")
    # LVGL 9.6 rejects 0 here unless tiled rendering is disabled
    df.add_define("LV_DRAW_SW_DRAW_UNIT_CNT", "1")
    df.add_define("LV_USE_STDLIB_SPRINTF", "LV_STDLIB_CLIB")
    df.add_define("LV_USE_STDLIB_STRING", "LV_STDLIB_CLIB")
    df.add_define("LV_USE_STDLIB_MALLOC", "LV_STDLIB_CUSTOM")
    df.add_define("LV_DEF_REFR_PERIOD", "16")
    cg.add_define("USE_LVGL")
    # suppress default enabling of extra widgets
    # cg.add_define("LV_KCONFIG_PRESENT")
    # Always enable - lots of things use it.
    df.add_define("LV_DRAW_SW_COMPLEX", "1")

    df.add_define(
        "LV_LOG_LEVEL",
        f"LV_LOG_LEVEL_{df.LV_LOG_LEVELS[config_0[CONF_LOG_LEVEL]]}",
    )
    df.add_define("LV_USE_LOG", "1")
    cg.add_define(
        "LVGL_LOG_LEVEL",
        cg.RawExpression(f"ESPHOME_LOG_LEVEL_{config_0[CONF_LOG_LEVEL]}"),
    )
    # Big-endian displays get LVGL to render directly in swapped byte order
    display_format = (
        "RGB565_SWAPPED" if config_0[CONF_BYTE_ORDER] == BYTE_ORDER_BIG else "RGB565"
    )
    df.add_define("LV_COLOR_FORMAT_DEFAULT", f"LV_COLOR_FORMAT_{display_format}")
    for font in df.get_lv_fonts_used():
        df.add_define(f"LV_FONT_{font.upper()}")
    df.add_define("LV_OBJ_STYLE_CACHE", "1")
    if any(config[df.CONF_CHECK_ARGS] for config in configs):
        df.add_define("LV_USE_CHECK_ARG", "1")
        df.add_define(
            "LV_CHECK_ARG_LOG_MODE",
            f"LV_CHECK_ARG_LOG_MODE_{df.LV_CHECK_ARG_LOG_MODES[config_0[CONF_LOG_LEVEL]]}",
        )
    else:
        df.add_define("LV_USE_CHECK_ARG", "0")
    df.add_define(
        "LV_COLOR_CHROMA_KEY",
        await lvalid.lv_color.process(config_0[df.CONF_TRANSPARENCY_KEY]),
    )
    if not (CORE.using_toolchain_esp_idf or CORE.using_toolchain_sdk_nrf):
        cg.add_build_flag("-Isrc")

    cg.add_global(lvgl_ns.using)
    for font in df.get_esphome_fonts_used():
        await cg.get_variable(font)
    default_font = config_0[df.CONF_DEFAULT_FONT]
    if not lvalid.is_lv_font(default_font):
        df.add_define(
            "LV_FONT_CUSTOM_DECLARE", f"LV_FONT_DECLARE(*{df.DEFAULT_ESPHOME_FONT})"
        )
        globfont_id = ID(
            df.DEFAULT_ESPHOME_FONT,
            True,
            type=lv_font_t.operator("ptr").operator("const"),
        )
        # static=False because LV_FONT_CUSTOM_DECLARE creates an extern declaration
        cg.new_variable(
            globfont_id,
            MockObj(await lvalid.lv_font.process(default_font), "->").get_lv_font(),
            static=False,
        )
        df.add_define("LV_FONT_DEFAULT", df.DEFAULT_ESPHOME_FONT)
    else:
        df.add_define("LV_FONT_DEFAULT", await lvalid.lv_font.process(default_font))
    cg.add(lvgl_static.esphome_lvgl_init())
    default_group = get_default_group(config_0)
    df.get_options()[df.CONF_DEBUG_OUTLINE] = config_0[df.CONF_DEBUG_OUTLINE]

    # Create theme lambdas before any widgets.
    async with LvContext():
        for config in configs:
            await theme_to_code(config)

    for config in configs:
        frac = config[CONF_BUFFER_SIZE]
        if frac >= 0.75:
            frac = 1
        elif frac >= 0.375:
            frac = 2
        elif frac > 0.19:
            frac = 4
        elif frac != 0:
            frac = 8
        displays = [
            await cg.get_variable(display) for display in config[df.CONF_DISPLAYS]
        ]
        rotation_type = RotationType.ROTATION_UNUSED
        # options will have CONF_ROTATION true if rotation is changed in an automation.
        if CONF_ROTATION in config or df.get_options().get(CONF_ROTATION) is True:
            if all(
                get_display_metadata(disp).has_hardware_rotation for disp in displays
            ):
                rotation_type = RotationType.ROTATION_HARDWARE
                df.LOGGER.info("LVGL will use hardware rotation via display driver")
            else:
                rotation_type = RotationType.ROTATION_SOFTWARE
                if CORE.is_esp32 and get_esp32_variant() == VARIANT_ESP32P4:
                    df.LOGGER.info("LVGL will use software rotation (PPA accelerated)")
                else:
                    df.LOGGER.info("LVGL will use software rotation")
        lv_component = await cg.new_component(
            config,
            displays,
            frac,
            config[df.CONF_FULL_REFRESH],
            config[CONF_DRAW_ROUNDING],
            config[df.CONF_RESUME_ON_INPUT],
            config[df.CONF_UPDATE_WHEN_DISPLAY_IDLE],
            rotation_type,
        )
        if LVGL_ORTHO_DOMAIN in CORE.config:
            cg.add(lv_component.set_ortho_pending())
        if rotation := config.get(CONF_ROTATION):
            cg.add(lv_component.set_rotation(rotation))
        if paused := config[df.CONF_PAUSED]:
            cg.add(lv_component.set_paused(paused, False))
        if refr_time := config.get(df.CONF_REFRESH_INTERVAL):
            cg.add(lv_component.set_refresh_interval(refr_time.total_milliseconds))
        Widget.create(config[CONF_ID], lv_component, LvScrActType(), config)

        lv_scr_act = get_screen_active(lv_component)
        async with LvContext():
            cg.add(lv_component.set_big_endian(config[CONF_BYTE_ORDER] == "big_endian"))
            await touchscreens_to_code(lv_component, config)
            await encoders_to_code(lv_component, config, default_group)
            await keypads_to_code(lv_component, config, default_group)
            await gradients_to_code(config)
            await styles_to_code(config)
            await set_obj_properties(lv_scr_act, config)
            await add_widgets(lv_scr_act, config)
            await add_pages(lv_component, config)
            await layers_to_code(lv_component, config)
            await lvgl_update(lv_component, config)
            await msgboxes_to_code(lv_component, config)
            await animations_to_code(config.get(CONF_ANIMATIONS, []))

    async with LvContext():
        # Local import to avoid circularity
        from .widgets.lv_list import finish_list_triggers

        await finish_list_triggers()
        await generate_triggers()
        await add_root_back_button_triggers()
        await generate_align_tos(configs[0])
        await attach_textareas()
        for config in configs:
            lv_component = await cg.get_variable(config[CONF_ID])
            await add_animation_triggers(config.get(CONF_ANIMATIONS, []))
            await generate_page_triggers(config)
            await initial_focus_to_code(config)
            for conf in config.get(CONF_ON_IDLE, ()):
                cg.add_define("USE_LVGL_IDLE_TRIGGER")
                # The detector must exist before the automation that names it is built
                cg.new_Pvariable(conf[CONF_TRIGGER_ID])
                await build_callback_automation(
                    lv_component,
                    "add_on_idle_callback",
                    [],
                    conf,
                    when=_IDLE_WHEN,
                )
            for trigger_name, define in SIMPLE_TRIGGERS.items():
                if conf := config.get(trigger_name):
                    cg.add_define(define)
                    callback = await build_trigger_callback([], conf, [])
                    cg.add(getattr(lv_component, f"set_{trigger_name}")(callback))

    # This must be done after all widgets are created
    styles_used = df.get_styles_used()
    apply_style_driven_defines(styles_used)
    for use in df.get_lv_uses():
        df.add_define(f"LV_USE_{use.upper()}")
        cg.add_define(f"USE_LVGL_{use.upper()}")

    if configs[0].get(df.CONF_THEME, {}).get(df.CONF_DARK_MODE):
        df.add_define("LV_THEME_DEFAULT_DARK", "1")

    # The display buffer format is always needed, RGB565 is used by canvas buffers and
    # ARGB8888 for layer blending
    lv_image_formats = {"RGB565", display_format, "ARGB8888"}

    for image_id in get_lv_images_used():
        await cg.get_variable(image_id)
        metadata = get_image_metadata(image_id.id)
        image_type = IMAGE_TYPE[metadata.image_type]
        transparent = metadata.transparency != CONF_OPAQUE
        if image_type == ImageBinary:
            lv_image_formats.add("I1")
        if image_type == ImageGrayscale:
            lv_image_formats.add("A8")
        if image_type == ImageRGB565:
            lv_image_formats.add("RGB565A8" if transparent else "RGB565")
        if image_type == ImageRGB:
            lv_image_formats.add("ARGB8888" if transparent else "RGB888")
    if df.is_defined("LV_GRADIENT_MAX_STOPS"):
        lv_image_formats.add("RGB888")
    for fmt in lv_image_formats:
        df.add_define(f"LV_DRAW_SW_SUPPORT_{fmt}", "1")

    if LVGL_ORTHO_DOMAIN in CORE.config:
        df.add_define("LV_USE_FLOAT", "1")
        df.add_define("LV_USE_MATRIX", "1")
        df.add_define("LV_DRAW_TRANSFORM_USE_MATRIX", "1")
        ortho_config = CORE.config[LVGL_ORTHO_DOMAIN]
        if ortho_config["cores"] == 2:
            df.add_define("LV_USE_OS", "LV_OS_FREERTOS")
        elif ortho_config.get("native_optimized", False):
            # Historical target30 profile: these caches are shared, so this
            # is limited to one synchronous LVGL software render context.
            df.add_define("LV_USE_OS", "LV_OS_NONE")
            df.add_define("LV_DRAW_SW_SHADOW_CACHE_SIZE", "48")
            df.add_define("LV_DRAW_ORTHO_COMPACT_JOBS", "1")
            df.add_define("LV_DRAW_ORTHO_COMPACT_GRADIENT", "1")
            df.add_define("LV_USE_PPA_IMG", "0")

    lv_conf_h_file = CORE.relative_src_path(LV_CONF_FILENAME)
    if write_file_if_changed(lv_conf_h_file, generate_lv_conf_h()):
        clean_build(clear_pio_cache=False)
    cg.add_build_flag("-DLV_CONF_H=1")
    cg.add_build_flag(path_define_flag("LV_CONF_PATH", lv_conf_h_file))
    cg.add_build_flag("-DLV_KCONFIG_IGNORE")

    for prop in df.get_remapped_uses():
        df.LOGGER.warning(
            "Property '%s' is deprecated, use '%s' instead", prop, STYLE_REMAP[prop]
        )
    for warning in df.get_warnings():
        df.LOGGER.warning(warning)


def display_schema(config):
    value = cv.ensure_list(cv.use_id(Display))(config)
    value = value or [cv.use_id(Display)(config)]
    if len(set(value)) != len(value):
        raise cv.Invalid("Display IDs must be unique")
    return value


def add_hello_world(config):
    if df.CONF_WIDGETS not in config and CONF_PAGES not in config:
        df.LOGGER.info(
            "No pages or widgets configured, creating default hello_world page"
        )
        hello_world_path = Path(__file__).parent / HELLO_WORLD_FILE
        config[df.CONF_WIDGETS] = any_widget_schema()(load_yaml(hello_world_path))
    return config


FINAL_VALIDATE_SCHEMA = final_validation

# The options accepted at the top level of an `lvgl:` block, on top of the base
# object schema that `container_schema(obj_spec, ...)` supplies. Held in a
# module-level name (rather than inline) so the schema-extractor wrapper on
# CONFIG_SCHEMA below can hand the language-schema dumper the same composed
# schema the runtime validates against.
LVGL_TOP_LEVEL_SCHEMA = (
    cv.polling_component_schema("1s")
    .extend(
        {
            **cv.indexed_keys(
                df.LV_SCREEN_EVENT_TRIGGERS + df.LV_DISPLAY_EVENT_TRIGGERS,
                validate_automation(),
            ),
            cv.GenerateID(CONF_ID): cv.declare_id(LvglComponent),
            cv.GenerateID(CONF_ALIGN_TO_LAMBDA_ID): cv.declare_id(lv_lambda_t),
            cv.GenerateID(df.CONF_DISPLAYS): display_schema,
            cv.Optional(CONF_COLOR_DEPTH, default=16): cv.one_of(16),
            cv.Optional(df.CONF_DEFAULT_FONT, default="montserrat_14"): lvalid.lv_font,
            cv.Optional(df.CONF_FULL_REFRESH, default=False): cv.boolean,
            cv.Optional(df.CONF_UPDATE_WHEN_DISPLAY_IDLE, default=False): cv.boolean,
            cv.Optional(df.CONF_REFRESH_INTERVAL): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_DRAW_ROUNDING, default=2): cv.positive_int,
            cv.Optional(CONF_BUFFER_SIZE, default=0): cv.percentage,
            cv.Optional(CONF_ROTATION): validate_rotation,
            cv.Optional(CONF_LOG_LEVEL, default="WARN"): cv.one_of(
                *df.LV_LOG_LEVELS, upper=True
            ),
            cv.Optional(df.CONF_CHECK_ARGS, default=False): cv.boolean,
            cv.Optional(CONF_BYTE_ORDER): cv.one_of(
                "big_endian", "little_endian", lower=True
            ),
            cv.Optional(df.CONF_STYLE_DEFINITIONS): cv.ensure_list(
                cv.Schema({cv.Required(CONF_ID): cv.declare_id(lv_style_t)}).extend(
                    FULL_STYLE_SCHEMA
                )
            ),
            cv.Optional(CONF_ON_IDLE): validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(IdleDetector),
                    cv.Required(CONF_TIMEOUT): cv.templatable(
                        cv.positive_time_period_milliseconds
                    ),
                }
            ),
            cv.Optional(CONF_PAGES): cv.ensure_list(container_schema(page_spec)),
            **cv.indexed_keys(SIMPLE_TRIGGERS, validate_automation(single=True)),
            cv.Optional(df.CONF_MSGBOXES): cv.ensure_list(MSGBOX_SCHEMA),
            cv.Optional(df.CONF_ANIMATIONS): cv.ensure_list(ANIMATION_SCHEMA),
            cv.Optional(df.CONF_PAGE_WRAP, default=True): lv_bool,
            cv.Optional(df.CONF_TOP_LAYER): container_schema(obj_spec),
            cv.Optional(df.CONF_BOTTOM_LAYER): container_schema(obj_spec),
            cv.Optional(df.CONF_TRANSPARENCY_KEY, default=0x000400): lvalid.lv_color,
            cv.Optional(df.CONF_THEME): theme_schema,
            cv.Optional(df.CONF_GRADIENTS): GRADIENT_SCHEMA,
            cv.Optional(df.CONF_TOUCHSCREENS, default=None): touchscreen_schema,
            cv.Optional(df.CONF_ENCODERS, default=None): ENCODERS_CONFIG,
            cv.Optional(df.CONF_KEYPADS, default=None): KEYPADS_CONFIG,
            cv.GenerateID(df.CONF_DEFAULT_GROUP): cv.declare_id(lv_group_t),
            cv.Optional(df.CONF_RESUME_ON_INPUT, default=True): cv.boolean,
            cv.Optional(df.CONF_PAUSED, default=False): cv.boolean,
            cv.Optional(df.CONF_DEBUG_OUTLINE, default=False): cv.boolean,
        }
    )
    .extend(DISP_BG_SCHEMA)
)


def _not_on_esp8266(config: ConfigType) -> ConfigType:
    # ESP8266 does not have enough RAM for LVGL to be practical.
    if CORE.is_esp8266:
        raise cv.Invalid("LVGL is not supported on ESP8266")
    return config


LVGL_SCHEMA = cv.All(
    _not_on_esp8266,
    container_schema(obj_spec, LVGL_TOP_LEVEL_SCHEMA),
    cv.has_at_most_one_key(CONF_PAGES, df.CONF_LAYOUT),
    add_hello_world,
)


@schema_extractor("schema")
def lvgl_config_schema(config):
    """
    Can't use cv.ensure_list here because it converts an empty config to an empty list,
    rather than a default config.
    """
    if config is SCHEMA_EXTRACT:
        # CONFIG_SCHEMA is this callable wrapping `cv.All` over a container_schema
        # closure, so the language-schema dumper can't see the top-level `lvgl:`
        # fields (it would emit an empty schema). Hand it the same composed
        # obj + top-level schema the runtime validates against, plus the
        # `widgets:` key (added per-value by append_layout_schema at runtime, so
        # otherwise invisible to the dumper). Validation of real configs (the
        # branches below) is unchanged.
        return container_schema_value(obj_spec, LVGL_TOP_LEVEL_SCHEMA).extend(
            {cv.Optional(df.CONF_WIDGETS): any_widget_schema()}
        )
    if not config or isinstance(config, dict):
        return [LVGL_SCHEMA(config)]
    return cv.Schema([LVGL_SCHEMA])(config)


CONFIG_SCHEMA = lvgl_config_schema
