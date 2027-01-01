from typing import Any

from esphome import automation, core
import esphome.codegen as cg
from esphome.components import network, wifi
from esphome.components.esp32 import (
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32P4,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
    get_esp32_variant,
    only_on_variant,
)
from esphome.components.esp32_hosted import DOMAIN as ESP32_HOSTED_DOMAIN
from esphome.components.udp import CONF_ON_RECEIVE
from esphome.components.wifi import DOMAIN as WIFI_DOMAIN
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_CHANNEL,
    CONF_DATA,
    CONF_DATA_RATE,
    CONF_ENABLE_ON_BOOT,
    CONF_ID,
    CONF_ON_ERROR,
    CONF_TRIGGER_ID,
    CONF_WIFI,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
)
from esphome.core import CORE, HexInt
from esphome.cpp_generator import MockObj, TemplateArgsType
import esphome.final_validate as fv
from esphome.types import ConfigType

CODEOWNERS = ["@jesserockz"]


def AUTO_LOAD() -> list[str]:
    # network initialises esp_netif and the default event loop on the ESP32. The ESP8266 needs neither, and
    # loading it there would pull in mdns, which requires wifi
    return ["network", "esp32_wifi"] if CORE.is_esp32 else []


DOMAIN = "espnow"

peer_address_t = cg.std_ns.class_("array").template(cg.uint8, 6)

espnow_ns = cg.esphome_ns.namespace("espnow")
ESPNowComponent = espnow_ns.class_("ESPNowComponent", cg.Component)

# Handler interfaces that other components can use to register callbacks
ESPNowReceivePacketHandler = espnow_ns.class_("ESPNowReceivePacketHandler")
ESPNowUnknownPeerHandler = espnow_ns.class_("ESPNowUnknownPeerHandler")
ESPNowBroadcastHandler = espnow_ns.class_("ESPNowBroadcastHandler")

ESPNowRecvInfo = espnow_ns.class_("ESPNowRecvInfo")
ESPNowRecvInfoConstRef = ESPNowRecvInfo.operator("const").operator("ref")

SendAction = espnow_ns.class_("SendAction", automation.Action)

ESPNowHandlerTrigger = automation.Trigger.template(
    ESPNowRecvInfoConstRef,
    cg.uint8.operator("const").operator("ptr"),
    cg.uint16,
)

OnUnknownPeerTrigger = espnow_ns.class_(
    "OnUnknownPeerTrigger", ESPNowHandlerTrigger, ESPNowUnknownPeerHandler
)
OnReceiveTrigger = espnow_ns.class_(
    "OnReceiveTrigger", ESPNowHandlerTrigger, ESPNowReceivePacketHandler
)
OnBroadcastTrigger = espnow_ns.class_(
    "OnBroadcastTrigger", ESPNowHandlerTrigger, ESPNowBroadcastHandler
)


CONF_AUTO_ADD_PEER = "auto_add_peer"
CONF_MAX_PAYLOAD_SIZE = "max_payload_size"

# Payload limits of ESP-NOW v1 and v2 frames. The radio negotiates the
# protocol version per peer on its own; the option only sizes this device's
# packet buffers, whose static RAM cost is proportional to it (~8 KB at 250
# bytes, ~44 KB at 1470).
ESPNOW_PAYLOAD_V1 = 250
ESPNOW_PAYLOAD_V2 = 1470

# Most that ESPNowPacket adds to the payload, and MAX_ESP_NOW_RECEIVE_QUEUE_SIZE - 1 on ESP32
ESPNOW_PACKET_OVERHEAD = 25
ESPNOW_RECEIVE_PACKETS = 15
# Of each of the two queues and the two pools' free lists
ESPNOW_QUEUE_SLOTS = 16

# Config-time cap for action payloads. The per-device limit is the
# ``max_payload_size`` option, which the action schema cannot see; send()
# enforces it at runtime.
MAX_ESPNOW_PACKET_SIZE = ESPNOW_PAYLOAD_V2

CONF_PEERS = "peers"
CONF_ON_SENT = "on_sent"
CONF_ON_UNKNOWN_PEER = "on_unknown_peer"
CONF_ON_BROADCAST = "on_broadcast"
CONF_CONTINUE_ON_ERROR = "continue_on_error"
CONF_WAIT_FOR_SENT = "wait_for_sent"
CONF_LONG_RANGE = "long_range"

ESPNowDataRate = espnow_ns.enum("ESPNowDataRate", is_class=True)
DATA_RATES = {
    "1mbps": ESPNowDataRate.ESPNOW_DATA_RATE_1M,
    "lr_500kbps": ESPNowDataRate.ESPNOW_DATA_RATE_LR_500K,
    "lr_250kbps": ESPNowDataRate.ESPNOW_DATA_RATE_LR_250K,
}
LR_DATA_RATES = ("lr_500kbps", "lr_250kbps")

