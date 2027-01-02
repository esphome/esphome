import copy
import logging
import math
import re
from typing import Any

import voluptuous

from esphome import automation
import esphome.codegen as cg
from esphome.components.const import (
    CONF_DEVICE_TYPE,
    CONF_MANUFACTURER,
    CONF_ROLE,
    CONF_SCALE,
)
from esphome.components.esp32 import (
    CONF_PARTITIONS,
    DOMAIN as ESP32_DOMAIN,
    add_idf_component,
    add_idf_sdkconfig_option,
    add_partition,
    include_builtin_idf_component,
    require_mbedtls_curve25519,
    require_mbedtls_tls_extras,
    require_vfs_select,
)
from esphome.components.light import (
    LightType,
    enable_caller_id,
    enable_publish_reason,
    light_type,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_ACCURACY_DECIMALS,
    CONF_AP,
    CONF_DEVICE_CLASS,
    CONF_ID,
    CONF_LAMBDA,
    CONF_MAX_LENGTH,
    CONF_MODEL,
    CONF_NAME,
    CONF_NUMBER,
    CONF_POLLING_INTERVAL,
    CONF_TYPE,
    CONF_UNIT_OF_MEASUREMENT,
    CONF_VALUE,
    CONF_VERSION,
    CONF_WIFI,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_OUTLET,
    DEVICE_CLASS_VOLTAGE,
)
from esphome.core import CORE, EsphomeError, Lambda
from esphome.coroutine import CoroPriority, coroutine_with_priority
from esphome.cpp_generator import MockObj
import esphome.final_validate as fv
from esphome.types import ConfigType

from .const import (
    ANALOG_APPTYPE,
    BACNET_UNIT_NO_UNITS,
    BACNET_UNITS,
    CONF_ACCESS,
    CONF_ATTRIBUTE_ID,
    CONF_ATTRIBUTES,
    CONF_CLUSTER,
    CONF_CLUSTER_ID,
    CONF_CLUSTERS,
    CONF_ENDPOINT,
    CONF_MANUFACTURER_CODE,
    CONF_MAX_EP_NUMBER,
    CONF_POWER_SOURCE,
    CONF_REPORT,
    CONF_ROUTER,
    CONF_SLEEPY,
    CONF_USE_DEVICE_TYPE,
    CONF_ZIGBEE_ID,
    CONF_ZIGBEE_LIGHT,
    CONF_ZIGBEE_NUMBER,
    KEY_ZIGBEE,
    KEY_ZIGBEE_AREA_STR,
    KEY_ZIGBEE_VERSION_STR,
    POWER_SOURCE,
    REPORT,
    ZigbeeAttribute,
    ZigbeeComponent,
    ZigbeeLight,
    ZigbeeNumber,
)
from .const_esp32 import (
    ALLOWED_UNITS,
    ATTR_ACCESS,
    ATTR_TYPE,
    CLUSTER_ID,
    CLUSTER_ID_BY_VALUE,
    CLUSTER_ROLE,
    CONNECT,
    DEVICE_ID,
    DEVICE_TYPES_WITH_HELPER_CASES,
    KEY_ZIGBEE_ATTRIBUTES,
    KEY_ZIGBEE_EP,
)
from .zigbee_ep_esp32 import (
    ANALOG_INPUT_EP,
    ANALOG_OUTPUT_EP,
    BINARY_INPUT_EP,
    BINARY_OUTPUT_EP,
    BINARY_SENSOR_EP_CONFIGS,
    LIGHT_EP,
    SENSOR_EP_CONFIGS,
    SWITCH_EP_CONFIGS,
    add_clusters_to_first_ep,
    add_ep,
    create_ep,
)

_LOGGER = logging.getLogger(__name__)


def get_c_size(bits: str, options: list[int]) -> str:
    return str([n for n in options if n >= int(bits)][0])


def get_c_type(attr_type: str) -> Any | None:
    if attr_type == "BOOL":
        return cg.bool_
    if attr_type == "SINGLE":
        return cg.float_
    if attr_type == "DOUBLE":
        return cg.double
    if attr_type == "STRING":
        return cg.const_char_ptr
    test = re.match(r"^(DATA|UINT|MAP|ENUM)(\d{1,2})$", attr_type)
    if test:
        return getattr(cg, "uint" + get_c_size(test.group(2), [8, 16, 32, 64]))
    test = re.match(r"^INT(\d{1,2})$", attr_type)
    if test:
        return getattr(cg, "int" + get_c_size(test.group(1), [8, 16, 32, 64]))
    return None


