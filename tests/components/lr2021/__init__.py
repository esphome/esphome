"""Build the LR2021 C++ unit tests with a software SPI bus."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        # The tests build a software SPI bus in C++, which no configured bus asks for
        cg.add_define("USE_SPI_SOFTWARE")
        cg.add_define("LR2021_LISTENER_COUNT", 2)

    manifest.multi_conf = False
    manifest.to_code = to_code