# Variants whose ESP-IDF Wi-Fi guide documents Long Range
LONG_RANGE_VARIANTS = [
    VARIANT_ESP32,
    VARIANT_ESP32C3,
    VARIANT_ESP32C5,
    VARIANT_ESP32C6,
    VARIANT_ESP32S2,
    VARIANT_ESP32S3,
]


def _validate_max_payload_size(value: Any) -> int:
    if value > ESPNOW_PAYLOAD_V1:
        return cv.require_framework_version(
            esp_idf=cv.Version(5, 4, 0),
            esp32_arduino=cv.Version(3, 2, 0),
            extra_message="ESP-NOW v2 frames need an ESP-NOW v2 capable framework",
        )(value)
    return value


def validate_channel(value: Any) -> int:
    if value is None:
        raise cv.Invalid("channel is required if wifi is not configured")
    return wifi.validate_channel(value)


def _validate_data_rate(config: ConfigType) -> ConfigType:
    if config.get(CONF_DATA_RATE) in LR_DATA_RATES and not config.get(CONF_LONG_RANGE):
        raise cv.Invalid(
            f"'{CONF_DATA_RATE}: {config[CONF_DATA_RATE]}' needs '{CONF_LONG_RANGE}: true'",
            path=[CONF_DATA_RATE],
        )
    return config


def _require_ipv4_through_esp32_hosted(config: ConfigType) -> ConfigType:
    # A host without a radio uses the esp32_hosted remote Wi-Fi glue, which does not build without IPv4
    if CORE.is_esp32 and not wifi.variant_has_wifi(get_esp32_variant()):
        network.require_ipv4(f"{DOMAIN} through esp32_hosted")(config)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ESPNowComponent),
            cv.OnlyWithout(CONF_CHANNEL, CONF_WIFI): validate_channel,
            cv.Optional(CONF_ENABLE_ON_BOOT, default=True): cv.boolean,
            cv.Optional(CONF_MAX_PAYLOAD_SIZE, default=ESPNOW_PAYLOAD_V1): cv.All(
                cv.int_range(min=1, max=ESPNOW_PAYLOAD_V2), _validate_max_payload_size
            ),
            cv.Optional(CONF_AUTO_ADD_PEER, default=False): cv.boolean,
            # The sender needs it too, to hear the receiver's ACK
            cv.Optional(CONF_LONG_RANGE): cv.All(
                only_on_variant(
                    supported=LONG_RANGE_VARIANTS, msg_prefix="ESP-NOW Long Range"
                ),
                cv.boolean,
            ),
            # Applies to the broadcast peer too; the esp32_hosted shim cannot set it
            cv.Optional(CONF_DATA_RATE): cv.All(
                only_on_variant(
                    unsupported=[VARIANT_ESP32P4],
                    msg_prefix="Setting the ESP-NOW data rate",
                ),
                cv.enum(DATA_RATES, lower=True),
            ),
            cv.Optional(CONF_PEERS): cv.ensure_list(cv.mac_address),
            cv.Optional(CONF_ON_UNKNOWN_PEER): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(OnUnknownPeerTrigger),
                },
                single=True,
            ),
            cv.Optional(CONF_ON_RECEIVE): automation.validate_automation(
                {
                    cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(OnReceiveTrigger),
                    cv.Optional(CONF_ADDRESS): cv.mac_address,
                }
            ),
            # The ESP8266 SDK does not report the destination address, so broadcasts are indistinguishable there
            cv.Optional(CONF_ON_BROADCAST): cv.All(
                cv.only_on_esp32,
                automation.validate_automation(
                    {
                        cv.GenerateID(CONF_TRIGGER_ID): cv.declare_id(
                            OnBroadcastTrigger
                        ),
                        cv.Optional(CONF_ADDRESS): cv.mac_address,
                    }
                ),
            ),
        },
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on([PLATFORM_ESP32, PLATFORM_ESP8266]),
    _validate_data_rate,
    _require_ipv4_through_esp32_hosted,
)


def _validate_band(config: ConfigType, variant: str) -> None:
    # A dual-band station may join a 5 GHz network, which has no LR or 1 Mbit/s rate
    if (
        variant != VARIANT_ESP32C5
        or WIFI_DOMAIN not in fv.full_config.get()
        or wifi.station_band_is_2ghz_only()
    ):
        return
    for option in (CONF_LONG_RANGE, CONF_DATA_RATE):
        if config.get(option):
            raise cv.Invalid(
                f"'{option}' only works on 2.4 GHz, set "
                f"'{wifi.CONF_BAND_MODE}: 2.4GHZ' under '{CONF_WIFI}'",
                path=[option],
            )


