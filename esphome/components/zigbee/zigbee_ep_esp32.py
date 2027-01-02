from typing import Any

from esphome.components.const import CONF_DEVICE_TYPE, CONF_ROLE, CONF_SCALE
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_LAMBDA,
    CONF_NUMBER,
    CONF_TYPE,
    CONF_VALUE,
    DEVICE_CLASS_ATMOSPHERIC_PRESSURE,
    DEVICE_CLASS_CARBON_DIOXIDE,
    DEVICE_CLASS_HUMIDITY,
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_OCCUPANCY,
    DEVICE_CLASS_PM25,
    DEVICE_CLASS_PRESSURE,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLUME_FLOW_RATE,
    UNIT_CELSIUS,
    UNIT_CUBIC_METER_PER_HOUR,
    UNIT_HECTOPASCAL,
    UNIT_LITRE_PER_HOUR,
    UNIT_LUX,
    UNIT_MICROGRAMS_PER_CUBIC_METER,
    UNIT_PARTS_PER_MILLION,
    UNIT_PASCAL,
    UNIT_PERCENT,
)
from esphome.core import CORE, Lambda

from .const import (
    CONF_ATTRIBUTE_ID,
    CONF_ATTRIBUTES,
    CONF_CLUSTER_ID,
    CONF_CLUSTERS,
    CONF_MAX_EP_NUMBER,
    CONF_USE_DEVICE_TYPE,
    KEY_ZIGBEE,
)
from .const_esp32 import (
    ALLOWED_UNITS,
    CLUSTER_ID_BY_VALUE,
    CONNECT,
    KEY_ZIGBEE_EP,
    KEY_ZIGBEE_EP_NO_NUM,
    KEY_ZIGBEE_FIRST_EP_CL,
)

_KEY_EP_REFS = "ep_refs"
_MERGE_ATTRIBUTES = "_merge_attributes"


def _normalize_cluster_ids(clusters: list[dict[str, Any]]) -> None:
    for cluster in clusters:
        cluster_id = cluster[CONF_CLUSTER_ID]
        if not isinstance(cluster_id, int) or isinstance(cluster_id, bool):
            continue
        if (cluster_name := CLUSTER_ID_BY_VALUE.get(cluster_id)) is not None:
            cluster[CONF_CLUSTER_ID] = cluster_name
        elif not 0xFC00 <= cluster_id <= 0xFFFF:
            raise cv.Invalid(
                f"Unsupported Zigbee cluster ID {cluster_id:#06x}; "
                "custom cluster IDs must be in the range 0xFC00-0xFFFF."
            )


# endpoint configs:
ANALOG_INPUT_EP = {
    CONF_CLUSTERS: [
        {
            CONF_CLUSTER_ID: "ANALOG_INPUT",
            CONF_ROLE: "SERVER",
            CONF_ATTRIBUTES: [
                {
                    CONF_ATTRIBUTE_ID: 0x55,
                    CONF_TYPE: "SINGLE",
                    CONNECT: True,
                },
                {
                    CONF_ATTRIBUTE_ID: 0x51,
                    CONF_TYPE: "BOOL",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x6F,
                    CONF_TYPE: "MAP8",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x1C,
                    CONF_TYPE: "STRING",
                },
            ],
        },
    ],
}

ANALOG_OUTPUT_EP = {
    CONF_CLUSTERS: [
        {
            CONF_CLUSTER_ID: "ANALOG_OUTPUT",
            CONF_ROLE: "SERVER",
            CONF_ATTRIBUTES: [
                {
                    CONF_ATTRIBUTE_ID: 0x51,
                    CONF_TYPE: "BOOL",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x6F,
                    CONF_TYPE: "MAP8",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x1C,
                    CONF_TYPE: "STRING",
                },
            ],
        },
    ],
}

BINARY_INPUT_EP = {
    CONF_DEVICE_TYPE: "SIMPLE_SENSOR",
    CONF_CLUSTERS: [
        {
            CONF_CLUSTER_ID: "BINARY_INPUT",
            CONF_ROLE: "SERVER",
            CONF_ATTRIBUTES: [
                {
                    CONF_ATTRIBUTE_ID: 0x55,
                    CONF_TYPE: "BOOL",
                    CONNECT: True,
                },
                {
                    CONF_ATTRIBUTE_ID: 0x51,
                    CONF_TYPE: "BOOL",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x6F,
                    CONF_TYPE: "MAP8",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x1C,
                    CONF_TYPE: "STRING",
                },
            ],
        },
    ],
}

