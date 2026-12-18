import esphome.codegen as cg
from esphome.components import i2c
from esphome.components.const import CONF_P, CONF_PID, CONF_PWM
import esphome.config_validation as cv
from esphome.const import CONF_MAX_SPEED, CONF_MODE, CONF_POSITION, CONF_SPEED
from esphome.core import ID
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@lboue"]
DEPENDENCIES = ["i2c"]
DOMAIN = "m5stack_unit_4encoder_motor"
MULTI_CONF = True

CONF_M5STACK_UNIT_4ENCODER_MOTOR_ID = "m5stack_unit_4encoder_motor_id"
CONF_D = "d"
CONF_ENCODER_MODE = "encoder_mode"
CONF_I = "i"
CONF_SOFT_START = "soft_start"

# motor_1 to motor_4 are the device's channels 0 to 3
MOTOR_KEYS = cv.numbered_keys("motor_{}", 4)

m5stack_unit_4encoder_motor_ns = cg.esphome_ns.namespace("m5stack_unit_4encoder_motor")
M5StackUnit4EncoderMotor = m5stack_unit_4encoder_motor_ns.class_(
    "M5StackUnit4EncoderMotor", i2c.I2CDevice, cg.PollingComponent
)

MotorMode = m5stack_unit_4encoder_motor_ns.enum("MotorMode", is_class=True)
MOTOR_MODES = MotorMode.options(
    CONF_PWM, CONF_POSITION, CONF_SPEED, prefix="MOTOR_MODE_"
)

EncoderMode = m5stack_unit_4encoder_motor_ns.enum("EncoderMode", is_class=True)
ENCODER_MODES = EncoderMode.options("ab", "ba", prefix="ENCODER_MODE_")

# Required: the unit's stored gains are generic defaults, not tuned for the motor wired to it
PID_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_P): cv.uint8_t,
        cv.Required(CONF_I): cv.uint8_t,
        cv.Required(CONF_D): cv.uint8_t,
    }
)

_BASE_MOTOR_SCHEMA = cv.Schema(
    {cv.Optional(CONF_SOFT_START, default=False): cv.boolean}
)

MOTOR_SCHEMA = cv.typed_schema(
    {
        CONF_PWM: _BASE_MOTOR_SCHEMA,
        CONF_SPEED: _BASE_MOTOR_SCHEMA.extend({cv.Required(CONF_PID): PID_SCHEMA}),
        CONF_POSITION: _BASE_MOTOR_SCHEMA.extend(
            {
                cv.Required(CONF_PID): PID_SCHEMA,
                cv.Optional(CONF_MAX_SPEED, default=127): cv.int_range(min=1, max=127),
            }
        ),
    },
    key=CONF_MODE,
    default_type=CONF_PWM,
    lower=True,
)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(M5StackUnit4EncoderMotor),
            cv.Optional(CONF_ENCODER_MODE): cv.enum(ENCODER_MODES, lower=True),
            **cv.indexed_keys(MOTOR_KEYS, MOTOR_SCHEMA),
        }
    )
    .extend(cv.polling_component_schema("1s"))
    .extend(i2c.i2c_device_schema(0x24))
)


def motor_mode(hub_id: ID, motor_key: str) -> str | None:
    """In final validation, the mode of the hub's motor_key, or None when it is not declared."""
    if (motor := fv.get_declaring_config(hub_id).get(motor_key)) is None:
        return None
    return motor[CONF_MODE]


async def to_code(config: ConfigType) -> None:
    motors = [(index, config.get(key)) for index, key in enumerate(MOTOR_KEYS)]
    soft_start_mask = sum(
        1 << index for index, motor in motors if motor and motor[CONF_SOFT_START]
    )
    var = await i2c.new_i2c_component(config, soft_start_mask)
    cg.add_optional(var.set_encoder_mode, config.get(CONF_ENCODER_MODE))
    for index, motor in motors:
        if motor is None:
            continue
        pid = motor.get(CONF_PID, {})
        cg.add(
            var.configure_motor(
                index,
                MOTOR_MODES[motor[CONF_MODE]],
                pid.get(CONF_P, 0),
                pid.get(CONF_I, 0),
                pid.get(CONF_D, 0),
                motor.get(CONF_MAX_SPEED, 0),
            )
        )