def _validate_variant(config: ConfigType) -> None:
    # ESP-NOW rides the Wi-Fi PHY. Radio-less esp32 variants have no native
    # ESP-NOW; only the ESP32-P4 has a path, via the esp32_hosted shim that
    # supplies the esp_now_* symbols. Fail here with a clear message instead of
    # letting the build reach an "undefined reference to esp_now_*" link error.
    if not CORE.is_esp32:
        return
    variant = get_esp32_variant()
    _validate_band(config, variant)
    if wifi.variant_has_wifi(variant):
        return
    if variant != VARIANT_ESP32P4:
        raise cv.Invalid(f"ESP-NOW is not supported on {variant} (no Wi-Fi radio)")
    if ESP32_HOSTED_DOMAIN not in fv.full_config.get():
        raise cv.Invalid(f"ESP-NOW on {variant} requires the esp32_hosted component")


FINAL_VALIDATE_SCHEMA = _validate_variant


async def _trigger_to_code(config: ConfigType) -> MockObj:
    if address := config.get(CONF_ADDRESS):
        address = address.parts
    trigger = cg.new_Pvariable(config[CONF_TRIGGER_ID], address)
    await automation.build_automation(
        trigger,
        [
            (ESPNowRecvInfoConstRef, "info"),
            (cg.uint8.operator("const").operator("ptr"), "data"),
            (cg.uint16, "size"),
        ],
        config,
    )
    return trigger


async def to_code(config: ConfigType) -> None:
    var = await cg.new_component(config)

    cg.add_define("USE_ESPNOW")
    cg.add_define("USE_ESPNOW_MAX_PAYLOAD_SIZE", config[CONF_MAX_PAYLOAD_SIZE])

    if CORE.is_esp32:
        from esphome.components.esp32 import include_builtin_idf_component

        include_builtin_idf_component("esp_wifi")
        cg.word_only_feature(
            "USE_ESPNOW_WORD_ONLY_SLOTS", ESPNOW_QUEUE_SLOTS * 4, count=4
        )
        # A packet is built on the Wi-Fi task's stack, so not for v2 payloads, and handlers get a copy that is gone
        # when they return, so not when an action after one that waits can still read it
        waits = automation.has_non_synchronous_actions(
            [
                config.get(key)
                for key in (CONF_ON_RECEIVE, CONF_ON_BROADCAST, CONF_ON_UNKNOWN_PEER)
            ]
        )
        if (
            not waits
            and (payload := config[CONF_MAX_PAYLOAD_SIZE]) <= ESPNOW_PAYLOAD_V1
        ):
            cg.word_only_feature(
                "USE_ESPNOW_WORD_ONLY_PACKETS",
                payload + ESPNOW_PACKET_OVERHEAD,
                count=ESPNOW_RECEIVE_PACKETS,
                psram=True,
            )

    if WIFI_DOMAIN in CORE.config:
        # Track the Wi-Fi channel via connect events instead of polling every loop
        wifi.request_connect_state_listener()
    if wifi_channel := config.get(CONF_CHANNEL):
        cg.add(var.set_wifi_channel(wifi_channel))

    cg.add(var.set_enable_on_boot(config[CONF_ENABLE_ON_BOOT]))
    cg.add(var.set_auto_add_peer(config[CONF_AUTO_ADD_PEER]))

    if config.get(CONF_LONG_RANGE):
        cg.add_define("USE_ESPNOW_LONG_RANGE")
        if WIFI_DOMAIN in CORE.config:
            wifi.request_long_range()
    if CONF_DATA_RATE in config:
        cg.add_define("USE_ESPNOW_DATA_RATE")
        cg.add(var.set_data_rate(config[CONF_DATA_RATE]))

    for peer in config.get(CONF_PEERS, []):
        cg.add(var.add_peer(peer.parts))

    if on_receive := config.get(CONF_ON_UNKNOWN_PEER):
        trigger = await _trigger_to_code(on_receive)
        cg.add(var.register_unknown_peer_handler(trigger))

    for on_receive in config.get(CONF_ON_RECEIVE, []):
        trigger = await _trigger_to_code(on_receive)
        cg.add(var.register_receive_handler(trigger))

    for on_receive in config.get(CONF_ON_BROADCAST, []):
        trigger = await _trigger_to_code(on_receive)
        cg.add(var.register_broadcast_handler(trigger))


# ========================================== A C T I O N S ================================================


def validate_peer(value: Any) -> Any:
    if isinstance(value, cv.Lambda):
        return cv.returning_lambda(value)
    return cv.mac_address(value)


