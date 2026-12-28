"""Build the LR1110 C++ unit tests against a software SPI bus."""

import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        # The tests build a software SPI bus in C++, which no configured bus asks for
        cg.add_define("USE_SPI_SOFTWARE")
        # Compiles the on_packet slot, which only a config with on_packet asks for
        cg.add_define("USE_LR1110_PACKET_TRIGGER")
        # A test puts the radio to sleep from a log listener
        request_log_listener()

    manifest.multi_conf = False
    manifest.to_code = to_code
