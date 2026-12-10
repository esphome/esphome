import esphome.codegen as cg
from esphome.components import packet_interface
from esphome.components.packet_interface.radio_link import (
    new_radio_link,
    radio_link_final_validate,
    radio_link_schema,
)
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CONF_LR2021_ID,
    CONF_MODULATION,
    CONF_PAYLOAD_LENGTH,
    CONF_RX_START,
    CONF_SYNC_VALUE,
    LR2021,
    LR2021Listener,
    lr2021_ns,
    request_listener_slot,
)

CODEOWNERS = ["@clydebarrow"]
DEPENDENCIES = ["lr2021"]

LR2021PacketInterface = lr2021_ns.class_(
    "LR2021PacketInterface", packet_interface.PacketInterface, LR2021Listener
)

CONFIG_SCHEMA = radio_link_schema(LR2021PacketInterface, CONF_LR2021_ID, LR2021)


def _check_fsk(config: ConfigType, radio: ConfigType) -> None:
    """Without LoRa, the radio can tell that a packet is arriving only from its sync word, which listen before talk
    needs.
    """
    if radio[CONF_MODULATION] != "LORA" and not radio[CONF_SYNC_VALUE]:
        raise cv.Invalid(
            f"Without LoRa modulation the radio needs a '{CONF_SYNC_VALUE}', so that the link can tell when a packet "
            "is arriving and not send over it",
            path=[CONF_LR2021_ID],
        )


FINAL_VALIDATE_SCHEMA = radio_link_final_validate(
    CONF_LR2021_ID, CONF_PAYLOAD_LENGTH, CONF_RX_START, _check_fsk
)


async def to_code(config: ConfigType) -> None:
    request_listener_slot(await cg.get_variable(config[CONF_LR2021_ID]))
    await new_radio_link(config, CONF_LR2021_ID)