def get_cv_by_type(attr_type: str) -> Any | None:
    if attr_type == "BOOL":
        return cv.boolean
    if attr_type in ["SINGLE", "DOUBLE"]:
        return cv.float_
    if attr_type == "STRING":
        return cv.string
    test = re.match(r"^(DATA|UINT|MAP|ENUM)(\d{1,2})$", attr_type)
    if test:
        max_int = 2 ** int(test.group(2)) - 1
        return cv.int_range(0, max_int)
    test = re.match(r"^INT(\d{1,2})$", attr_type)
    if test:
        max_int = 2 ** (int(test.group(1)) - 1)
        return cv.int_range(-max_int, max_int - 1)
    raise cv.Invalid(f"Zigbee: type {attr_type} not supported or implemented")


def get_default_by_type(attr_type: str) -> str | bool | int | float:
    if attr_type == "STRING":
        return ""
    if attr_type == "BOOL":
        return False
    if attr_type in ["SINGLE", "DOUBLE"]:
        return float("nan")
    test = re.match(r"^(UINT|ENUM)(\d{1,2})$", attr_type)
    if test:
        # ZCL "invalid value" sentinel for unsigned ints is the maximum (0xFFFF for UINT16)
        return 2 ** (int(test.group(2))) - 1
    test = re.match(r"^INT(\d{1,2})$", attr_type)
    if test:
        # ZCL "invalid value" sentinel for signed ints is the minimum (0x8000 for INT16)
        return -(1 << (int(test.group(1)) - 1))
    return 0


def validate_attributes(config: ConfigType) -> ConfigType:
    if CONF_VALUE not in config:
        config[CONF_VALUE] = get_default_by_type(config[CONF_TYPE])
    config[CONF_VALUE] = get_cv_by_type(config[CONF_TYPE])(config[CONF_VALUE])

    return config


def final_validate_esp32(config: ConfigType) -> ConfigType:
    if not CORE.is_esp32:
        return config
    if CONF_WIFI in fv.full_config.get():
        if CONF_AP in fv.full_config.get()[CONF_WIFI]:
            raise cv.Invalid(
                "A Wifi Access Point can not be used together with Zigbee."
            )
        if config[CONF_ROUTER]:
            _LOGGER.warning(
                "The Zigbee Router might miss packets while Wifi is active and could destabilize "
                "your network. Use only if Wifi is off most of the time."
            )
    if CONF_PARTITIONS in fv.full_config.get() and not isinstance(
        fv.full_config.get()[CONF_PARTITIONS], list
    ):
        with CORE.relative_config_path(fv.full_config.get()[CONF_PARTITIONS]).open(
            encoding="utf8"
        ) as f:
            partitions_tab = f.read()
            for partition, types in [
                ("zb_fct", {"type": "data", "subtype": "fat", "size": 0x1000}),
            ]:
                if partition not in partitions_tab:
                    raise cv.Invalid(
                        f"Add '{partition}, {types['type']}, {types['subtype']},   , {types['size']},' to your custom partition table."
                    )
                if not re.search(
                    rf"^{partition},\s*{types['type']},\s*{types['subtype']}",
                    partitions_tab,
                    re.MULTILINE,
                ):
                    raise cv.Invalid(
                        f"Partition '{partition}' in your custom partition table has wrong format. It should be: '{partition}, {types['type']}, {types['subtype']},   , {types['size']},'"
                    )
    create_ep(config.get(CONF_ROUTER))
    return config


def setup_attributes(config: ConfigType, clusters: list[dict[str, Any]]) -> None:
    for cl in clusters:
        for attr in cl.get(CONF_ATTRIBUTES, []):
            if (
                attr[CONF_ATTRIBUTE_ID] == 0x1C
                and CONF_VALUE not in attr
                and CONF_NAME in config
            ):  # set name
                name = (
                    config[CONF_NAME].encode("ascii", "ignore").decode()
                )  # or use unidecode
                attr[CONF_VALUE] = str(name)
            if attr.get(CONNECT):  # connect device
                if (report := config.get(CONF_REPORT, "default")) not in (
                    "default",
                    "coordinator",
                ):
                    attr[CONF_REPORT] = report
                attr[CONF_ID] = cv.declare_id(ZigbeeAttribute)(None)
                attr_list = config.setdefault(KEY_ZIGBEE_ATTRIBUTES, [])
                attr_list.append(attr)
            else:
                attr[CONF_ID] = None
            validate_attributes(attr)