BINARY_OUTPUT_EP = {
    CONF_CLUSTERS: [
        {
            CONF_CLUSTER_ID: "BINARY_OUTPUT",
            CONF_ROLE: "SERVER",
            CONF_ATTRIBUTES: [
                {
                    CONF_ATTRIBUTE_ID: 0x55,
                    CONF_TYPE: "BOOL",
                    CONNECT: True,
                },
                {
                    CONF_ATTRIBUTE_ID: 0x51,
                    CONF_TYPE: "BOOL",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x6F,
                    CONF_TYPE: "MAP8",
                },
                {
                    CONF_ATTRIBUTE_ID: 0x1C,
                    CONF_TYPE: "STRING",
                },
            ],
        },
    ],
}


# Lights add the level and color control clusters in setup(), from the light's traits
LIGHT_EP = {
    CONF_DEVICE_TYPE: "CUSTOM_GATEWAY",
    CONF_CLUSTERS: [
        {
            CONF_CLUSTER_ID: "ON_OFF",
            CONF_ROLE: "SERVER",
            CONF_ATTRIBUTES: [
                {CONF_ATTRIBUTE_ID: 0x4000, CONF_TYPE: "BOOL", CONF_VALUE: True},
                {CONF_ATTRIBUTE_ID: 0x4001, CONF_TYPE: "UINT16", CONF_VALUE: 0},
                {CONF_ATTRIBUTE_ID: 0x4002, CONF_TYPE: "UINT16", CONF_VALUE: 0},
            ],
        },
        {
            CONF_CLUSTER_ID: "GROUPS",
            CONF_ROLE: "SERVER",
        },
        {
            CONF_CLUSTER_ID: "SCENES",
            CONF_ROLE: "SERVER",
        },
    ],
}


def _pressure_ep(device_type: bool = False) -> dict[str, Any]:
    ep = {
        ALLOWED_UNITS: [UNIT_HECTOPASCAL, UNIT_PASCAL],
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "PRESSURE_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "INT16",
                        CONNECT: True,
                        CONF_SCALE: {
                            UNIT_HECTOPASCAL: 1,
                            UNIT_PASCAL: 0.01,
                        },
                    },
                ],
            },
        ],
    }
    if device_type:
        ep[CONF_DEVICE_TYPE] = (
            "PRESSURE_SENSOR"  # Sensor that measures pressure of liquids like water
        )
    return ep


SENSOR_EP_CONFIGS: dict[str, dict[str, Any]] = {
    DEVICE_CLASS_TEMPERATURE: {
        ALLOWED_UNITS: [UNIT_CELSIUS],
        CONF_DEVICE_TYPE: "TEMPERATURE_SENSOR",
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "TEMPERATURE_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "INT16",
                        CONF_SCALE: 100,
                        CONNECT: True,
                    },
                ],
            },
        ],
    },
    DEVICE_CLASS_HUMIDITY: {
        ALLOWED_UNITS: [UNIT_PERCENT],
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "REL_HUMIDITY_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "UINT16",
                        CONF_SCALE: 100,
                        CONNECT: True,
                    },
                ],
            },
        ],
    },
    DEVICE_CLASS_ATMOSPHERIC_PRESSURE: _pressure_ep(),
    DEVICE_CLASS_PRESSURE: _pressure_ep(device_type=True),
    DEVICE_CLASS_VOLUME_FLOW_RATE: {
        ALLOWED_UNITS: [UNIT_LITRE_PER_HOUR, UNIT_CUBIC_METER_PER_HOUR],
        CONF_DEVICE_TYPE: "FLOW_SENSOR",
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "FLOW_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "UINT16",
                        CONNECT: True,
                        CONF_SCALE: {
                            UNIT_LITRE_PER_HOUR: 0.01,
                            UNIT_CUBIC_METER_PER_HOUR: 10,
                        },
                    },
                ],
            },
        ],
    },
    DEVICE_CLASS_ILLUMINANCE: {
        ALLOWED_UNITS: [UNIT_LUX],
        CONF_DEVICE_TYPE: "LIGHT_SENSOR",
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ILLUMINANCE_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "UINT16",
                        CONF_LAMBDA: cv.lambda_(
                            Lambda(
                                "if (x < 0.0f || std::isnan(x)) return 0xFFFF;"  # NaN
                                " if (x < 1.0f) return 0;"  # too small to measure
                                " const float v = log10(x)*10000 + 1;"
                                " return v > 65534.0f ? 0xFFFE : (uint16_t) lroundf(v);"  # clamp to 0xFFFE if too large
                            )
                        ),
                        CONNECT: True,
                    },
                ],
            },
        ],
    },
    DEVICE_CLASS_PM25: {
        ALLOWED_UNITS: [UNIT_MICROGRAMS_PER_CUBIC_METER],
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "PM2_5_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "SINGLE",
                        CONNECT: True,
                    },
                    {
                        CONF_ATTRIBUTE_ID: 0x2,
                        CONF_TYPE: "SINGLE",
                        CONF_VALUE: 9999,  # overwrite default 1.0
                    },
                ],
            },
        ],
    },
    DEVICE_CLASS_CARBON_DIOXIDE: {
        ALLOWED_UNITS: [UNIT_PARTS_PER_MILLION],
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "CARBON_DIOXIDE_MEASUREMENT",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0000,
                        CONF_TYPE: "SINGLE",
                        CONNECT: True,
                        CONF_SCALE: 0.000001,
                    },
                    {CONF_ATTRIBUTE_ID: 0x0001, CONF_TYPE: "SINGLE", CONF_VALUE: 0.0},
                    {CONF_ATTRIBUTE_ID: 0x0002, CONF_TYPE: "SINGLE", CONF_VALUE: 0.1},
                ],
            },
        ],
    },
}

