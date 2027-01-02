"""Build the CMT2300A C++ tests against simulated pins."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        cg.add_define("USE_SPI")
        cg.add_define("USE_SPI_SOFTWARE")
        cg.add_define("USE_SPI_THREE_WIRE")
        cg.add_define("CMT2300A_PACKET_CALLBACK_COUNT", 1)

    manifest.multi_conf = False
    manifest.to_code = to_code