def validate_sensor_esp32(config: ConfigType) -> ConfigType:
    # get application type from device class and meas unit
    # if none get BACNET unit from meas unit
    dev_class = config.get(CONF_DEVICE_CLASS)
    unit = config.get(CONF_UNIT_OF_MEASUREMENT)
    if config[CONF_CLUSTER] == "device_class":
        if dev_class not in SENSOR_EP_CONFIGS:
            raise cv.Invalid(
                "'cluster: device_class' requires a supported 'device_class'. "
                f"Supported: {', '.join(SENSOR_EP_CONFIGS)}. Use 'cluster: generic' otherwise."
            )
        ep = copy.deepcopy(SENSOR_EP_CONFIGS[dev_class])
        if unit not in ep[ALLOWED_UNITS]:
            raise cv.Invalid(
                f"Device class '{dev_class}' requires one of units {', '.join(ep[ALLOWED_UNITS])}."
            )
        for attr in ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES]:
            if isinstance(attr.get(CONF_SCALE), dict):
                attr[CONF_SCALE] = attr[CONF_SCALE][unit]
            if isinstance(attr.get(CONF_LAMBDA), dict):
                attr[CONF_LAMBDA] = attr[CONF_LAMBDA][unit]
    elif config[CONF_CLUSTER] == "power_config":
        if dev_class not in [DEVICE_CLASS_BATTERY, DEVICE_CLASS_VOLTAGE]:
            raise cv.Invalid(
                "'cluster: power_config' only supports 'battery' or 'voltage' device_class."
            )
        allowed_units = ["%"] if dev_class == DEVICE_CLASS_BATTERY else ["V", "mV"]
        if unit is not None and unit not in allowed_units:
            raise cv.Invalid(
                f"'cluster: power_config' with device class '{dev_class}' requires "
                f"unit_of_measurement to be one of {', '.join(allowed_units)}.",
                path=[CONF_UNIT_OF_MEASUREMENT],
            )
        cl = {CONF_CLUSTER_ID: "POWER_CONFIG", CONF_ROLE: "SERVER"}
        if dev_class == DEVICE_CLASS_BATTERY:
            cl[CONF_ATTRIBUTES] = [
                {
                    CONF_ATTRIBUTE_ID: 0x0021,
                    CONF_TYPE: "UINT8",
                    CONNECT: True,
                    CONF_SCALE: 2,  # in 0.5%
                }
            ]
        elif dev_class == DEVICE_CLASS_VOLTAGE:
            cl[CONF_ATTRIBUTES] = [
                {
                    CONF_ATTRIBUTE_ID: 0x0020,
                    CONF_TYPE: "UINT8",
                    CONNECT: True,
                    CONF_SCALE: 0.01 if unit == "mV" else 10,  # in 100mV
                    CONF_ACCESS: ATTR_ACCESS["READ"] | ATTR_ACCESS["REPORT"],  # 5
                }
            ]
        if config.get(CONF_ENDPOINT):
            ep = {CONF_CLUSTERS: [cl]}
            _LOGGER.warning(
                "The power configuration cluster is expected only on the first "
                "endpoint. Adding it on another or multiple endpoints could break"
                " detection in ZHA or Z2M. Remove the endpoint number to make sure"
                " it is always on the first endpoint."
            )
        else:
            setup_attributes(config, [cl])
            add_clusters_to_first_ep([cl], merge_attributes=True)
            return config
    else:
        ep = copy.deepcopy(ANALOG_INPUT_EP)
        apptype = ANALOG_APPTYPE.get((dev_class, unit))
        bacunit = BACNET_UNITS.get(unit, BACNET_UNIT_NO_UNITS)
        accuracy = config.get(CONF_ACCURACY_DECIMALS)
        if apptype is not None:
            ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES].append(
                {
                    CONF_ATTRIBUTE_ID: 0x100,
                    CONF_VALUE: (apptype << 16) | 0xFFFF,
                    CONF_TYPE: "UINT32",
                },
            )
        ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES].append(
            {
                CONF_ATTRIBUTE_ID: 0x75,
                CONF_VALUE: bacunit,
                CONF_TYPE: "ENUM16",
            },
        )
        if accuracy is not None:
            # Analog Input Resolution (0x006A): smallest reportable change
            ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES].append(
                {
                    CONF_ATTRIBUTE_ID: 0x6A,
                    CONF_VALUE: 10**-accuracy,
                    CONF_TYPE: "SINGLE",
                },
            )
    setup_attributes(config, ep[CONF_CLUSTERS])
    add_ep(
        ep,
        config.get(CONF_ENDPOINT),
        config.get(CONF_USE_DEVICE_TYPE),
        merge_attributes=config[CONF_CLUSTER] == "power_config",
    )
    return config