BINARY_SENSOR_EP_CONFIGS: dict[str, dict[str, Any]] = {
    DEVICE_CLASS_OCCUPANCY: {
        CONF_DEVICE_TYPE: "OCCUPANCY_SENSOR",
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "OCCUPANCY_SENSING",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "MAP8",
                        CONNECT: True,
                    },
                    {
                        CONF_ATTRIBUTE_ID: 0x1,
                        CONF_TYPE: "ENUM8",
                        CONF_VALUE: 0,  # hardcode PIR for now as ultrasonic or physical contact is unlikely
                    },
                    {
                        CONF_ATTRIBUTE_ID: 0x2,
                        CONF_TYPE: "MAP8",
                        CONF_VALUE: 0b00000001,  # hardcode PIR for now as ultrasonic or physical contact is unlikely
                    },
                ],
            },
        ],
    },
}

SWITCH_EP_CONFIGS: dict[str, dict[str, Any]] = {
    "on_off": {
        CONF_DEVICE_TYPE: "ON_OFF_OUTPUT",
        CONF_CLUSTERS: [
            {
                CONF_CLUSTER_ID: "ON_OFF",
                CONF_ROLE: "SERVER",
                CONF_ATTRIBUTES: [
                    {
                        CONF_ATTRIBUTE_ID: 0x0,
                        CONF_TYPE: "BOOL",
                        CONNECT: True,
                    },
                ],
            },
        ],
    },
}


def _get_next_ep_num(eps: list[int]) -> int:
    try:
        ep_num = [i for i in range(1, CONF_MAX_EP_NUMBER + 1) if i not in eps][0]
        eps.append(ep_num)
    except IndexError as e:
        raise cv.Invalid(
            f"Too many devices. Zigbee can define only {CONF_MAX_EP_NUMBER} endpoints."
        ) from e
    return ep_num


def _compare_clusters(
    existing_cl_list: list[dict[str, Any]],
    cl_list: list[dict[str, Any]],
) -> list[tuple[str | int, str]]:
    existing_clusters = [
        (cl[CONF_CLUSTER_ID], cl[CONF_ROLE]) for cl in existing_cl_list
    ]
    return [
        cluster
        for cluster in [(cl[CONF_CLUSTER_ID], cl[CONF_ROLE]) for cl in cl_list]
        if cluster in existing_clusters
    ]


