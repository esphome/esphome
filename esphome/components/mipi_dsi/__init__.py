from dataclasses import dataclass, field

import esphome.codegen as cg
from esphome.core import CORE, ID

CODEOWNERS = ["@clydebarrow"]
DOMAIN = "mipi_dsi"

mipi_dsi_ns = cg.esphome_ns.namespace("mipi_dsi")


@dataclass
class MipiDsiData:
    framebuffer_readback_ids: list[ID] = field(default_factory=list)
    rgb565_transform_ids: list[ID] = field(default_factory=list)
    requested_transform_ids: list[ID] = field(default_factory=list)


def get_data() -> MipiDsiData:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = MipiDsiData()
    return CORE.data[DOMAIN]


def register_display_capabilities(
    display_id: ID, *, readback: bool, transform: bool
) -> None:
    """Record capabilities without collapsing distinct, not-yet-resolved IDs."""
    data = get_data()
    for enabled, ids in (
        (readback, data.framebuffer_readback_ids),
        (transform, data.rgb565_transform_ids),
    ):
        if enabled and not any(
            item is display_id or (item.id is not None and item == display_id)
            for item in ids
        ):
            ids.append(display_id)


async def request_rgb565_transform(display_id: ID) -> None:
    """Enable the display-owned accelerator for a consumer's validated display."""
    data = get_data()
    if display_id not in data.requested_transform_ids:
        data.requested_transform_ids.append(display_id)
        var = await cg.get_variable(display_id)
        cg.add_define("USE_MIPI_DSI_RGB565_OWNED_TRANSFORM")
        cg.add(var.set_rgb565_transform_enabled())