def _register_attribute_ep(
    config: ConfigType,
    ep: dict[str, Any],
    id_key: str,
    cls: cg.MockObjClass,
) -> ConfigType:
    ep_ref: dict[str, Any] = {}
    config[KEY_ZIGBEE_EP] = ep_ref
    setup_attributes(config, ep[CONF_CLUSTERS])
    add_ep(
        ep,
        config.get(CONF_ENDPOINT),
        config.get(CONF_USE_DEVICE_TYPE),
        ep_ref=ep_ref,
    )
    config[id_key] = cv.declare_id(cls)(None)
    config[CONF_ZIGBEE_ID] = cv.use_id(ZigbeeComponent)(None)
    return config


def validate_number_esp32(config: ConfigType) -> ConfigType:
    # get application type from device class and meas unit
    # if none get BACNET unit from meas unit
    dev_class = config.get(CONF_DEVICE_CLASS)
    unit = config.get(CONF_UNIT_OF_MEASUREMENT)
    ep = copy.deepcopy(ANALOG_OUTPUT_EP)
    apptype = ANALOG_APPTYPE.get((dev_class, unit))
    bacunit = BACNET_UNITS.get(unit, BACNET_UNIT_NO_UNITS)
    if apptype is not None:
        ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES].append(
            {
                CONF_ATTRIBUTE_ID: 0x100,
                CONF_VALUE: (apptype << 16) | 0x0100FFFF,
                CONF_TYPE: "UINT32",
            },
        )
    ep[CONF_CLUSTERS][0][CONF_ATTRIBUTES].append(
        {
            CONF_ATTRIBUTE_ID: 0x75,
            CONF_VALUE: bacunit,
            CONF_TYPE: "ENUM16",
        },
    )
    return _register_attribute_ep(config, ep, CONF_ZIGBEE_NUMBER, ZigbeeNumber)


def validate_binary_sensor_esp32(config: ConfigType) -> ConfigType:
    dev_class = config.get(CONF_DEVICE_CLASS)
    if config[CONF_CLUSTER] == "device_class":
        if dev_class in BINARY_SENSOR_EP_CONFIGS:
            ep = copy.deepcopy(BINARY_SENSOR_EP_CONFIGS[dev_class])
        else:
            raise cv.Invalid(
                "'cluster: device_class' requires a supported 'device_class'. "
                f"Supported: {', '.join(BINARY_SENSOR_EP_CONFIGS)}. Use 'cluster: generic' otherwise."
            )
    else:
        ep = copy.deepcopy(BINARY_INPUT_EP)
    setup_attributes(config, ep[CONF_CLUSTERS])
    add_ep(ep, config.get(CONF_ENDPOINT), config.get(CONF_USE_DEVICE_TYPE))
    return config


def validate_switch_esp32(config: ConfigType) -> ConfigType:
    if config[CONF_CLUSTER] == "on_off":
        ep = copy.deepcopy(SWITCH_EP_CONFIGS["on_off"])
        if config.get(CONF_DEVICE_CLASS) == DEVICE_CLASS_OUTLET:
            ep[CONF_DEVICE_TYPE] = "MAINS_POWER_OUTLET"
    else:
        if config.get(CONF_DEVICE_CLASS) == DEVICE_CLASS_OUTLET:
            _LOGGER.warning(
                "'device_class: outlet' has no effect with 'cluster: generic', "
                "use 'cluster: on_off' to expose a MAINS_POWER_OUTLET device type"
            )
        ep = copy.deepcopy(BINARY_OUTPUT_EP)
    setup_attributes(config, ep[CONF_CLUSTERS])
    add_ep(ep, config.get(CONF_ENDPOINT), config.get(CONF_USE_DEVICE_TYPE))
    return config