def _merge_cluster_attributes(
    existing_cl_list: list[dict[str, Any]],
    cl_list: list[dict[str, Any]],
    clusters: list[tuple[str | int, str]],
) -> tuple[str | int, str, int] | None:
    attributes_to_add: list[tuple[list[dict[str, Any]], dict[str, Any]]] = []
    for cluster_id, role in clusters:
        existing_cluster = next(
            cluster
            for cluster in existing_cl_list
            if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) == (cluster_id, role)
        )
        incoming_cluster = next(
            cluster
            for cluster in cl_list
            if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) == (cluster_id, role)
        )
        existing_attributes = existing_cluster.setdefault(CONF_ATTRIBUTES, [])
        for incoming_attribute in incoming_cluster.get(CONF_ATTRIBUTES, []):
            existing_attribute = next(
                (
                    attribute
                    for attribute in existing_attributes
                    if attribute[CONF_ATTRIBUTE_ID]
                    == incoming_attribute[CONF_ATTRIBUTE_ID]
                ),
                None,
            )
            if existing_attribute is None:
                attributes_to_add.append((existing_attributes, incoming_attribute))
            elif (
                existing_attribute != incoming_attribute
                or existing_attribute.get(CONF_ID) is not None
                or incoming_attribute.get(CONF_ID) is not None
            ):
                return (
                    cluster_id,
                    role,
                    incoming_attribute[CONF_ATTRIBUTE_ID],
                )

    for existing_attributes, incoming_attribute in attributes_to_add:
        existing_attributes.append(incoming_attribute)
    return None


def _merge_endpoints(
    existing_ep: dict[str, Any],
    ep: dict[str, Any],
    use_type: bool | None,
    merge_attributes: bool,
) -> bool:
    existing_clusters = existing_ep.get(CONF_CLUSTERS, [])
    incoming_clusters = ep.get(CONF_CLUSTERS, [])
    clusters = _compare_clusters(existing_clusters, incoming_clusters)
    if clusters and not merge_attributes:
        return False
    if (
        ep.get(CONF_DEVICE_TYPE)
        and existing_ep.get(CONF_DEVICE_TYPE)
        and ep.get(CONF_DEVICE_TYPE) != existing_ep.get(CONF_DEVICE_TYPE)
    ):
        return False
    if (
        ep.get(CONF_DEVICE_TYPE)
        and not existing_ep.get(CONF_DEVICE_TYPE)
        and existing_ep.get(CONF_USE_DEVICE_TYPE)
    ):
        return False
    if existing_ep.get(CONF_DEVICE_TYPE) and not ep.get(CONF_DEVICE_TYPE) and use_type:
        return False
    if (
        clusters
        and _merge_cluster_attributes(existing_clusters, incoming_clusters, clusters)
        is not None
    ):
        return False
    if use_type:
        existing_ep[CONF_USE_DEVICE_TYPE] = use_type
    if ep.get(CONF_DEVICE_TYPE):
        existing_ep[CONF_DEVICE_TYPE] = ep[CONF_DEVICE_TYPE]
    existing_ep.setdefault(CONF_CLUSTERS, []).extend(
        cluster
        for cluster in incoming_clusters
        if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) not in clusters
    )
    ep_list: list[dict] = existing_ep.setdefault(_KEY_EP_REFS, [])
    ep_list.extend(ep.pop(_KEY_EP_REFS, []))
    return True


def _validate_endpoints(ep_dict: dict[int, dict]) -> None:
    """Validate endpoint device type selection before endpoint creation.

    This resolves any deferred device type selections stored in CONF_USE_DEVICE_TYPE,
    ensuring each endpoint has at most one active device type.
    """
    for num, ep in ep_dict.items():
        types_dict = ep.get(CONF_USE_DEVICE_TYPE)
        if not types_dict:
            continue
        if len(types_dict) == 1:
            ep[CONF_DEVICE_TYPE] = list(types_dict.keys())[0]
            del ep[CONF_USE_DEVICE_TYPE]
            continue
        types_list = [t[0] for t in types_dict.items() if t[1]]
        if len(types_list) > 1:
            raise cv.Invalid(
                f"There is more than one component with endpoint: {num} and {CONF_USE_DEVICE_TYPE}: True"
            )
        if not types_list:
            raise cv.Invalid(
                f"Multiple device types on endpoint: {num}. Set {CONF_USE_DEVICE_TYPE}: True on one component."
            )
        ep[CONF_DEVICE_TYPE] = types_list[0]
        del ep[CONF_USE_DEVICE_TYPE]