def _validate_raw_data(value: Any) -> str | list:
    if isinstance(value, str):
        if len(value) > MAX_ESPNOW_PACKET_SIZE:
            raise cv.Invalid(
                f"'{CONF_DATA}' must be at most {MAX_ESPNOW_PACKET_SIZE} characters long, got {len(value)}"
            )
        return value
    if isinstance(value, list):
        if len(value) > MAX_ESPNOW_PACKET_SIZE:
            raise cv.Invalid(
                f"'{CONF_DATA}' must be at most {MAX_ESPNOW_PACKET_SIZE} bytes long, got {len(value)}"
            )
        return cv.Schema([cv.hex_uint8_t])(value)
    raise cv.Invalid(
        f"'{CONF_DATA}' must either be a string wrapped in quotes or a list of bytes"
    )


def _mac_bytes(address: core.MACAddress) -> list[HexInt]:
    return [HexInt(p) for p in address.parts]


async def register_peer(
    var: MockObj, config: ConfigType, args: TemplateArgsType
) -> None:
    peer = config[CONF_ADDRESS]
    if isinstance(peer, core.MACAddress):
        peer = _mac_bytes(peer)

    template_ = await cg.templatable(peer, args, peer_address_t, peer_address_t)
    cg.add(var.set_address(template_))


PEER_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.use_id(ESPNowComponent),
        cv.Required(CONF_ADDRESS): cv.templatable(cv.mac_address),
    }
)

SEND_SCHEMA = PEER_SCHEMA.extend(
    {
        cv.Required(CONF_DATA): cv.templatable(_validate_raw_data),
        cv.Optional(CONF_ON_SENT): automation.validate_action_list,
        cv.Optional(CONF_ON_ERROR): automation.validate_action_list,
        cv.Optional(CONF_WAIT_FOR_SENT, default=True): cv.boolean,
        cv.Optional(CONF_CONTINUE_ON_ERROR, default=True): cv.boolean,
    }
)


def _validate_send_action(config: ConfigType) -> ConfigType:
    if not config[CONF_WAIT_FOR_SENT] and not config[CONF_CONTINUE_ON_ERROR]:
        raise cv.Invalid(
            f"'{CONF_CONTINUE_ON_ERROR}' cannot be false if '{CONF_WAIT_FOR_SENT}' is false as the automation will not wait for the failed result.",
            path=[CONF_CONTINUE_ON_ERROR],
        )
    return config


SEND_SCHEMA.add_extra(_validate_send_action)


@automation.register_action(
    "espnow.send",
    SendAction,
    SEND_SCHEMA,
    synchronous=False,
)
@automation.register_action(
    "espnow.broadcast",
    SendAction,
    cv.maybe_simple_value(
        SEND_SCHEMA.extend(
            {
                cv.Optional(CONF_ADDRESS, default="FF:FF:FF:FF:FF:FF"): cv.mac_address,
            }
        ),
        key=CONF_DATA,
    ),
    synchronous=False,
)
async def send_action(
    config: ConfigType,
    action_id: core.ID,
    template_arg: cg.TemplateArguments,
    args: list[tuple],
) -> MockObj:
    var = cg.new_Pvariable(action_id, template_arg)
    await cg.register_parented(var, config[CONF_ID])

    await register_peer(var, config, args)

    data = config[CONF_DATA]
    if isinstance(data, str):
        data = list(data.encode())
    await automation.templatable_bytes(
        data, args, var.set_data_template, var.set_data_static, "espnow_data"
    )

    cg.add(var.set_wait_for_sent(config[CONF_WAIT_FOR_SENT]))
    cg.add(var.set_continue_on_error(config[CONF_CONTINUE_ON_ERROR]))

    if on_sent_config := config.get(CONF_ON_SENT):
        actions = await automation.build_action_list(on_sent_config, template_arg, args)
        cg.add(var.add_on_sent(actions))
    if on_error_config := config.get(CONF_ON_ERROR):
        actions = await automation.build_action_list(
            on_error_config, template_arg, args
        )
        cg.add(var.add_on_error(actions))
    return var


def _peer_address(config: ConfigType, value: core.MACAddress) -> str:
    return str(cg.safe_exp(_mac_bytes(value)))


for _name, _method in (
    ("espnow.peer.add", "add_peer_from_action"),
    ("espnow.peer.delete", "del_peer_from_action"),
):
    automation.register_apply_action(
        _name,
        cv.maybe_simple_value(
            PEER_SCHEMA,
            key=CONF_ADDRESS,
        ),
        automation.ApplyField(
            CONF_ADDRESS, _method, peer_address_t, const_fn=_peer_address
        ),
    )


automation.register_apply_action(
    "espnow.set_channel",
    cv.maybe_simple_value(
        {
            cv.GenerateID(): cv.use_id(ESPNowComponent),
            cv.Required(CONF_CHANNEL): cv.templatable(wifi.validate_channel),
        },
        key=CONF_CHANNEL,
    ),
    automation.ApplyField(CONF_CHANNEL, "set_channel_from_action", cg.uint8),
)
