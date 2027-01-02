"""Constant App lists of entities, devices and areas, emitted by codegen."""

from dataclasses import dataclass, field

from esphome.core import CORE, EsphomeError, core_data_accessor, coroutine_with_priority
from esphome.core.entity_types import DATETIME_SUBTYPES, ENTITY_PLATFORMS
from esphome.cpp_generator import (
    AFTER_ALL_JOBS,
    Expression,
    MockObj,
    RawExpression,
    add_define,
    defined_values,
    extern_progmem_table,
    is_static_pointer,
    no_static_address_error,
    require_static_address,
    static_pointer_address,
)

DOMAIN = "app_lists"


def _upper(platform: str) -> str:
    upper = platform.upper()
    return f"DATETIME_{upper}" if platform in DATETIME_SUBTYPES else upper


ENTITY_LISTS: dict[str, str] = {
    platform: _upper(platform) for platform in ENTITY_PLATFORMS
}


def use_define(platform: str) -> str:
    return f"USE_{_upper(platform)}"


_DEVICES_AND_AREAS = "devices and areas come from the YAML devices: and areas: lists"
# Lists that are not entity types: (list name, USE_* that test harnesses define directly and that
# then still needs an empty table, count define, reason the count is fixed). USE_DEVICES and USE_AREAS
# are only ever added together with their entries, and USE_AREAS promises at least one area.
_FIXED_LISTS: tuple[tuple[str, str | None, str, str], ...] = (
    ("DEVICE", None, "ESPHOME_DEVICE_COUNT", _DEVICES_AND_AREAS),
    ("AREA", None, "ESPHOME_AREA_COUNT", _DEVICES_AND_AREAS),
    (
        "SERIAL_PROXY",
        "USE_SERIAL_PROXY",
        "SERIAL_PROXY_COUNT",
        "serial proxies come from the YAML serial_proxy: list",
    ),
)


@dataclass
class AppListsState:
    # The variables in each list; their addresses are read when the lists are emitted, after any
    # LatePvariable.define()
    lists: dict[str, list[MockObj]] = field(default_factory=dict)
    # EntityInfo records; setup() refers to them by index
    infos: list[Expression] = field(default_factory=list)
    emitted: bool = False


_get_state = core_data_accessor(DOMAIN, AppListsState)


def _check_not_emitted(what: str) -> AppListsState:
    if (state := _get_state()).emitted:
        raise EsphomeError(
            f"{what} after the lists were emitted; do it from to_code, not a FINAL job"
        )
    return state


def add_to_list(upper: str, var: MockObj) -> int:
    """Add ``var`` to the ``upper`` list and return its index there."""
    state = _check_not_emitted(f"{var} was added to the {upper} list")
    if not is_static_pointer(var):
        require_static_address(
            var,
            f"to be added to the {upper} list; entities cannot be added at run time",
        )
    items = state.lists.setdefault(upper, [])
    items.append(var)
    return len(items) - 1


def add_entity(platform: str, var: MockObj) -> None:
    add_to_list(ENTITY_LISTS[platform], var)


def add_entity_info(var: MockObj, info: Expression) -> int:
    """Add the EntityInfo record of ``var`` to ``ENTITY_INFOS`` and return its index."""
    infos = _check_not_emitted(f"The record of {var} was added").infos
    infos.append(info)
    return len(infos) - 1


def _emit_list(upper: str, objs: list[MockObj], count_define: str, reason: str) -> None:
    addresses = []
    for var in objs:
        if (address := static_pointer_address(var)) is None:
            raise no_static_address_error(var)
        addresses.append(RawExpression(address))
    extern_progmem_table(
        f"esphome::app_lists::APP_{upper}_LIST",
        addresses,
        count_define=count_define,
        reason=reason,
    )


# After all jobs, so a LatePvariable defined by a builder that waited below FINAL has its address
@coroutine_with_priority(AFTER_ALL_JOBS)
async def _emit_entity_lists() -> None:
    state = _get_state()
    state.emitted = True
    defined = defined_values()
    for platform, upper in ENTITY_LISTS.items():
        objs = state.lists.get(upper, [])
        # Decides USE_* and the list together; a USE_* defined directly counts as enabled
        if (
            not CORE.platform_counts.get(platform)
            and use_define(platform) not in defined
        ):
            continue
        add_define(use_define(platform))
        if platform in ("infrared", "radio_frequency"):
            add_define("USE_IR_RF")
        _emit_list(
            upper,
            objs,
            f"ESPHOME_ENTITY_{platform.upper()}_COUNT",
            "entities cannot be added at run time",
        )
    for upper, direct_define, count_define, reason in _FIXED_LISTS:
        objs = state.lists.get(upper)
        # A USE_* defined directly (test harnesses) still needs the table it references
        if objs is None and direct_define in defined:
            objs = []
        if objs is not None:
            _emit_list(upper, objs, count_define, reason)
    if state.infos:
        extern_progmem_table(
            "esphome::ENTITY_INFOS",
            state.infos,
            count_define="ESPHOME_ENTITY_INFO_COUNT",
            reason="there is one record per entity",
            std_array=True,
        )


def schedule_emit() -> None:
    CORE.add_job(_emit_entity_lists)
