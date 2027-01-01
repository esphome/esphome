import esphome.codegen as cg
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    async def to_code(config: ConfigType) -> None:
        # The tests make their partitions in C++
        cg.add_define("NOR_FLASH_PARTITION_COUNT", 2)

    # The driver is a storage platform on an SPI bus.
    manifest.dependencies = manifest.dependencies + ["spi", "storage"]
    manifest.to_code = to_code
