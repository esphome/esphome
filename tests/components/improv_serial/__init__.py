from pathlib import Path
import shlex

import esphome.codegen as cg
from esphome.loader import FileResource
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The RX tests use a UART. The CDC tests reuse the integration fixture's Wi-Fi stub.
    manifest.dependencies = [*manifest.dependencies, "uart"]
    manifest.add_resources(
        FileResource("esphome.components.wifi", "wifi_component.h"),
        FileResource("esphome.components.wifi", "scan_list.h"),
    )

    async def to_code_testing(config: ConfigType) -> None:
        cg.add_define("USE_IMPROV_SERIAL")
        cg.add_define("USE_IMPROV_SERIAL_UART")
        cg.add_define("USE_IMPROV_NEXT_URL")
        fixtures_dir = Path(__file__).parents[2] / "integration" / "fixtures"
        cg.add_build_flag(f"-I{shlex.quote(str(fixtures_dir))}")

    manifest.to_code = to_code_testing
