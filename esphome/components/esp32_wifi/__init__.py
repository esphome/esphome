"""ESP32 Wi-Fi driver helpers shared by the components that use the radio (wifi, espnow); not configured directly."""

from pathlib import Path

from esphome.components.esp32 import (
    add_src_cmake,
    get_esp32_variant,
    idf_version,
    include_builtin_idf_component,
)
from esphome.components.esp32.const import NO_WIFI_VARIANTS
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "esp32_wifi"

# The table is read from the driver library of this build. The fragment names the word that holds the driver's
# pointer to it: the library has no symbol for that.
_NVS_TABLE_CMAKE = """\
# With this option the driver already keeps the table in PSRAM
if(NOT CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP)
    set(esphome_nvs_script "@SCRIPT@")
    set(esphome_nvs_source "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs_table.cpp")
    set(esphome_nvs_error "")
    idf_component_get_property(esphome_wifi_lib esp_wifi COMPONENT_DIR)
    string(APPEND esphome_wifi_lib "/lib/${IDF_TARGET}/libnet80211.a")
    if(NOT COMMAND __ldgen_add_fragment_files)
        set(esphome_nvs_error "no __ldgen_add_fragment_files")
    endif()
    if(NOT esphome_nvs_error)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${esphome_wifi_lib}" "${esphome_nvs_script}")
        idf_build_get_property(esphome_python PYTHON)
        if(CONFIG_ESP_WIFI_SOFTAP_SUPPORT)
            set(esphome_softap 1)
        else()
            set(esphome_softap 0)
        endif()
        execute_process(
            COMMAND "${esphome_python}" "${esphome_nvs_script}" "${CMAKE_OBJDUMP}" "${esphome_wifi_lib}"
                "${esphome_softap}" "${esphome_nvs_source}"
            RESULT_VARIABLE esphome_nvs_result OUTPUT_VARIABLE esphome_nvs_error ERROR_VARIABLE esphome_nvs_error)
        if(NOT esphome_nvs_result EQUAL 0)
            set(esphome_nvs_error "${esphome_nvs_result} ${esphome_nvs_error}")
        endif()
    endif()
    if(esphome_nvs_error)
        message(@SEVERITY@ "Wi-Fi settings table stays in RAM: ${esphome_nvs_error}")
    else()
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf" CONTENT "\\
[mapping:esphome_wifi_nvs]
archive: libnet80211.a
entries:
    ieee80211_nvs:g_wifi_nvs_cfg (default);
        bss -> dram0_bss SURROUND(esphome_wifi_nvs_cfg)
")
        __ldgen_add_fragment_files("${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf")
        target_sources(${COMPONENT_LIB} PRIVATE "${esphome_nvs_source}")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE USE_ESP32_WIFI_NVS_TABLE)
        target_link_options(${COMPONENT_LIB} PUBLIC "-Wl,--undefined=__wrap_wifi_nvs_init"
            "-Wl,--wrap=wifi_nvs_init" "-Wl,--wrap=wifi_nvs_deinit")
    endif()
endif()
"""


def _use_flash_nvs_table() -> None:
    """Let the Wi-Fi driver read its settings table of more than 4 kB from flash instead of keeping it in RAM."""
    if (
        not CORE.using_toolchain_esp_idf
        or get_esp32_variant() in NO_WIFI_VARIANTS
        # Older versions are not tested; the linker script tool of ESP-IDF 5 does not even read the Wi-Fi library
        or idf_version() < cv.Version(6, 1, 1)
    ):
        return
    script = Path(__file__).parent / "make_nvs_table.py"
    # A test build fails when the table goes unused, a user's build only says so
    severity = "FATAL_ERROR" if CORE.testing_mode else "WARNING"
    add_src_cmake(
        _NVS_TABLE_CMAKE.replace("@SCRIPT@", script.as_posix()).replace(
            "@SEVERITY@", severity
        )
    )


async def to_code(config: ConfigType) -> None:
    include_builtin_idf_component("esp_wifi")
    _use_flash_nvs_table()
