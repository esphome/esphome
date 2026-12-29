"""ESP32 Wi-Fi driver helpers shared by the components that use the radio (wifi, espnow); not configured directly."""

from pathlib import Path
import re

from esphome.components.esp32 import (
    VARIANT_ESP32C3,
    add_src_cmake,
    get_esp32_variant,
    idf_version,
    include_builtin_idf_component,
)
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "esp32_wifi"

# Made by script/generate_wifi_nvs_table.py
NVS_TABLE_HEADER = Path(__file__).parent / "nvs_table_esp32c3.h"

# The table is only used with the library it was made from. The fragment names the word that holds the driver's
# pointer to it: the library has no symbol for that. The first configure pass may not have the library's target yet.
_NVS_TABLE_CMAKE = """\
if(TARGET esp_wifi_net80211)
    get_target_property(esphome_wifi_lib esp_wifi_net80211 IMPORTED_LOCATION)
    file(SHA256 "${esphome_wifi_lib}" esphome_wifi_sha256)
    if(NOT esphome_wifi_sha256 STREQUAL "@SHA256@")
        message(@SEVERITY@ "Wi-Fi settings table stays in RAM: unknown ${esphome_wifi_lib}")
    elseif(NOT COMMAND __ldgen_add_fragment_files)
        message(@SEVERITY@ "Wi-Fi settings table stays in RAM: no __ldgen_add_fragment_files")
    else()
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf" CONTENT "\\
[mapping:esphome_wifi_nvs]
archive: libnet80211.a
entries:
    ieee80211_nvs:g_wifi_nvs_cfg (default);
        bss -> dram0_bss SURROUND(esphome_wifi_nvs_cfg)
")
        __ldgen_add_fragment_files("${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE USE_ESP32_WIFI_NVS_TABLE)
        target_link_options(${COMPONENT_LIB} PUBLIC "-Wl,--undefined=__wrap_wifi_nvs_init"
            "-Wl,--wrap=wifi_nvs_init" "-Wl,--wrap=wifi_nvs_deinit")
    endif()
endif()
"""


def nvs_table_source() -> tuple[cv.Version, str]:
    """Return the ESP-IDF version and the library hash that the settings table was made from."""
    text = NVS_TABLE_HEADER.read_text(encoding="utf-8")
    version = re.search(r"^// ESP-IDF (\S+)$", text, re.MULTILINE)[1]
    sha256 = re.search(r"SHA-256 ([0-9a-f]{64})$", text, re.MULTILINE)[1]
    return cv.Version.parse(version), sha256


def _use_flash_nvs_table() -> None:
    """Let the Wi-Fi driver read its 4.7 kB settings table from flash instead of keeping it in RAM."""
    if not CORE.using_toolchain_esp_idf or get_esp32_variant() != VARIANT_ESP32C3:
        return
    version, sha256 = nvs_table_source()
    if idf_version() == version:
        # A test build fails when the table goes unused, a user's build only says so
        severity = "FATAL_ERROR" if CORE.testing_mode else "WARNING"
        add_src_cmake(
            _NVS_TABLE_CMAKE.replace("@SHA256@", sha256).replace("@SEVERITY@", severity)
        )


async def to_code(config: ConfigType) -> None:
    include_builtin_idf_component("esp_wifi")
    _use_flash_nvs_table()