def validate_light_esp32(config: ConfigType) -> ConfigType:
    if not config.setdefault(CONF_USE_DEVICE_TYPE, True):
        raise cv.Invalid(
            f"'{CONF_USE_DEVICE_TYPE}' cannot be set to false for lights",
            path=[CONF_USE_DEVICE_TYPE],
        )
    return _register_attribute_ep(
        config, copy.deepcopy(LIGHT_EP), CONF_ZIGBEE_LIGHT, ZigbeeLight
    )


def _validate_endpoint(config: ConfigType) -> ConfigType:
    add_ep(config, config[CONF_NUMBER], CONF_DEVICE_TYPE in config)
    clusters = [
        (cl[CONF_CLUSTER_ID], cl[CONF_ROLE]) for cl in config.get(CONF_CLUSTERS, [])
    ]
    duplicates = [f"{cl[0]}({cl[1]})" for cl in set(clusters) if clusters.count(cl) > 1]
    if duplicates:
        raise cv.Invalid(f"Clusters {', '.join(duplicates)} defined more than once")
    return config


def _validate_cluster(config: ConfigType) -> ConfigType:
    cluster_id = config[CONF_CLUSTER_ID]
    if isinstance(cluster_id, int) and cluster_id >= 0xFC00:
        for attr in config.get(CONF_ATTRIBUTES, []):
            if CONF_ACCESS not in attr:
                raise cv.Invalid(
                    f"Attribute {attr[CONF_ATTRIBUTE_ID]} in custom cluster requires '{CONF_ACCESS}'."
                )
    attr_ids = [attr[CONF_ATTRIBUTE_ID] for attr in config.get(CONF_ATTRIBUTES, [])]
    duplicates = [str(attr) for attr in set(attr_ids) if attr_ids.count(attr) > 1]
    if duplicates:
        raise cv.Invalid(f"Attributes {', '.join(duplicates)} defined more than once")
    return config


def _validate_custom_attribute(config: ConfigType) -> ConfigType:
    validate_attributes(config)
    if config.get(CONF_REPORT) in ["enable", "force"]:
        if CONF_ACCESS in config:
            config[CONF_ACCESS] = (
                ATTR_ACCESS[config[CONF_ACCESS]] | ATTR_ACCESS["REPORT"]
            )
        elif CONF_ID not in config:
            raise cv.Invalid(
                f"{CONF_REPORT} can only be used together with {CONF_ACCESS} or {CONF_ID}",
                path=[CONF_REPORT],
            )
    if (length := config.get(CONF_MAX_LENGTH)) and (
        config[CONF_TYPE] != "STRING" or CONF_ID not in config
    ):
        raise cv.Invalid(
            f"{CONF_MAX_LENGTH} can only be used together with {CONF_ID} and type 'string'",
            path=[CONF_MAX_LENGTH],
        )
    if (
        length
        and (value := config.get(CONF_VALUE))
        and (len(value.encode("utf-8")) > length)
    ):
        raise cv.Invalid(
            f"'{value}' does not fit in string length '{length}' defined by {CONF_MAX_LENGTH}",
            path=[CONF_MAX_LENGTH],
        )
    if config[CONF_TYPE] == "STRING":
        length = len(config[CONF_VALUE].encode("utf-8"))
        if length > 254:
            raise cv.Invalid(
                "String attributes must not exceed 254 UTF-8 bytes",
                path=[CONF_VALUE],
            )
    return config


_ESP32_ATTRIBUTE_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_ID): cv.declare_id(ZigbeeAttribute),
        cv.Required(CONF_ATTRIBUTE_ID): cv.uint16_t,
        cv.Required(CONF_TYPE): cv.enum(ATTR_TYPE, upper=True),
        cv.Optional(CONF_ACCESS): cv.enum(ATTR_ACCESS, upper=True),
        cv.Optional(CONF_VALUE): cv.valid,
        cv.Optional(CONF_REPORT): cv.enum(REPORT, lower=True),
        cv.Optional(CONF_MAX_LENGTH): cv.int_range(1, 254),
    }
)


