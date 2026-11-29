"""Build the SX127x C++ tests against a software SPI bus, with real logger callbacks."""

import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.components.sx127x import request_listener_slot
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        request_log_listener()
        # The tests register up to two listeners per radio in C++, which no configured transport asks for;
        # keyed like the platform requests, since keyed and unkeyed requests cannot be mixed
        for _ in range(2):
            request_listener_slot("tests")
        # The tests build a software SPI bus in C++, which no configured bus asks for
        cg.add_define("USE_SPI_SOFTWARE")

    manifest.multi_conf = False
    manifest.to_code = to_code
