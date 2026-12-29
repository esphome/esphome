"""ESP32 Wi-Fi driver helpers shared by the components that use the radio (wifi, espnow); not configured directly."""

from pathlib import Path

from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C2,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32C61,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    VARIANT_ESP32S31,
    add_src_cmake,
    get_esp32_variant,
    idf_version,
    include_builtin_idf_component,
)
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.helpers import get_bool_env
from esphome.types import ConfigType

CODEOWNERS = ["@esphome/core"]
DOMAIN = "esp32_wifi"

# SHA-256 of libnet80211.a for each ESP-IDF version and chip. The driver must never write to its settings table once that
# is in flash, and nothing checks this later. So add a version only after a look at every store in the driver functions
# that use the table, and a test on a RISC-V and an Xtensa board.
CHECKED_LIBRARIES = {
    cv.Version(6, 1, 1): {
        VARIANT_ESP32: "8a991d7240eaf03f6025030cff97693b750ad2c4d741750f95aa3d865b5d1e7c",
        VARIANT_ESP32C2: "61515b96a55e57bf50e3998961d6bc606e64d4d4545d9c5c8e1fa4e8cb3aaaff",
        VARIANT_ESP32C3: "ce1d11b74e544258c206275be6176366a24528e53190dd8fa310f78436791290",
        VARIANT_ESP32C5: "aa2bbe831afe10c6d2f7c353868a64f1bf2c3c6d05264267169944a2368e74be",
        VARIANT_ESP32C6: "41d4130554b441d38820291982d49cf03c812a50ab655ac4aaf8ab29dfd91ddd",
        VARIANT_ESP32C61: "23d2d067cfe4f057950e9c80cb44eb0e2a797bf0bf9f23c498b23d9d5f3e1131",
        VARIANT_ESP32S2: "c18d114a4a070cf36c9b804e4e18ccfb0bb878d900ef8536ddee7fe69af85e51",
        VARIANT_ESP32S3: "04b3b2179877d3fe496c1371758d99b0bb0ea4e4a47369b8ba79160b2a1150c4",
        VARIANT_ESP32S31: "8b20e598dc382af4e1deb50563d77ca930a9944b48a49c75bcaedb26637afb4b",
    },
}

# The table is read from the driver library of this build. The fragment names the word that holds the driver's
# pointer to it: the library has no symbol for that.
_NVS_TABLE_CMAKE = """\
# With this option the driver already keeps the table in PSRAM
if(NOT CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP)
    set(esphome_nvs_script "@SCRIPT@")
    set(esphome_nvs_source "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs_table.cpp")
    idf_component_get_property(esphome_wifi_lib esp_wifi COMPONENT_DIR)
    string(APPEND esphome_wifi_lib "/lib/${IDF_TARGET}/libnet80211.a")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${esphome_wifi_lib}" "${esphome_nvs_script}")
    file(SHA256 "${esphome_wifi_lib}" esphome_wifi_hash)
    if(NOT esphome_wifi_hash STREQUAL "@SHA256@")
        set(esphome_nvs_result "unknown Wi-Fi library")
    else()
        idf_build_get_property(esphome_python PYTHON)
        execute_process(
            COMMAND "${esphome_python}" "${esphome_nvs_script}" "${CMAKE_OBJDUMP}" "${esphome_wifi_lib}"
                "${CONFIG_ESP_WIFI_SOFTAP_SUPPORT}"
            RESULT_VARIABLE esphome_nvs_result OUTPUT_VARIABLE esphome_nvs_table ERROR_VARIABLE esphome_nvs_error)
    endif()
    if(NOT esphome_nvs_result EQUAL 0)
        message(@SEVERITY@ "Wi-Fi settings table stays in RAM: ${esphome_nvs_result} ${esphome_nvs_error}")
    else()
        # Unlike WRITE this leaves an unchanged file alone, so that nothing is linked again
        file(CONFIGURE OUTPUT "${esphome_nvs_source}" CONTENT "${esphome_nvs_table}" @ONLY)
        file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf" CONTENT "\\
[mapping:esphome_wifi_nvs]
archive: libnet80211.a
entries:
    ieee80211_nvs:g_wifi_nvs_cfg (default);
        bss -> dram0_bss ALIGN(4) SURROUND(esphome_wifi_nvs_cfg)
")
        # Not __ldgen_add_fragment_files(), which splits a path at its spaces
        idf_build_set_property(__LDGEN_FRAGMENT_FILES "${CMAKE_CURRENT_BINARY_DIR}/esphome_wifi_nvs.lf" APPEND)
        target_sources(${COMPONENT_LIB} PRIVATE "${esphome_nvs_source}")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE USE_ESP32_WIFI_NVS_TABLE)
        target_link_options(${COMPONENT_LIB} PUBLIC "-Wl,--undefined=__wrap_wifi_nvs_init"
            "-Wl,--wrap=wifi_nvs_init" "-Wl,--wrap=wifi_nvs_deinit")
    endif()
endif()
"""


def _use_flash_nvs_table() -> None:
    """Let the Wi-Fi driver read its settings table of more than 4 kB from flash instead of keeping it in RAM."""
    library = CHECKED_LIBRARIES.get(idf_version(), {}).get(get_esp32_variant())
    if not CORE.using_toolchain_esp_idf or library is None:
        return
    script = Path(__file__).parent / "make_nvs_table.py"
    # Our own test builds fail when the table goes unused, a user's build only says so
    severity = "FATAL_ERROR" if get_bool_env("ESPHOME_LDGEN_STRICT") else "WARNING"
    add_src_cmake(
        _NVS_TABLE_CMAKE.replace("@SCRIPT@", script.as_posix())
        .replace("@SEVERITY@", severity)
        .replace("@SHA256@", library)
    )


async def to_code(config: ConfigType) -> None:
    include_builtin_idf_component("esp_wifi")
    _use_flash_nvs_table()