_ESP32_CLUSTER_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_CLUSTER_ID): cv.Any(
            cv.enum(CLUSTER_ID, upper=True),
            cv.enum(CLUSTER_ID_BY_VALUE),
            cv.int_range(0xFC00, 0xFFFF),
        ),
        cv.Optional(CONF_ROLE, default="SERVER"): cv.one_of(
            "SERVER", "CLIENT", upper=True
        ),
        cv.Optional(CONF_ATTRIBUTES): cv.ensure_list(
            _ESP32_ATTRIBUTE_SCHEMA,
            _validate_custom_attribute,
        ),
    },
)


ESP32_ENDPOINT_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.Required(CONF_NUMBER): cv.int_range(1, CONF_MAX_EP_NUMBER),
            cv.Optional(CONF_DEVICE_TYPE): cv.Any(
                cv.enum(DEVICE_ID, upper=True), cv.int_range(0xFFF0, 0xFFFF)
            ),
            cv.Optional(CONF_CLUSTERS): cv.ensure_list(
                _ESP32_CLUSTER_SCHEMA,
                _validate_cluster,
            ),
        },
    ),
    _validate_endpoint,
)


def zigbee_require_vfs_select(config: ConfigType) -> ConfigType:
    """Register VFS select requirement during config validation."""
    # Zigbee uses esp_vfs_eventfd which requires VFS select support
    if CORE.is_esp32:
        require_vfs_select()
    return config


@coroutine_with_priority(CoroPriority.WORKAROUNDS)
async def _zigbee_add_sdkconfigs(config: ConfigType) -> None:
    """Add sdkconfigs late so they can overwrite esp32 defaults"""
    add_idf_sdkconfig_option("CONFIG_ZB_ENABLED", True)
    if config.get(CONF_ROUTER):
        add_idf_sdkconfig_option("CONFIG_ZB_ZCZR", True)
    else:
        add_idf_sdkconfig_option("CONFIG_ZB_ZED", True)
    if CONF_WIFI in CORE.config:
        add_idf_sdkconfig_option("CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE", 4096)


def add_zigbee_defines(ep_dict: dict[int, dict]) -> None:
    for ep in ep_dict.values():
        if (device_type := ep.get(CONF_DEVICE_TYPE)) in DEVICE_TYPES_WITH_HELPER_CASES:
            cg.add_define(f"USE_ZB_DEVICE_{device_type}")
        for cluster in ep.get(CONF_CLUSTERS, []):
            if (
                cluster_id := cluster[CONF_CLUSTER_ID]
            ) in CLUSTER_ID and cluster_id not in (
                "BASIC",
                "IDENTIFY",
            ):
                cg.add_define(f"USE_ZB_CLUSTER_{cluster_id}")


_request_setup_slot = cg.slot_counter("ZIGBEE_MAX_SETUPS")


def register_setup_hook(zb: MockObj, entity: MockObj) -> None:
    """Register a setup hook that runs from ZigbeeComponent::setup after
    ezb_af_device_desc_register and before esp_zigbee_start.
    The entity needs a zb_setup() method."""
    _request_setup_slot()
    cg.add(zb.add_setup_callback(cg.RawExpression(f"[]() {{ {entity}->zb_setup(); }}")))


_request_report_slot = cg.slot_counter("ZIGBEE_MAX_REPORTS")


def register_report(config: ConfigType, var: cg.Pvariable) -> None:
    if (report := config.get(CONF_REPORT)) in ("enable", "force"):
        cg.add(var.set_report(report))
        _request_report_slot()


def _value_expression(attr_type: str, value: Any) -> Any:
    """An attribute's value; a finite DOUBLE skips the f suffix of a float literal."""
    if attr_type == "DOUBLE" and math.isfinite(value):
        return cg.RawExpression(repr(value))
    return value


