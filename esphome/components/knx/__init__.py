import re
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import binary_sensor, sensor, socket, switch
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DATA,
    CONF_DELTA,
    CONF_ID,
    CONF_INTERVAL,
    CONF_PORT,
    CONF_SENSOR_ID,
    CONF_VALUE,
)
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType, TemplateArgsType

AUTO_LOAD = ["socket"]
CODEOWNERS = ["@rene-dev"]
DEPENDENCIES = ["network"]
DOMAIN = "knx"

CONF_ADDRESSES_ID = "addresses_id"
CONF_BINARY_SENSOR_ID = "binary_sensor_id"
CONF_COMMAND_ID = "command_id"
CONF_DPT = "dpt"
CONF_EXPOSE = "expose"
CONF_EXPOSE_ID = "expose_id"
CONF_GROUP_ADDRESS = "group_address"
CONF_INDIVIDUAL_ADDRESS = "individual_address"
CONF_IP = "ip"
CONF_KNX_ID = "knx_id"
CONF_LISTEN_GROUP_ADDRESS = "listen_group_address"
CONF_MULTICAST_ADDRESS = "multicast_address"
CONF_ON_SCENE = "on_scene"
CONF_ON_SCENE_LEARN = "on_scene_learn"
CONF_ON_TELEGRAM = "on_telegram"
CONF_READ_ON_BOOT = "read_on_boot"
CONF_SCENE = "scene"
CONF_SEND_ON_BOOT = "send_on_boot"
CONF_SMALL_PAYLOAD = "small_payload"
CONF_STATE_ADDRESS = "state_address"
CONF_SWITCH_ID = "switch_id"

knx_ns = cg.esphome_ns.namespace("knx")
KnxHub = knx_ns.class_("KnxHub", cg.Component)
KnxIpTransport = knx_ns.class_("KnxIpTransport")
KnxExpose = knx_ns.class_("KnxExpose")
KnxSwitchCommand = knx_ns.class_("KnxSwitchCommand")
Telegram = knx_ns.struct("Telegram")
Service = knx_ns.enum("Service", is_class=True)
Dpt = knx_ns.enum("Dpt", is_class=True)

MAX_PAYLOAD = 14

# Main numbers with a codec, and the sub numbers that change the scaling
_DPT_MAIN = (1, 2, 3, 5, 6, 7, 8, 9, 12, 13, 14, 17, 18, 20)
_DPT_SCALED = ((5, 1), (5, 3))

register_listener = cg.slot_list("KNX_LISTENER_COUNT", "register_listener", DOMAIN)
_register_announcer = cg.slot_list("KNX_ANNOUNCER_COUNT", "register_announcer", DOMAIN)


def register_listeners(
    hub: MockObj, addresses: list[int], listener: MockObj, read_on_boot: bool = False
) -> None:
    """Register listener for each address. Only the first address is read on boot."""
    for index, address in enumerate(addresses):
        cg.add(register_listener(hub, address, listener, read_on_boot and index == 0))


def _address(value: Any, separator: str, limits: tuple[int, int, int]) -> list[int]:
    parts = cv.string_strict(value).split(separator)
    if len(parts) != 3 or not all(re.fullmatch(r"\d{1,3}", part) for part in parts):
        example = separator.join("123")
        raise cv.Invalid(f"Expected three numbers like {example}")
    numbers = [int(part) for part in parts]
    for number, limit in zip(numbers, limits, strict=True):
        if number > limit:
            raise cv.Invalid(
                f"{number} is too large, the limits are {separator.join(map(str, limits))}"
            )
    return numbers


def group_address(value: Any) -> int:
    """Validate a three-level group address such as 1/2/3 and return its 16-bit value."""
    main, middle, sub = _address(value, "/", (31, 7, 255))
    if (address := main << 11 | middle << 8 | sub) == 0:
        raise cv.Invalid("0/0/0 is the broadcast address and cannot be used")
    return address


def group_addresses(value: Any) -> list[int]:
    """Validate one group address or a list of them, without duplicates."""
    addresses = cv.All(cv.ensure_list(group_address), cv.Length(min=1))(value)
    if len(set(addresses)) != len(addresses):
        raise cv.Invalid("The same group address is listed twice")
    return addresses


