"""Build the MCP2515 C++ tests against a software SPI bus, with an emulated chip on it."""

import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        # The tests build a software SPI bus in C++, which no configured bus asks for
        cg.add_define("USE_SPI_SOFTWARE")
        # Both receive paths, as a build with one MCP2515 with and one without interrupt_pin has
        cg.add_define("USE_MCP2515_INTERRUPT")
        cg.add_define("USE_MCP2515_POLLING")

    # mcp2515.cpp is the code of the canbus platform: build it with what the platform depends on
    manifest.dependencies = manifest.dependencies + ["spi", "canbus"]
    manifest.to_code = to_code