def create_ep(router: bool) -> None:
    """Finalize Zigbee endpoint creation and normalize endpoint storage.

    Validate endpoints, merge endpoints, and assign numbers to endpoints without an explicit number.
    This is called from final_validate.

    Args:
        router: Whether the device is acting as a Zigbee router.
    """
    zb_data = CORE.data.setdefault(KEY_ZIGBEE, {})
    ep_dict: dict[int, dict] = zb_data.setdefault(KEY_ZIGBEE_EP, {})
    ep_list: list[dict] = zb_data.setdefault(KEY_ZIGBEE_EP_NO_NUM, [])
    _validate_endpoints(ep_dict)
    # create dummy endpoint if list is empty
    if not ep_dict and not ep_list:
        ep_type = "CUSTOM_ATTR"
        if router:
            ep_type = "RANGE_EXTENDER"
        ep_dict[1] = {CONF_DEVICE_TYPE: ep_type}
    if ep_list:
        # merge endpoint with different clusters
        ep_list_new: list[dict] = []
        for ep in ep_list:
            added = False
            merge_attributes = ep.pop(_MERGE_ATTRIBUTES, False)
            for existing_ep in ep_list_new:
                if _merge_endpoints(
                    existing_ep,
                    ep,
                    ep.get(CONF_USE_DEVICE_TYPE),
                    merge_attributes,
                ):
                    added = True
                    break
            if not added:
                ep_list_new.append(ep)

        # Add endpoints with no number to the endpoint dict with a new number
        eps = list(ep_dict.keys())
        for ep in ep_list_new:
            ep_num = _get_next_ep_num(eps)
            for ep_ref in ep.pop(_KEY_EP_REFS, ()):
                ep_ref[CONF_NUMBER] = ep_num
            ep_dict[ep_num] = ep

        # clear list so that it is not processed again
        del zb_data[KEY_ZIGBEE_EP_NO_NUM]
    # Add clusters to first ep
    cl_list: list[dict] = zb_data.setdefault(KEY_ZIGBEE_FIRST_EP_CL, [])
    if cl_list:
        first_ep = ep_dict[get_first_ep_num()]
        first_ep.setdefault(CONF_CLUSTERS, [])
        mergeable_clusters = {
            (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE])
            for cluster in cl_list
            if cluster.pop(_MERGE_ATTRIBUTES, False)
        }
        if clusters := _compare_clusters(first_ep[CONF_CLUSTERS], cl_list):
            non_mergeable_clusters = [
                cluster for cluster in clusters if cluster not in mergeable_clusters
            ]
            if non_mergeable_clusters:
                cluster_id, role = non_mergeable_clusters[0]
                raise cv.Invalid(
                    f"Endpoint {get_first_ep_num()} has more than one cluster with cluster id "
                    f"{cluster_id} and role {role}."
                )
            conflicting_attribute = _merge_cluster_attributes(
                first_ep[CONF_CLUSTERS], cl_list, clusters
            )
            if conflicting_attribute is not None:
                cluster_id, role, attribute_id = conflicting_attribute
                raise cv.Invalid(
                    f"Endpoint {get_first_ep_num()} has conflicting attribute id "
                    f"{attribute_id} in cluster {cluster_id} with role {role}."
                )
        existing_cluster_keys = {
            (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE])
            for cluster in first_ep[CONF_CLUSTERS]
        }
        first_ep[CONF_CLUSTERS].extend(
            cluster
            for cluster in cl_list
            if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE])
            not in existing_cluster_keys
        )
        del zb_data[KEY_ZIGBEE_FIRST_EP_CL]

    # Add default device type to endpoints that have none
    for ep in ep_dict.values():
        if not ep.get(CONF_DEVICE_TYPE):
            ep[CONF_DEVICE_TYPE] = "CUSTOM_ATTR"


def get_first_ep_num() -> int | None:
    """Return the number of the first endpoint."""
    zb_data = CORE.data.setdefault(KEY_ZIGBEE, {})
    ep_dict: dict[int, dict] = zb_data.setdefault(KEY_ZIGBEE_EP, {})
    if ep_dict:
        return min(ep_dict.keys())
    return None


