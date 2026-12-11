"""Build the SX127x C++ tests against a software SPI bus, with real logger callbacks."""

import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        request_log_listener()
        # The tests build a software SPI bus in C++, which no configured bus asks for
        cg.add_define("USE_SPI_SOFTWARE")
        # Compiles the on_packet slot, which only a config with on_packet asks for
        cg.add_define("USE_SX127X_PACKET_TRIGGER")
        # No config selects long packets, so the long packet tests build their code this way
        cg.add_define("USE_SX127X_LONG_PACKET")
        cg.add_define("SX127X_LONG_PACKET_BUFFER_SIZE", 1024)

    manifest.multi_conf = False
    manifest.to_code = to_code
