from esphome import automation
from esphome.automation import maybe_simple_id
import esphome.codegen as cg
from esphome.components import sensor, spi
import esphome.config_validation as cv
from esphome.const import (
    CONF_CURRENT,
    CONF_ID,
    CONF_POWER,
    CONF_VOLTAGE,
    CONF_VOLTAGE_GAIN,
)
from esphome.types import ConfigType

CODEOWNERS = ["@balrog-kun"]
DEPENDENCIES = ["spi"]

cs5460a_ns = cg.esphome_ns.namespace("cs5460a")
CS5460APGAGain = cs5460a_ns.enum("CS5460APGAGain")
PGA_GAIN_OPTIONS = CS5460APGAGain.options("10X", "50X", prefix="CS5460A_PGA_GAIN_")

CS5460AComponent = cs5460a_ns.class_("CS5460AComponent", spi.SPIDevice, cg.Component)

CONF_SAMPLES = "samples"
CONF_PHASE_OFFSET = "phase_offset"
CONF_PGA_GAIN = "pga_gain"
CONF_CURRENT_GAIN = "current_gain"
CONF_CURRENT_HPF = "current_hpf"
CONF_VOLTAGE_HPF = "voltage_hpf"
CONF_PULSE_ENERGY = "pulse_energy"


# Full-scale inputs in V: +-250 mV, or +-50 mV on the current channel with the 50x PGA (DS487F5 3.6)
CURRENT_FULL_SCALE = {"10X": 0.25, "50X": 0.05}
VOLTAGE_FULL_SCALE = 0.25


def _full_scale_power(config: ConfigType) -> float:
    """Power in W at full scale on both channels, positive whatever the sign of the current gain."""
    return (
        CURRENT_FULL_SCALE[config[CONF_PGA_GAIN]]
        * VOLTAGE_FULL_SCALE
        / (abs(config[CONF_CURRENT_GAIN]) * config[CONF_VOLTAGE_GAIN])
    )


def validate_config(config: ConfigType) -> ConfigType:
    pulse_energy = config[CONF_PULSE_ENERGY]

    if config[CONF_CURRENT_GAIN] == 0.0 or config[CONF_VOLTAGE_GAIN] == 0.0:
        raise cv.Invalid("The gains can't be zero")

    full_scale_energy = _full_scale_power(config) / 3600
    max_energy = full_scale_energy / (2**-4)
    min_energy = full_scale_energy / (2**18)
    mech_min_energy = full_scale_energy / 7.8
    if pulse_energy < min_energy or pulse_energy > max_energy:
        raise cv.Invalid(
            "For given current&voltage gains, the pulse energy must be between "
            f"{min_energy} Wh and {max_energy} Wh and in mechanical counter mode "
            f"between {mech_min_energy} Wh and {max_energy} Wh"
        )

    return config


validate_energy = cv.float_with_unit("energy", "(Wh|WH|wh)?", optional_unit=True)

CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(CS5460AComponent),
            cv.Optional(CONF_SAMPLES, default=4000): cv.int_range(min=1, max=0xFFFFFF),
            cv.Optional(CONF_PHASE_OFFSET, default=0): cv.int_range(min=-64, max=63),
            cv.Optional(CONF_PGA_GAIN, default="10X"): cv.enum(
                PGA_GAIN_OPTIONS, upper=True
            ),
            cv.Optional(CONF_CURRENT_GAIN, default=0.001): cv.negative_one_to_one_float,
            cv.Optional(CONF_VOLTAGE_GAIN, default=0.001): cv.zero_to_one_float,
            cv.Optional(CONF_CURRENT_HPF, default=True): cv.boolean,
            cv.Optional(CONF_VOLTAGE_HPF, default=True): cv.boolean,
            cv.Optional(CONF_PULSE_ENERGY, default=10.0): validate_energy,
            cv.Optional(CONF_VOLTAGE): sensor.sensor_schema(
                kind=sensor.VOLTAGE, accuracy_decimals=0
            ),
            cv.Optional(CONF_CURRENT): sensor.sensor_schema(
                kind=sensor.CURRENT, accuracy_decimals=1
            ),
            cv.Optional(CONF_POWER): sensor.sensor_schema(
                kind=sensor.POWER, accuracy_decimals=0
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(spi.spi_device_schema(cs_pin_required=False)),
    validate_config,
)


def _scaling(config: ConfigType) -> tuple[float, float, float, int]:
    """Current, voltage and power per raw register count, and the PULSE_RATE register value.

    Power is read from the Energy register, accumulated over the cycle of `samples`
    conversions, and keeps the sign of the current gain. The Power register holds instantaneous
    power, which swings within each AC cycle; the Energy register averages over the cycle, so
    `samples` should cover a whole number of AC cycles.
    """
    current_gain = config[CONF_CURRENT_GAIN]
    voltage_gain = config[CONF_VOLTAGE_GAIN]
    current_full_scale = CURRENT_FULL_SCALE[config[CONF_PGA_GAIN]]
    power = current_full_scale * VOLTAGE_FULL_SCALE / (current_gain * voltage_gain)
    # EOUT pulses per second at full scale, the register counts in 1/32 Hz
    pulse_freq = _full_scale_power(config) / (config[CONF_PULSE_ENERGY] * 3600)
    return (
        current_full_scale / (abs(current_gain) * 0x1000000),
        VOLTAGE_FULL_SCALE / (voltage_gain * 0x1000000),
        power * 4096 / (config[CONF_SAMPLES] * 0x800000),
        int(pulse_freq * 32 + 0.5),
    )


async def to_code(config: ConfigType) -> None:
    var = await spi.new_spi_component(config)

    cg.add(var.set_samples(config[CONF_SAMPLES]))
    cg.add(var.set_phase_offset(config[CONF_PHASE_OFFSET]))
    cg.add(var.set_pga_gain(config[CONF_PGA_GAIN]))
    cg.add(var.set_gains(config[CONF_CURRENT_GAIN], config[CONF_VOLTAGE_GAIN]))
    cg.add(var.set_hpf_enable(config[CONF_CURRENT_HPF], config[CONF_VOLTAGE_HPF]))
    cg.add(var.set_pulse_energy_wh(config[CONF_PULSE_ENERGY]))
    cg.add(var.set_scaling(*_scaling(config)))

    await sensor.sub_sensors(config, hub=var).each(
        CONF_VOLTAGE, CONF_CURRENT, CONF_POWER
    )


automation.register_apply_action(
    "cs5460a.restart",
    maybe_simple_id(
        {
            cv.Required(CONF_ID): cv.use_id(CS5460AComponent),
        }
    ),
    automation.ApplyCall("restart()"),
)