async def attributes_to_code(
    var: cg.Pvariable, ep_num: int, cl: dict[str, Any]
) -> None:
    cluster_id = CLUSTER_ID.get(cl[CONF_CLUSTER_ID], cl[CONF_CLUSTER_ID])
    role = CLUSTER_ROLE[cl[CONF_ROLE]]
    for attr in cl.get(CONF_ATTRIBUTES, []):
        attr_type = attr[CONF_TYPE]
        template_arg = cg.TemplateArguments(get_c_type(attr_type))
        if attr.get(CONF_ID) is None:
            cg.add(
                var.add_attr(
                    template_arg,
                    ep_num,
                    cluster_id,
                    role,
                    attr[CONF_ATTRIBUTE_ID],
                    ATTR_TYPE[attr_type],
                    attr.get(CONF_ACCESS, 0),
                    _value_expression(attr_type, attr[CONF_VALUE]),
                )
            )
            continue
        attr_var = await cg.new_component(
            attr,
            var,
            ep_num,
            cluster_id,
            role,
            attr[CONF_ATTRIBUTE_ID],
            ATTR_TYPE[attr_type],
            attr.get(CONF_SCALE, 1),
            attr.get(CONF_MAX_LENGTH, 254),
        )

        cg.add(
            attr_var.add_attr(
                template_arg,
                attr.get(CONF_ACCESS, 0),
                _value_expression(attr_type, attr[CONF_VALUE]),
            )
        )
        register_report(attr, attr_var)


async def esp32_to_code(config: ConfigType) -> "MockObj":
    add_idf_component(
        name="espressif/esp-zigbee-lib",
        ref="2.1.1",
    )

    # Zigbee's crypto platform uses AES-CCM directly.
    # Keep the esp32 component from trimming them out of mbedTLS.
    require_mbedtls_tls_extras({"CONFIG_MBEDTLS_CCM_C"})
    # The Zigbee 4.0 dynamic link key exchange uses Curve25519
    require_mbedtls_curve25519()

    if CONF_WIFI in CORE.config:
        # zigbee_esp32.cpp uses esp_coexist.h when WiFi is present
        include_builtin_idf_component("esp_coex")

    # add sdkconfigs later so they can overwrite esp32 defaults
    CORE.add_job(_zigbee_add_sdkconfigs, config)

    # add partitions for zigbee
    add_partition("zb_fct", "data", "fat", 0x1000)  # 4KB, minimum size

    # create endpoints
    zb_data = CORE.data.get(KEY_ZIGBEE, {})
    ep_dict: dict[int, dict] = zb_data.get(KEY_ZIGBEE_EP, {})
    add_zigbee_defines(ep_dict)

    # setup zigbee components
    var = await cg.new_component(config)
    if config.get(CONF_SLEEPY):
        cg.add(var.set_sleepy(True))
    if (keep_alive := config.get(CONF_POLLING_INTERVAL, 3000)) != 3000:
        cg.add(var.set_keep_alive(keep_alive))
    cg.add_optional(var.set_manufacturer_code, config.get(CONF_MANUFACTURER_CODE))
    cg.add(
        var.set_basic_cluster(
            config[CONF_MODEL],
            config[CONF_MANUFACTURER],
            zb_data[KEY_ZIGBEE_AREA_STR],
            zb_data[KEY_ZIGBEE_VERSION_STR],
            POWER_SOURCE[config[CONF_POWER_SOURCE]],
            config[CONF_VERSION],
        )
    )
    for ep_num, ep in ep_dict.items():
        cg.add(
            var.create_default_cluster(
                ep_num, DEVICE_ID.get(ep[CONF_DEVICE_TYPE], ep[CONF_DEVICE_TYPE])
            )
        )
        for cl in ep.get(CONF_CLUSTERS, []):
            cg.add(
                var.add_cluster(
                    ep_num,
                    CLUSTER_ID.get(cl[CONF_CLUSTER_ID], cl[CONF_CLUSTER_ID]),
                    CLUSTER_ROLE[cl[CONF_ROLE]],
                )
            )
            await attributes_to_code(var, ep_num, cl)
    return var


async def add_component(entity: cg.MockObj, config: ConfigType) -> None:
    attrs = config.get(KEY_ZIGBEE_ATTRIBUTES, [])
    for attr in attrs:
        zb_attr = await cg.get_variable(attr[CONF_ID])
        template_arg = cg.TemplateArguments(get_c_type(attr[CONF_TYPE]))
        if attr.get(CONF_LAMBDA) is not None:
            lambda_ = await cg.process_lambda(
                attr[CONF_LAMBDA],
                [(cg.float_, "x")],
                return_type=get_c_type(attr[CONF_TYPE]),
            )
            cg.add(zb_attr.connect(template_arg, entity, lambda_))
        else:
            cg.add(zb_attr.connect(template_arg, entity))