def individual_address(value: Any) -> int:
    """Validate an individual address such as 1.1.250 and return its 16-bit value."""
    area, line, device = _address(value, ".", (15, 15, 255))
    return area << 12 | line << 8 | device


def dpt(value: Any) -> str:
    """Validate a datapoint type such as "9.001" or 9 and return the name of its Dpt value."""
    text = str(value).strip()
    if (match := re.fullmatch(r"(\d{1,3})(?:\.(\d{1,3}))?", text)) is None:
        raise cv.Invalid('Expected a datapoint type like "9.001"')
    main = int(match[1])
    sub = int(match[2]) if match[2] is not None else 0
    if main not in _DPT_MAIN:
        supported = ", ".join(map(str, _DPT_MAIN))
        raise cv.Invalid(
            f"DPT {main} is not supported, use one of {supported} or send raw data"
        )
    if (main, sub) in _DPT_SCALED:
        return f"DPT_{main}_{sub:03d}"
    return f"DPT_{main}"


def dpt_expression(name: str) -> MockObj:
    return getattr(Dpt, name)


def _multicast_address(value: Any) -> Any:
    address = cv.ipv4address(value)
    if not address.is_multicast:
        raise cv.Invalid(f"{value} is not a multicast address")
    return address


def _validate_expose(config: ConfigType) -> ConfigType:
    if CONF_SWITCH_ID in config:
        if CONF_ADDRESS not in config and CONF_STATE_ADDRESS not in config:
            raise cv.Invalid("A switch needs 'address', 'state_address' or both")
        if config.get(CONF_STATE_ADDRESS) in config.get(CONF_ADDRESS, []):
            raise cv.Invalid(
                "'address' and 'state_address' must differ, or the state telegram "
                "would be taken as a command by other devices"
            )
        if CONF_INTERVAL in config and CONF_STATE_ADDRESS not in config:
            raise cv.Invalid("'interval' needs a 'state_address' to send to")
    else:
        if CONF_ADDRESS not in config:
            raise cv.Invalid("'address' is required")
        if len(config[CONF_ADDRESS]) != 1:
            raise cv.Invalid(
                "Only a switch takes several addresses; a state is sent to one",
                path=[CONF_ADDRESS],
            )
        if CONF_STATE_ADDRESS in config:
            raise cv.Invalid("'state_address' only applies to a switch; use 'address'")
    if CONF_SENSOR_ID in config:
        if CONF_DPT not in config:
            raise cv.Invalid("A sensor needs a 'dpt'")
    else:
        for key in (CONF_DPT, CONF_DELTA):
            if key in config:
                raise cv.Invalid(f"'{key}' only applies to a sensor", path=[key])
    return config


_EXPOSE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(CONF_EXPOSE_ID): cv.declare_id(KnxExpose),
            cv.GenerateID(CONF_COMMAND_ID): cv.declare_id(KnxSwitchCommand),
            cv.Optional(CONF_BINARY_SENSOR_ID): cv.use_id(binary_sensor.BinarySensor),
            cv.Optional(CONF_SENSOR_ID): cv.use_id(sensor.Sensor),
            cv.Optional(CONF_SWITCH_ID): cv.use_id(switch.Switch),
            cv.Optional(CONF_ADDRESS): group_addresses,
            cv.Optional(CONF_STATE_ADDRESS): group_address,
            cv.Optional(CONF_DPT): dpt,
            cv.Optional(CONF_DELTA): cv.positive_float,
            cv.Optional(CONF_INTERVAL): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_SEND_ON_BOOT, default=True): cv.boolean,
        }
    ),
    cv.has_exactly_one_key(CONF_BINARY_SENSOR_ID, CONF_SENSOR_ID, CONF_SWITCH_ID),
    _validate_expose,
)


