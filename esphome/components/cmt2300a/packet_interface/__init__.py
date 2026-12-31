from esphome.components import packet_interface
from esphome.components.packet_interface.radio_link import (
    new_radio_link,
    radio_link_final_validate,
)
import esphome.config_validation as cv
from esphome.types import ConfigType

from .. import (
    CMT2300A,
    CONF_CMT2300A_ID,
    CONF_PA_POWER,
    CONF_PAYLOAD_LENGTH,
    CONF_RX_START,
    MAX_PACKET_SIZE,
    CMT2300AListener,
    airtime_settings,
    cmt2300a_ns,
    request_listener_slot,
)

CODEOWNERS = ["@RaHehl"]
DEPENDENCIES = ["cmt2300a"]

CMT2300APacketInterface = cmt2300a_ns.class_(
    "CMT2300APacketInterface", packet_interface.PacketInterface, CMT2300AListener
)

# radio_link_schema() would default to 255 bytes, more than the radio sends
CONFIG_SCHEMA = packet_interface.packet_interface_schema(
    CMT2300APacketInterface,
    MAX_PACKET_SIZE,
    MAX_PACKET_SIZE,
    chooses_reliability_timeout=True,
).extend({cv.GenerateID(CONF_CMT2300A_ID): cv.use_id(CMT2300A)})


def _check(config: ConfigType, radio: ConfigType) -> None:
    if CONF_PA_POWER not in radio:
        raise cv.Invalid(
            f"The radio needs a '{CONF_PA_POWER}', as a link sends packets",
            path=[CONF_CMT2300A_ID],
        )


def _receive_limit(radio: ConfigType) -> int:
    return MAX_PACKET_SIZE


FINAL_VALIDATE_SCHEMA = radio_link_final_validate(
    CONF_CMT2300A_ID,
    CONF_PAYLOAD_LENGTH,
    CONF_RX_START,
    _check,
    _receive_limit,
    airtime_settings,
)


async def to_code(config: ConfigType) -> None:
    request_listener_slot(config[CONF_CMT2300A_ID].id)
    await new_radio_link(config, CONF_CMT2300A_ID, _receive_limit, airtime_settings)
