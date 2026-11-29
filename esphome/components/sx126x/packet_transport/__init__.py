import esphome.codegen as cg
from esphome.components.packet_transport import (
    PacketTransport,
    new_packet_transport,
    transport_schema,
)
import esphome.config_validation as cv
from esphome.cpp_types import PollingComponent
from esphome.types import ConfigType

from .. import CONF_SX126X_ID, SX126x, SX126xListener, request_listener_slot, sx126x_ns

SX126xTransport = sx126x_ns.class_(
    "SX126xTransport", PacketTransport, PollingComponent, SX126xListener
)

CONFIG_SCHEMA = transport_schema(SX126xTransport).extend(
    {
        cv.GenerateID(CONF_SX126X_ID): cv.use_id(SX126x),
    }
)


async def to_code(config: ConfigType) -> None:
    var, _ = await new_packet_transport(config)
    await cg.register_parented(var, config[CONF_SX126X_ID])
    request_listener_slot(config[CONF_SX126X_ID].id)
