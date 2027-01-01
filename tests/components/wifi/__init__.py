from pathlib import Path
import shlex

import esphome.codegen as cg
from esphome.const import CONF_ESPHOME, CONF_INCLUDES
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride

TESTS_DIR = Path(__file__).parent
# Stand-ins for headers of components that need a device
STUBS_DIR = TESTS_DIR.parents[1] / "cpp_unit_stubs"


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # USE_WIFI compiles wifi_component.cpp, which links against the platform hooks that
    # host_hooks.cpp stubs; that file only builds with wifi's own tests
    async def to_code_testing(config: ConfigType) -> None:
        if any(Path(p) == TESTS_DIR for p in CORE.config[CONF_ESPHOME][CONF_INCLUDES]):
            cg.add_define("USE_WIFI")
            cg.add_define("USE_WIFI_AP")
            cg.add_define("WIFI_NETWORK_COUNT", 4)
            # AP plus OTA: Wi-Fi holds its retries while an upload runs
            cg.add_define("USE_OTA")
            cg.add_define("USE_WIFI_NETWORK_LIST_SCAN")
            # loop() fires the connect and AP callbacks only with these
            cg.add_define("USE_WIFI_CONNECT_TRIGGER")
            cg.add_define("USE_WIFI_DISCONNECT_TRIGGER")
            cg.add_define("USE_WIFI_AP_START_TRIGGER")
            cg.add_define("USE_WIFI_AP_STOP_TRIGGER")
            # Two subscribers per list: one callback, one deprecated listener
            for name in ("IP_STATE", "SCAN_RESULTS", "CONNECT_STATE", "POWER_SAVE"):
                cg.add_define(f"USE_WIFI_{name}_LISTENERS")
                cg.add_define(f"ESPHOME_WIFI_{name}_LISTENERS", 2)
            # The Improv BLE paths run against a stand-in: the real component compiles only for ESP32
            cg.add_define("USE_IMPROV_BLE")
            cg.add_build_flag(f"-I{shlex.quote(str(STUBS_DIR))}")

    manifest.to_code = to_code_testing
    # UpdateLock lives in ota_backend.cpp
    manifest.dependencies = manifest.dependencies + ["ota"]
