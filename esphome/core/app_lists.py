"""Constant App lists of entities, devices and areas, emitted by codegen."""

from dataclasses import dataclass, field

from esphome.core import CORE, CoroPriority, EsphomeError, coroutine_with_priority
from esphome.core.entity_types import DATETIME_SUBTYPES, ENTITY_PLATFORMS
from esphome.cpp_generator import (
    MockObj,
    RawExpression,
    add_define,
    defined_values,
    extern_progmem_table,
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
    lists: dict[str, list[str]] = field(default_factory=dict)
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
    if (address := static_pointer_address(var)) is None:
        raise EsphomeError(
            f"{var} must be created with cg.new_Pvariable to be added to the {upper} list; "
            "entities cannot be added at run time"
        )
    state.lists.setdefault(upper, []).append(address)


def add_entity(platform: str, var: MockObj) -> None:
    add_to_list(ENTITY_LISTS[platform], var)


def _emit_list(upper: str, objs: list[str], count_define: str, reason: str) -> None:
    extern_progmem_table(
        f"esphome::app_lists::APP_{upper}_LIST",
        [RawExpression(obj) for obj in objs],
        count_define=count_define,
        reason=reason,
        message=f"{count_define} must match the {upper} list",
    )


@coroutine_with_priority(CoroPriority.FINAL)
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