async def _add_attribute_entity(
    entity: cg.MockObj, config: ConfigType, id_key: str
) -> None:
    zb = await cg.get_variable(config[CONF_ZIGBEE_ID])
    var = cg.new_Pvariable(
        config[id_key],
        zb,
        config[KEY_ZIGBEE_EP][CONF_NUMBER],
        entity,
    )
    await cg.register_component(var, {})
    register_report(config, var)


async def add_number(entity: cg.MockObj, config: ConfigType) -> None:
    await _add_attribute_entity(entity, config, CONF_ZIGBEE_NUMBER)


async def add_light(entity: cg.MockObj, config: ConfigType) -> None:
    await _add_attribute_entity(entity, config, CONF_ZIGBEE_LIGHT)
    enable_caller_id()
    enable_publish_reason()
    # level and color control clusters are added in setup, only for lights that have them
    if (type_ := light_type(config)) == LightType.BINARY:
        return
    cg.add_define("USE_ZB_CLUSTER_LEVEL")
    if type_ != LightType.BRIGHTNESS_ONLY:
        cg.add_define("USE_ZB_CLUSTER_COLOR_CONTROL")


def find_attr(id):
    zb_data = CORE.data.get(KEY_ZIGBEE, {})
    ep_dict: dict[int, dict] = zb_data.get(KEY_ZIGBEE_EP, {})
    for ep in ep_dict.values():
        for cl in ep.get(CONF_CLUSTERS, []):
            for attr in cl.get(CONF_ATTRIBUTES, []):
                if attr.get(CONF_ID) == id:
                    return attr
    raise EsphomeError(f"Zigbee: Cannot find attribute {id}.")


ZIGBEE_ACTION_SCHEMA_ESP32 = automation.maybe_simple_id(
    cv.All(
        cv.Schema(
            {
                cv.GenerateID(): cv.use_id(ZigbeeComponent),
            },
        ),
        cv.requires_component(ESP32_DOMAIN),
    )
)

automation.register_apply_action(
    "zigbee.report",
    ZIGBEE_ACTION_SCHEMA_ESP32,
    automation.ApplyCall("report()"),
)

ZIGBEE_ATTRIBUTE_ACTION_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ID): cv.use_id(ZigbeeAttribute),
    }
)

ZIGBEE_SET_ATTR_SCHEMA = cv.All(
    automation.maybe_simple_id(
        ZIGBEE_ATTRIBUTE_ACTION_SCHEMA.extend(
            cv.Schema(
                {
                    cv.Required(CONF_VALUE): cv.templatable(cv.valid),
                }
            ),
        )
    ),
)


@automation.register_action(
    "zigbee.set_attr", automation.ApplyAction, ZIGBEE_SET_ATTR_SCHEMA, synchronous=True
)
async def zigbee_set_attr_to_code(config, action_id, template_arg, args):
    attr = find_attr(config[CONF_ID])
    attr_type = attr[CONF_TYPE]
    parent = automation.parent_ref(await cg.get_variable(config[CONF_ID]))
    value = config[CONF_VALUE]
    c_type = get_c_type(attr_type)
    if isinstance(value, Lambda):
        # use std::string for lambdas
        if attr_type == "STRING":
            c_type = cg.std_string
        value = await automation.call_user_lambda(value, args, c_type)
    else:
        try:
            value = get_cv_by_type(attr_type)(value)
            value = _value_expression(attr_type, value)
            if attr_type == "STRING":
                if (length := len(value.encode("utf-8"))) > 254:
                    raise cv.Invalid(
                        f"String attributes must not exceed 254 UTF-8 bytes in attribute {attr[CONF_ATTRIBUTE_ID]}",
                        path=[CONF_VALUE],
                    )
                if length > (max_len := attr.get(CONF_MAX_LENGTH, 254)):
                    raise cv.Invalid(
                        f"'{value}' does not fit in string length '{max_len}' defined by {CONF_MAX_LENGTH} in attribute {attr[CONF_ATTRIBUTE_ID]}",
                        path=[CONF_VALUE],
                    )
        except voluptuous.error.Invalid as e:
            raise EsphomeError(e) from e
    text = str(cg.statement(parent.set_attr(cg.TemplateArguments(c_type), value)))
    return automation.apply_statements_action(action_id, template_arg, args, [text])