def add_ep(
    ep: dict[str, Any],
    ep_num: int | None,
    use_type: bool | None,
    merge_attributes: bool = False,
    ep_ref: dict[str, Any] | None = None,
) -> None:
    """Add a Zigbee endpoint configuration to CORE.data.

    Args:
        ep: Endpoint configuration dictionary.
        ep_num: Optional explicit endpoint number.
        use_type: Optional boolean indicating whether this component's device type should be
        used for the endpoint (True claims it, False drops it, None leaves it as a candidate).
        merge_attributes: Merge attributes in a cluster that is already in the list
    """
    zb_data = CORE.data.setdefault(KEY_ZIGBEE, {})
    _normalize_cluster_ids(ep.get(CONF_CLUSTERS, []))
    if ep_ref is not None:
        if ep_num is not None:
            ep_ref[CONF_NUMBER] = ep_num
        else:
            ep.setdefault(_KEY_EP_REFS, []).append(ep_ref)
    if use_type is False:
        ep.pop(CONF_DEVICE_TYPE, None)
    if ep_num is None:
        if use_type:
            ep[CONF_USE_DEVICE_TYPE] = use_type
        if merge_attributes:
            ep[_MERGE_ATTRIBUTES] = True
        ep_list: list[dict] = zb_data.setdefault(KEY_ZIGBEE_EP_NO_NUM, [])
        ep_list.append(ep)
    else:
        ep_dict: dict[int, dict] = zb_data.setdefault(KEY_ZIGBEE_EP, {})
        if ep_num in ep_dict:
            # check if the existing endpoint has same clusters
            existing_ep = ep_dict[ep_num]
            existing_clusters = existing_ep.get(CONF_CLUSTERS, [])
            incoming_clusters = ep.get(CONF_CLUSTERS, [])
            if clusters := _compare_clusters(
                existing_clusters,
                incoming_clusters,
            ):
                if merge_attributes:
                    conflicting_attribute = _merge_cluster_attributes(
                        existing_clusters, incoming_clusters, clusters
                    )
                    if conflicting_attribute is not None:
                        cluster_id, role, attribute_id = conflicting_attribute
                        raise cv.Invalid(
                            f"Endpoint {ep_num} has conflicting attribute id "
                            f"{attribute_id} in cluster {cluster_id} with role {role}."
                        )
                else:
                    raise cv.Invalid(
                        f"Endpoint {ep_num} has more than one cluster with cluster id "
                        f"{clusters[0][0]} and role {clusters[0][1]}."
                    )
            if ep.get(CONF_DEVICE_TYPE) or use_type:
                types_dict = existing_ep.setdefault(CONF_USE_DEVICE_TYPE, {})
                if not types_dict.get(ep.get(CONF_DEVICE_TYPE)) or use_type:
                    types_dict[ep.get(CONF_DEVICE_TYPE)] = use_type
            existing_ep.setdefault(CONF_CLUSTERS, []).extend(
                cluster
                for cluster in incoming_clusters
                if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) not in clusters
            )
        else:
            if use_type or ep.get(CONF_DEVICE_TYPE):
                ep[CONF_USE_DEVICE_TYPE] = {ep.get(CONF_DEVICE_TYPE): use_type}
            ep_dict[ep_num] = ep


def add_clusters_to_first_ep(
    cl: list[dict[str, Any]], merge_attributes: bool = False
) -> None:
    """Add a list of Zigbee clusters to CORE.data.

    Args:
        cl: list of cluster dictionaries.
    """
    _normalize_cluster_ids(cl)
    zb_data = CORE.data.setdefault(KEY_ZIGBEE, {})
    cl_list: list[dict] = zb_data.setdefault(KEY_ZIGBEE_FIRST_EP_CL, [])
    if clusters := _compare_clusters(
        cl_list,
        cl,
    ):
        if merge_attributes:
            conflicting_attribute = _merge_cluster_attributes(cl_list, cl, clusters)
            if conflicting_attribute is not None:
                cluster_id, role, attribute_id = conflicting_attribute
                raise cv.Invalid(
                    f"Cluster {cluster_id} with role {role} has conflicting attribute id "
                    f"{attribute_id}."
                )
        else:
            raise cv.Invalid(
                f"Only one cluster with cluster id {clusters[0][0]} and role {clusters[0][1]} "
                "can be added to first endpoint."
            )
    cl_list.extend(
        cluster
        for cluster in cl
        if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) not in clusters
    )
    if merge_attributes:
        mergeable_cluster_keys = {
            (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) for cluster in cl
        }
        for cluster in cl_list:
            if (cluster[CONF_CLUSTER_ID], cluster[CONF_ROLE]) in mergeable_cluster_keys:
                cluster[_MERGE_ATTRIBUTES] = True
