"""Constant App lists of entities, devices and areas, emitted by codegen."""

from dataclasses import dataclass, field

from esphome.core import CORE, EsphomeError, coroutine_with_priority
from esphome.core.entity_types import DATETIME_SUBTYPES, ENTITY_PLATFORMS
from esphome.cpp_generator import (
    AFTER_ALL_JOBS,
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


@dataclass
class AppListsState:
    # The variables in each list; their addresses are read when the lists are emitted, after any
    # LatePvariable.define()
    lists: dict[str, list[MockObj]] = field(default_factory=dict)
    emitted: bool = False


def _get_state() -> AppListsState:
    if DOMAIN not in CORE.data:
        CORE.data[DOMAIN] = AppListsState()
    return CORE.data[DOMAIN]


def _check_not_emitted(what: str) -> AppListsState:
    if (state := _get_state()).emitted:
        raise EsphomeError(
            f"{what} after the lists were emitted; do it from to_code, not a FINAL job"
        )
    return state


def add_to_list(upper: str, var: MockObj) -> None:
    state = _check_not_emitted(f"{var} was added to the {upper} list")
    if not is_static_pointer(var):
        require_static_address(
            var,
            f"to be added to the {upper} list; entities cannot be added at run time",
        )
    state.lists.setdefault(upper, []).append(var)


def add_entity(platform: str, var: MockObj) -> None:
    add_to_list(ENTITY_LISTS[platform], var)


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
    for upper in ("DEVICE", "AREA"):
        if (objs := state.lists.get(upper)) is not None:
            _emit_list(
                upper,
                objs,
                f"ESPHOME_{upper}_COUNT",
                "devices and areas come from the YAML devices: and areas: lists",
            )


def schedule_emit() -> None:
    CORE.add_job(_emit_entity_lists)
