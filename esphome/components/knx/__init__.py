import re
from typing import Any

from esphome import automation
import esphome.codegen as cg
from esphome.components import network, socket
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PORT, CONF_VALUE
from esphome.core import CORE
from esphome.cpp_generator import MockObj
from esphome.types import ConfigType, TemplateArgsType

AUTO_LOAD = ["socket"]
CODEOWNERS = ["@rene-dev"]
DEPENDENCIES = ["network"]
DOMAIN = "knx"

CONF_DPT = "dpt"
CONF_GROUP_ADDRESS = "group_address"
CONF_INDIVIDUAL_ADDRESS = "individual_address"
CONF_IP = "ip"
CONF_MULTICAST_ADDRESS = "multicast_address"
CONF_ON_TELEGRAM = "on_telegram"

knx_ns = cg.esphome_ns.namespace("knx")
KnxHub = knx_ns.class_("KnxHub", cg.Component)
KnxIpTransport = knx_ns.class_("KnxIpTransport")
Telegram = knx_ns.struct("Telegram")
Service = knx_ns.enum("Service", is_class=True)
Dpt = knx_ns.enum("Dpt", is_class=True)

# Main numbers with a codec, and the sub numbers that change the scaling
_DPT_MAIN = (1, 2, 3, 5, 6, 7, 8, 9, 12, 13, 14, 20)
_DPT_SCALED = ((5, 1), (5, 3))
# Sub numbers whose value is a multiple of the raw count; they have no codec yet
_DPT_SCALED_UNSUPPORTED = ((7, 3), (7, 4), (8, 3), (8, 4), (8, 10), (13, 2))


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


def _no_duplicates(addresses: list[int]) -> list[int]:
    if len(set(addresses)) != len(addresses):
        raise cv.Invalid("The same group address is listed twice")
    return addresses


# One group address or a list of them, without duplicates
group_addresses = cv.All(
    cv.ensure_list(group_address), cv.Length(min=1), _no_duplicates
)


def individual_address(value: Any) -> int:
    """Validate an individual address such as 1.1.250 and return its 16-bit value."""
    area, line, device = _address(value, ".", (15, 15, 255))
    return area << 12 | line << 8 | device


def dpt(value: Any) -> str:
    """Validate a datapoint type such as "9.001" or 9 and return the name of its Dpt value."""
    text = str(value).strip()
    # YAML reads an unquoted 5.010 as the number 5.01, which must not be taken for 5.001
    if (match := re.fullmatch(r"(\d{1,3})(?:\.(\d{3}|[1-9]\d{3}))?", text)) is None:
        raise cv.Invalid(
            'Expected a datapoint type like 9 or "9.001", with the sub number as '
            "three or four digits and in quotes"
        )
    main = int(match[1])
    sub = int(match[2]) if match[2] is not None else 0
    if main not in _DPT_MAIN:
        supported = ", ".join(map(str, _DPT_MAIN))
        raise cv.Invalid(f"DPT {main} is not supported, use one of {supported} ")
    if (main, sub) in _DPT_SCALED_UNSUPPORTED:
        raise cv.Invalid(
            f"The scaling of DPT {text} is not supported yet, use {main} and send the raw count"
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


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(KnxHub),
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
            # The payload an automation gets is only valid while the telegram is handled
            cv.Optional(CONF_ON_TELEGRAM): automation.validate_synchronous_automation(
                "on_telegram",
                "the telegram data",
                extra_schema={cv.Optional(CONF_GROUP_ADDRESS): group_addresses},
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on(["esp32", "bk72xx", "ln882x", "rtl87xx", "host"]),
    socket.consume_sockets(1, DOMAIN, socket.SocketType.UDP),
    network.require_ipv4(DOMAIN),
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
        from esphome.components.esp32 import set_idf_sdkconfig_default

        # Routing delivers the traffic of the whole installation; the default of 6 drops bursts.
        # The KNX specification recommends room for at least 30 telegrams.
        set_idf_sdkconfig_default("CONFIG_LWIP_UDP_RECVMBOX_SIZE", 32)

    for conf in config.get(CONF_ON_TELEGRAM, []):
        addresses = conf.get(CONF_GROUP_ADDRESS)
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
            when=None if addresses is None else _destination_is(addresses),
        )


def _destination_is(addresses: list[int]) -> str:
    """C++ condition that is true when the telegram was sent to one of the addresses."""
    return " || ".join(f"telegram.destination == {a}" for a in addresses)


_WRITE_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(KnxHub),
        cv.Required(CONF_GROUP_ADDRESS): group_address,
        cv.Required(CONF_DPT): dpt,
        cv.Required(CONF_VALUE): cv.templatable(cv.float_),
    }
)


def _register_send_action(name: str, method: str) -> None:
    """Register an action that sends a value with a DPT to a group address."""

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
    automation.maybe_conf(
        CONF_GROUP_ADDRESS,
        {
            cv.GenerateID(): cv.use_id(KnxHub),
            cv.Required(CONF_GROUP_ADDRESS): group_address,
        },
    ),
    automation.ApplyField(CONF_GROUP_ADDRESS, "group_read", cg.uint16),
)
