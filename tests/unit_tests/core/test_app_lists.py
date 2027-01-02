import pytest

from esphome import codegen as cg
from esphome.core import CORE, ID, EsphomeError, app_lists
from esphome.coroutine import FakeAwaitable
from tests.testing_helpers import get_define_value


def _global_lines() -> list[str]:
    return [
        line for line in CORE.cpp_global_section.splitlines() if "_LIST PROGMEM" in line
    ]


def _new_sensor(name: str) -> cg.MockObj:
    return cg.new_Pvariable(
        ID(name, is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )


def test_entities_are_emitted_in_order() -> None:
    CORE.platform_counts["sensor"] = 2
    app_lists.add_entity("sensor", _new_sensor("s_b"))
    app_lists.add_entity("sensor", _new_sensor("s_a"))
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert _global_lines() == [
        (
            "decltype(esphome::app_lists::APP_SENSOR_LIST) esphome::app_lists::APP_SENSOR_LIST PROGMEM = {"
            "reinterpret_cast<Sensor *>(esphome__s_b__pstorage), "
            "reinterpret_cast<Sensor *>(esphome__s_a__pstorage)};"
        )
    ]
    assert get_define_value("ESPHOME_ENTITY_SENSOR_COUNT") == "2"


def test_entity_infos_are_one_table() -> None:
    assert app_lists.add_entity_info(_new_sensor("a"), cg.ArrayInitializer(1)) == 0
    assert app_lists.add_entity_info(_new_sensor("b"), cg.ArrayInitializer(2)) == 1
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert "esphome::ENTITY_INFOS PROGMEM = {{{1}, {2}}};" in CORE.cpp_global_section
    assert get_define_value("ESPHOME_ENTITY_INFO_COUNT") == "2"


def test_alias_resolves_to_its_static_object() -> None:
    target = _new_sensor("real_sensor")
    alias = cg.Pvariable(
        ID("alias_sensor", is_declaration=True, type=cg.esphome_ns.class_("Sensor")),
        target,
    )
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", alias)
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert _global_lines()[-1].endswith(
        "PROGMEM = {reinterpret_cast<Sensor *>(esphome__real_sensor__pstorage)};"
    )


def test_runtime_pointer_is_rejected() -> None:
    runtime = cg.Pvariable(
        ID("runtime_sensor", is_declaration=True, type=cg.esphome_ns.class_("Sensor")),
        cg.RawExpression("make_sensor()"),
    )
    with pytest.raises(
        EsphomeError,
        match=r"cg\.new_Pvariable.*entities cannot be added at run time",
    ):
        app_lists.add_entity("sensor", runtime)


def test_additions_after_emit_are_rejected() -> None:
    app_lists.schedule_emit()
    CORE.flush_tasks()
    with pytest.raises(EsphomeError, match="after the lists were emitted"):
        app_lists.add_entity("sensor", _new_sensor("too_late"))
    with pytest.raises(EsphomeError, match="record of too_late2 was added after"):
        app_lists.add_entity_info(_new_sensor("too_late2"), cg.ArrayInitializer(1))


def test_use_define_adds_the_datetime_prefix() -> None:
    assert app_lists.use_define("sensor") == "USE_SENSOR"
    assert app_lists.use_define("time") == "USE_DATETIME_TIME"
    assert app_lists.use_define("media_source") == "USE_MEDIA_SOURCE"


def test_directly_defined_use_gets_its_list() -> None:
    cg.add_define("USE_INFRARED")
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value("ESPHOME_ENTITY_INFRARED_COUNT") == "0"
    assert get_define_value("USE_IR_RF") is not None
    assert (
        "esphome::app_lists::APP_INFRARED_LIST PROGMEM = {nullptr};"
        in CORE.cpp_global_section
    )


@pytest.mark.parametrize(
    ("platform", "count_define", "list_name", "use_defines"),
    [
        ("sensor", "ESPHOME_ENTITY_SENSOR_COUNT", "APP_SENSOR_LIST", ["USE_SENSOR"]),
        (
            "date",
            "ESPHOME_ENTITY_DATE_COUNT",
            "APP_DATETIME_DATE_LIST",
            ["USE_DATETIME_DATE"],
        ),
        (
            "infrared",
            "ESPHOME_ENTITY_INFRARED_COUNT",
            "APP_INFRARED_LIST",
            ["USE_INFRARED", "USE_IR_RF"],
        ),
        (
            "radio_frequency",
            "ESPHOME_ENTITY_RADIO_FREQUENCY_COUNT",
            "APP_RADIO_FREQUENCY_LIST",
            ["USE_RADIO_FREQUENCY", "USE_IR_RF"],
        ),
    ],
)
def test_platform_list_emission(
    platform: str, count_define: str, list_name: str, use_defines: list[str]
) -> None:
    CORE.platform_counts[platform] = 1
    app_lists.add_entity(platform, _new_sensor("one"))
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value(count_define) == "1"
    for define in use_defines:
        assert get_define_value(define) is not None
    assert any(
        f"app_lists::{list_name} PROGMEM = {{" in line for line in _global_lines()
    )


@pytest.mark.parametrize(
    "override",
    [
        "add_define",
        "-DESPHOME_ENTITY_SENSOR_COUNT=32",
        "-D ESPHOME_ENTITY_SENSOR_COUNT=32",
    ],
)
def test_count_override_is_rejected(override: str) -> None:
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", _new_sensor("only_one"))
    if override == "add_define":
        cg.add_define("ESPHOME_ENTITY_SENSOR_COUNT", 32)
    else:
        CORE.build_flags.add(override)
    app_lists.schedule_emit()
    with pytest.raises(
        EsphomeError, match="ESPHOME_ENTITY_SENSOR_COUNT is defined as 32"
    ):
        CORE.flush_tasks()


_FIXED_LISTS = pytest.mark.parametrize(
    ("upper", "count_define"),
    [
        ("DEVICE", "ESPHOME_DEVICE_COUNT"),
        ("AREA", "ESPHOME_AREA_COUNT"),
        ("SERIAL_PROXY", "SERIAL_PROXY_COUNT"),
    ],
)


@_FIXED_LISTS
def test_fixed_lists_keep_their_order(upper: str, count_define: str) -> None:
    assert app_lists.add_to_list(upper, _new_sensor("first")) == 0
    assert app_lists.add_to_list(upper, _new_sensor("second")) == 1
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value(count_define) == "2"
    line = next(line for line in _global_lines() if f"APP_{upper}_LIST PROGMEM" in line)
    assert line.index("__first__") < line.index("__second__")


@_FIXED_LISTS
def test_fixed_lists_are_absent_when_unused(upper: str, count_define: str) -> None:
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value(count_define) is None
    assert f"APP_{upper}_LIST" not in CORE.cpp_global_section


@_FIXED_LISTS
def test_fixed_list_count_override_is_rejected(upper: str, count_define: str) -> None:
    app_lists.add_to_list(upper, _new_sensor("only_one"))
    cg.add_define(count_define, 4)
    app_lists.schedule_emit()
    with pytest.raises(
        EsphomeError,
        match=f"{count_define} is defined as 4 elsewhere.*come from the YAML",
    ):
        CORE.flush_tasks()


def test_late_variable_listed_before_define_gets_its_final_address() -> None:
    """The list keeps the variable and reads its address at emit time, after define()."""
    late = cg.LatePvariable(
        ID("late_sensor", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", late.var)
    late.define(cg.esphome_ns.class_("FinalSensor"))
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert _global_lines()[-1].endswith(
        "PROGMEM = {reinterpret_cast<FinalSensor *>(esphome__late_sensor__pstorage)};"
    )


def test_late_variable_never_defined_is_rejected() -> None:
    cg.LatePvariable(
        ID("late_never", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    with pytest.raises(EsphomeError, match="late_never has no static address"):
        CORE.flush_tasks()


def test_late_variable_defined_by_a_builder_that_waited_below_final() -> None:
    """The list and the never-defined check run after all jobs, so a slow builder still counts."""
    late = cg.LatePvariable(
        ID("late_slow", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", late.var)

    async def slow_builder() -> None:
        # Each yield lowers the task's priority by one; 1500 puts it below FINAL
        for _ in range(1500):
            await FakeAwaitable(iter([None]))
        late.define(cg.esphome_ns.class_("SlowSensor"))

    app_lists.schedule_emit()
    CORE.add_job(slow_builder)
    CORE.flush_tasks()
    assert _global_lines()[-1].endswith(
        "PROGMEM = {reinterpret_cast<SlowSensor *>(esphome__late_slow__pstorage)};"
    )


def test_late_variable_defined_twice_is_rejected() -> None:
    late = cg.LatePvariable(
        ID("late_twice", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    late.define(cg.esphome_ns.class_("First"))
    with pytest.raises(EsphomeError, match="late_twice was already defined"):
        late.define(cg.esphome_ns.class_("Second"))


def test_listed_late_variable_never_defined_is_rejected() -> None:
    late = cg.LatePvariable(
        ID("late_listed", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", late.var)
    app_lists.schedule_emit()
    with pytest.raises(EsphomeError, match="late_listed has no static address"):
        CORE.flush_tasks()


def test_late_variable_listed_after_emit_was_scheduled_is_rejected() -> None:
    """With the lists queued first, they are the first to find the missing address."""
    app_lists.schedule_emit()
    late = cg.LatePvariable(
        ID("late_after", is_declaration=True, type=cg.esphome_ns.class_("Sensor"))
    )
    CORE.platform_counts["sensor"] = 1
    app_lists.add_entity("sensor", late.var)
    with pytest.raises(EsphomeError, match="late_after has no static address"):
        CORE.flush_tasks()


def test_directly_defined_serial_proxy_gets_an_empty_list() -> None:
    # Test harnesses define USE_SERIAL_PROXY without adding a proxy; the getter still needs the table
    cg.add_define("USE_SERIAL_PROXY")
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value("SERIAL_PROXY_COUNT") == "0"
    assert (
        "esphome::app_lists::APP_SERIAL_PROXY_LIST PROGMEM = {nullptr};"
        in CORE.cpp_global_section
    )


@pytest.mark.parametrize(
    ("define", "upper", "count_define"),
    [
        ("USE_DEVICES", "DEVICE", "ESPHOME_DEVICE_COUNT"),
        ("USE_AREAS", "AREA", "ESPHOME_AREA_COUNT"),
    ],
)
def test_directly_defined_device_or_area_gets_no_empty_list(
    define: str, upper: str, count_define: str
) -> None:
    # USE_AREAS promises at least one area, so a direct define must not get an empty table
    cg.add_define(define)
    app_lists.schedule_emit()
    CORE.flush_tasks()
    assert get_define_value(count_define) is None
    assert f"APP_{upper}_LIST" not in CORE.cpp_global_section