def _scene_trigger_schema() -> Any:
    """Options of on_scene and on_scene_learn. Schema extraction needs a separate object for each."""
    return automation.validate_automation(
        {
            cv.Required(CONF_GROUP_ADDRESS): group_addresses,
            cv.Optional(CONF_SCENE): cv.int_range(min=1, max=64),
        }
    )


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(KnxHub),
            cv.GenerateID(CONF_ADDRESSES_ID): cv.declare_id(cg.uint16),
            cv.Required(CONF_INDIVIDUAL_ADDRESS): individual_address,
            cv.Required(CONF_IP): cv.Schema(
                {
                    cv.GenerateID(): cv.declare_id(KnxIpTransport),
                    cv.Optional(
                        CONF_MULTICAST_ADDRESS, default="224.0.23.12"
                    ): _multicast_address,
                    cv.Optional(CONF_PORT, default=3671): cv.port,
                }
            ),
            cv.Optional(CONF_LISTEN_GROUP_ADDRESS, default=[]): cv.ensure_list(
                group_address
            ),
            cv.Optional(CONF_EXPOSE, default=[]): cv.ensure_list(_EXPOSE_SCHEMA),
            cv.Optional(CONF_ON_TELEGRAM): automation.validate_automation(
                {cv.Optional(CONF_GROUP_ADDRESS): group_address}
            ),
            cv.Optional(CONF_ON_SCENE): _scene_trigger_schema(),
            cv.Optional(CONF_ON_SCENE_LEARN): _scene_trigger_schema(),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "host"]),
    socket.consume_sockets(1, DOMAIN, socket.SocketType.UDP),
)

# Options shared by the entity platforms
LISTENER_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_KNX_ID): cv.use_id(KnxHub),
        cv.Optional(CONF_READ_ON_BOOT, default=False): cv.boolean,
    }
)


async def to_code(config: ConfigType) -> None:
    ip_conf = config[CONF_IP]
    transport = cg.new_Pvariable(
        ip_conf[CONF_ID],
        str(ip_conf[CONF_MULTICAST_ADDRESS]),
        ip_conf[CONF_PORT],
    )
    var = await cg.new_component(config, transport, config[CONF_INDIVIDUAL_ADDRESS])

    if CORE.is_esp32:
        from esphome.components.esp32 import add_idf_sdkconfig_option

        # Routing delivers the traffic of the whole installation; the default of 6 drops bursts.
        # The KNX specification recommends room for at least 30 telegrams.
        add_idf_sdkconfig_option("CONFIG_LWIP_UDP_RECVMBOX_SIZE", 32)

    triggers = config.get(CONF_ON_TELEGRAM, [])
    scene_triggers = [
        (conf, learn)
        for key, learn in ((CONF_ON_SCENE, False), (CONF_ON_SCENE_LEARN, True))
        for conf in config.get(key, [])
    ]
    # A trigger on one address makes that address one of this node's own
    addresses = sorted(
        {
            *config[CONF_LISTEN_GROUP_ADDRESS],
            *(
                conf[CONF_GROUP_ADDRESS]
                for conf in triggers
                if CONF_GROUP_ADDRESS in conf
            ),
            *(a for conf, _ in scene_triggers for a in conf[CONF_GROUP_ADDRESS]),
        }
    )
    if addresses:
        table = cg.static_const_array(config[CONF_ADDRESSES_ID], addresses)
        cg.add(var.set_listen_group_addresses(table, len(addresses)))

    for conf in config[CONF_EXPOSE]:
        await _expose_to_code(var, conf)

    for conf in triggers:
        address = conf.get(CONF_GROUP_ADDRESS)
        await automation.build_callback_automation(
            var,
            "add_on_telegram_callback",
            [
                (cg.uint16, "group_address"),
                (cg.uint16, "source"),
                (Service, "service"),
                (cg.RawExpression("std::span<const uint8_t>"), "data"),
            ],
            conf,
            params=[(Telegram.operator("const").operator("ref"), "telegram")],
            forward=[
                "telegram.destination",
                "telegram.source",
                "telegram.service",
                "std::span<const uint8_t>(telegram.payload, telegram.payload_len)",
            ],
            when=None if address is None else f"telegram.destination == {address}",
        )

    for conf, learn in scene_triggers:
        when = [f"esphome::knx::is_scene(telegram, {str(learn).lower()})"]
        when.append(
            " || ".join(
                f"telegram.destination == {a}" for a in conf[CONF_GROUP_ADDRESS]
            )
        )
        if (scene := conf.get(CONF_SCENE)) is not None:
            when.append(f"esphome::knx::scene_number(telegram) == {scene}")
        await automation.build_callback_automation(
            var,
            "add_on_telegram_callback",
            [(cg.uint8, "scene"), (cg.uint16, "group_address")],
            conf,
            params=[(Telegram.operator("const").operator("ref"), "telegram")],
            forward=["esphome::knx::scene_number(telegram)", "telegram.destination"],
            when=" && ".join(f"({part})" for part in when),
        )


