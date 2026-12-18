import esphome.codegen as cg
from esphome.components import climate_ir
from esphome.types import ConfigType

AUTO_LOAD = ["climate_ir"]

daikin_brc52a61_ns = cg.esphome_ns.namespace("daikin_brc52a61")
DaikinBrc52a61Climate = daikin_brc52a61_ns.class_(
    "DaikinBrc52a61Climate", climate_ir.ClimateIR
)

CONFIG_SCHEMA = climate_ir.climate_ir_with_receiver_schema(DaikinBrc52a61Climate)


async def to_code(config: ConfigType) -> None:
    await climate_ir.new_climate_ir(config)
