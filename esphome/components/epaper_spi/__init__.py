from collections.abc import Iterable
from dataclasses import dataclass, field
from pathlib import Path

import esphome.codegen as cg
from esphome.core import core_data_accessor

CODEOWNERS = ["@esphome/core"]
DOMAIN = "epaper_spi"

register_enable_pin = cg.slot_list(
    "EPAPER_SPI_ENABLE_PIN_COUNT", "register_enable_pin", DOMAIN
)

# The source file that every model needs.
BASE_SOURCE_FILE = "epaper_spi.cpp"


@dataclass
class EpaperSpiData:
    needed_sources: set[str] = field(default_factory=set)


_get_data = core_data_accessor(DOMAIN, EpaperSpiData)


def register_sources(sources: Iterable[str]) -> None:
    """Record the source files that a configured model's C++ driver class needs."""
    _get_data().needed_sources.update(sources)


def FILTER_SOURCE_FILES() -> list[str]:  # noqa: N802
    """Exclude the driver sources that no configured model needs."""
    if not (needed := _get_data().needed_sources):
        return []
    keep = needed | {BASE_SOURCE_FILE}
    return sorted(
        path.name
        for path in Path(__file__).parent.glob("*.cpp")
        if path.name not in keep
    )