async def _expose_to_code(hub: MockObj, config: ConfigType) -> None:
    if (switch_id := config.get(CONF_SWITCH_ID)) is not None:
        entity = await cg.get_variable(switch_id)
        state_address = config.get(CONF_STATE_ADDRESS)
        if (addresses := config.get(CONF_ADDRESS)) is not None:
            command = cg.new_Pvariable(config[CONF_COMMAND_ID], entity)
            register_listeners(hub, addresses, command)
    else:
        entity = await cg.get_variable(
            config.get(CONF_SENSOR_ID, config.get(CONF_BINARY_SENSOR_ID))
        )
        state_address = config[CONF_ADDRESS][0]
    if state_address is None:
        return
    expose = cg.new_Pvariable(
        config[CONF_EXPOSE_ID],
        hub,
        state_address,
        dpt_expression(config.get(CONF_DPT, "DPT_1")),
        config.get(CONF_DELTA, 0.0),
    )
    cg.add(expose.attach(entity))
    cg.add(register_listener(hub, state_address, expose))
    if config[CONF_SEND_ON_BOOT]:
        cg.add(_register_announcer(hub, expose))
    if (interval := config.get(CONF_INTERVAL)) is not None:
        cg.add(hub.resend_every(interval.total_milliseconds, expose))


def _validate_write(config: ConfigType) -> ConfigType:
    if CONF_VALUE in config:
        if CONF_DPT not in config:
            raise cv.Invalid("'value' needs a 'dpt'")
        if CONF_SMALL_PAYLOAD in config:
            raise cv.Invalid("'small_payload' only applies to 'data'")
    elif CONF_DPT in config:
        raise cv.Invalid("'dpt' only applies to 'value'; 'data' is sent as it is")
    data = config.get(CONF_DATA)
    if isinstance(data, list):
        if len(data) > MAX_PAYLOAD:
            raise cv.Invalid(f"At most {MAX_PAYLOAD} bytes", path=[CONF_DATA])
        if config.get(CONF_SMALL_PAYLOAD) and (len(data) != 1 or data[0] > 0x3F):
            raise cv.Invalid(
                "A small payload is one byte of at most 0x3F", path=[CONF_DATA]
            )
    return config


_WRITE_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(KnxHub),
            cv.Required(CONF_GROUP_ADDRESS): group_address,
            cv.Optional(CONF_DPT): dpt,
            cv.Optional(CONF_VALUE): cv.templatable(cv.float_),
            cv.Optional(CONF_DATA): cv.templatable(cv.ensure_list(cv.hex_uint8_t)),
            cv.Optional(CONF_SMALL_PAYLOAD): cv.boolean,
        }
    ),
    cv.has_exactly_one_key(CONF_VALUE, CONF_DATA),
    _validate_write,
)


def _register_send_action(name: str, method: str) -> None:
    """Register an action that sends a value with a DPT, or raw bytes, to a group address."""

    @automation.register_action(
        name, automation.ApplyAction, _WRITE_SCHEMA, synchronous=True
    )
    async def send_to_code(
        config: ConfigType,
        action_id: Any,
        template_arg: cg.TemplateArguments,
        args: TemplateArgsType,
    ) -> MockObj:
        address = config[CONF_GROUP_ADDRESS]
        if CONF_DATA in config:
            small = cg.safe_exp(config.get(CONF_SMALL_PAYLOAD, False))
            field = automation.ApplyBytes(
                CONF_DATA, f"{method}_raw({address}, {{}}, {small})", stack=MAX_PAYLOAD
            )
        else:
            field = automation.ApplyField(
                CONF_VALUE,
                f"{method}({address}, {dpt_expression(config[CONF_DPT])}, {{}})",
                cg.float_,
            )
        builder = automation.apply_action_builder(name, _WRITE_SCHEMA, field)
        return await builder(config, action_id, template_arg, args)


_register_send_action("knx.write", "group_write")
_register_send_action("knx.respond", "group_response")

automation.register_apply_action(
    "knx.read",
    automation.maybe_simple_id(
        {
            cv.GenerateID(): cv.use_id(KnxHub),
            cv.Required(CONF_GROUP_ADDRESS): group_address,
        }
    ),
    automation.ApplyField(CONF_GROUP_ADDRESS, "group_read", cg.uint16),
)
