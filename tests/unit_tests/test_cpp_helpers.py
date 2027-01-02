from collections.abc import Awaitable, Callable
import importlib.util
import inspect
import logging
from pathlib import Path
import sys
from types import ModuleType
from typing import Any
from unittest.mock import AsyncMock, Mock

import pytest

from esphome import codegen as cg, const, cpp_helpers as ch, cpp_types as ct
from esphome.core import ID, CoroPriority, EsphomeError, coroutine_with_priority
from esphome.coroutine import FakeAwaitable
from esphome.cpp_generator import MockObj
from esphome.cpp_helpers import ComponentSourcePool, register_component_source
from esphome.types import ConfigType
from tests.component_tests.helpers import KEY_ENTITY, key_listeners, static_key
from tests.testing_helpers import get_define_value


@pytest.mark.asyncio
async def test_gpio_pin_expression__conf_is_none(monkeypatch):
    actual = await ch.gpio_pin_expression(None)

    assert actual is None


@pytest.mark.asyncio
async def test_register_component(monkeypatch):
    base_mock = Mock()
    base_mock.__str__ = lambda self: "foo.bar"
    base_mock.type = Mock()
    base_mock.type.__str__ = lambda self: "foo::Bar"
    var = Mock(base=base_mock)

    app_mock = Mock(register_component_=Mock(return_value=var))
    monkeypatch.setattr(ch, "App", app_mock)

    core_mock = Mock(component_ids=["foo.bar"])
    monkeypatch.setattr(ch, "CORE", core_mock)

    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)

    actual = await ch.register_component(var, {})

    assert actual is var
    assert add_mock.call_count == 1
    app_mock.register_component_.assert_called_once()
    assert app_mock.register_component_.call_args.args[0] is var
    assert core_mock.component_ids == []


@pytest.mark.asyncio
async def test_register_component__no_component_id(monkeypatch):
    var = Mock(base="foo.eek")

    core_mock = Mock(component_ids=["foo.bar"])
    monkeypatch.setattr(ch, "CORE", core_mock)

    with pytest.raises(ValueError, match="Component ID foo.eek was not declared to"):
        await ch.register_component(var, {})


@pytest.mark.asyncio
async def test_register_component__with_setup_priority(monkeypatch):
    base_mock = Mock()
    base_mock.__str__ = lambda self: "foo.bar"
    base_mock.type = Mock()
    base_mock.type.__str__ = lambda self: "foo::Bar"
    var = Mock(base=base_mock)

    app_mock = Mock(register_component_=Mock(return_value=var))
    monkeypatch.setattr(ch, "App", app_mock)

    core_mock = Mock(component_ids=["foo.bar"])
    monkeypatch.setattr(ch, "CORE", core_mock)

    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)

    actual = await ch.register_component(
        var,
        {
            const.CONF_SETUP_PRIORITY: "123",
            const.CONF_UPDATE_INTERVAL: "456",
        },
    )

    assert actual is var
    add_mock.assert_called()
    assert add_mock.call_count == 3
    app_mock.register_component_.assert_called_once()
    assert app_mock.register_component_.call_args.args[0] is var
    assert core_mock.component_ids == []


def test_register_component_source_empty_name() -> None:
    assert register_component_source("") == 0


def test_register_component_source_deduplicates(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(ch, "CORE", Mock())  # swallows the table job
    idx1 = register_component_source("wifi")
    idx2 = register_component_source("api")
    idx3 = register_component_source("wifi")
    assert idx1 == 1
    assert idx2 == 2
    assert idx3 == 1  # deduplicated


def test_generate_source_table_code_empty() -> None:
    from esphome.cpp_helpers import _generate_source_table_code

    assert _generate_source_table_code("TBL", "lookup", {}) == ""


def test_generate_source_table_code_non_empty() -> None:
    from esphome.cpp_helpers import _generate_source_table_code

    code = _generate_source_table_code("TBL", "lookup", {"wifi": 1, "api": 2})
    assert "PROGMEM" in code
    assert "wifi" in code
    assert "api" in code
    assert "lookup" in code
    assert "index == 0" in code
    assert "progmem_read_ptr" in code
    assert "index > 2" in code


@pytest.mark.asyncio
async def test_generate_component_source_table_empty_pool(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test that _generate_component_source_table does nothing with an empty pool."""
    from esphome.cpp_helpers import _generate_component_source_table

    add_global_mock = Mock()
    monkeypatch.setattr(ch, "add_global", add_global_mock)
    await _generate_component_source_table()
    add_global_mock.assert_not_called()


def test_register_component_source_overflow_warns(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    # Pre-fill pool to max
    pool = ComponentSourcePool(
        sources={f"comp_{i}": i + 1 for i in range(0xFF)},
        table_registered=True,
    )
    ch.CORE.data[ch._COMPONENT_SOURCE_DOMAIN] = pool
    monkeypatch.setattr(ch.CORE, "testing_mode", False)
    with caplog.at_level(logging.WARNING):
        idx = register_component_source("overflow_component")
    assert idx == 0
    assert "Too many unique component source names" in caplog.text
    assert "overflow_component" in caplog.text


def test_register_component_source_overflow_suppressed_in_testing_mode(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    # Pre-fill pool to max
    pool = ComponentSourcePool(
        sources={f"comp_{i}": i + 1 for i in range(0xFF)},
        table_registered=True,
    )
    ch.CORE.data[ch._COMPONENT_SOURCE_DOMAIN] = pool
    monkeypatch.setattr(ch.CORE, "testing_mode", True)
    with caplog.at_level(logging.WARNING):
        idx = register_component_source("overflow_component")
    assert idx == 0
    assert "Too many unique component source names" not in caplog.text


def test_slot_counter_emits_requested_count() -> None:
    """Each request bumps the count; the self-scheduled FINAL job emits it."""
    request = ch.slot_counter("TEST_SLOT_COUNT")
    request()
    request()
    ch.CORE.flush_tasks()
    assert get_define_value("TEST_SLOT_COUNT") == "2"


def test_slot_counter_keyed_emits_largest_count() -> None:
    """Keyed requests size storage every key declares at the same capacity:
    the define is the busiest key's count, not the total over all keys."""
    request = ch.slot_counter("TEST_SLOT_COUNT_KEYED")
    request("rx_a")
    request("rx_a")
    request("rx_a")
    request("rx_b")
    assert ch.get_slot_count("TEST_SLOT_COUNT_KEYED") == 3
    ch.CORE.flush_tasks()
    assert get_define_value("TEST_SLOT_COUNT_KEYED") == "3"


def test_slot_counter_rejects_mixed_keyed_and_unkeyed_requests() -> None:
    """A keyed and an unkeyed request for one define cannot be sized together."""
    request = ch.slot_counter("TEST_SLOT_COUNT_MIXED")
    request("rx_a")
    with pytest.raises(ValueError, match="TEST_SLOT_COUNT_MIXED"):
        request()
    unkeyed = ch.slot_counter("TEST_SLOT_COUNT_MIXED_2")
    unkeyed()
    with pytest.raises(ValueError, match="TEST_SLOT_COUNT_MIXED_2"):
        unkeyed("rx_a")


def test_slot_counter_without_requests_emits_nothing() -> None:
    """No requests, no job, no define — the guarded storage compiles out."""
    ch.slot_counter("TEST_SLOT_COUNT_UNUSED")
    ch.CORE.flush_tasks()
    assert get_define_value("TEST_SLOT_COUNT_UNUSED") is None


def test_slot_counter_request_from_final_job_still_emits() -> None:
    """The FIRST request for a define may come from a FINAL job: its emit job
    is scheduled mid-drain and flush_tasks() loops until the heap is empty.
    Later requests do not get this guarantee — see the companion test."""
    request = ch.slot_counter("TEST_SLOT_COUNT_LATE")

    @coroutine_with_priority(CoroPriority.FINAL)
    async def late_requester() -> None:
        request()

    ch.CORE.add_job(late_requester)
    ch.CORE.flush_tasks()
    assert get_define_value("TEST_SLOT_COUNT_LATE") == "1"


def test_slot_counter_request_after_emit_raises() -> None:
    """The boundary of FINAL-time requests: once the define was emitted, a
    further request would silently undersize the storage, so it fails loudly."""
    request = ch.slot_counter("TEST_SLOT_COUNT_TOO_LATE")
    request()
    ch.CORE.flush_tasks()
    assert get_define_value("TEST_SLOT_COUNT_TOO_LATE") == "1"
    with pytest.raises(ValueError, match="TEST_SLOT_COUNT_TOO_LATE"):
        request()


def _component_var(id_: str, cpp_type: str = "foo::Bar") -> Mock:
    base = Mock()
    base.__str__ = lambda self: id_
    base.type = Mock()
    base.type.__str__ = lambda self: cpp_type
    return Mock(base=base)


def _looping_count_statement() -> str:
    lines = [
        str(s)
        for s in ch.CORE.global_statements
        if "constexpr size_t ESPHOME_LOOPING_COMPONENT_COUNT" in str(s)
    ]
    assert len(lines) == 1
    return lines[0]


@pytest.fixture
def stub_component_codegen(monkeypatch: pytest.MonkeyPatch) -> None:
    """Keep the real CORE (jobs, defines) but skip emitting C++ statements."""
    monkeypatch.setattr(ch, "add", Mock())
    monkeypatch.setattr(ch, "App", Mock())


@pytest.mark.usefixtures("stub_component_codegen")
@pytest.mark.parametrize(
    ("declared", "registered", "expected"),
    [
        ({"comp_a", "comp_b", "declared_only"}, ["comp_a", "comp_b"], "2"),
        ({"declared_only"}, [], "0"),
    ],
)
def test_component_count_skips_unregistered_ids(
    declared: set[str], registered: list[str], expected: str
) -> None:
    """An id declared with a Component type but never registered takes no slot."""
    ch.CORE.component_ids.update(declared)

    async def registrar() -> None:
        for id_ in registered:
            await ch.register_component(_component_var(id_), {})

    ch.CORE.add_job(ch.add_component_counts)
    ch.CORE.add_job(registrar)
    ch.CORE.flush_tasks()
    assert get_define_value("ESPHOME_COMPONENT_COUNT") == expected


@pytest.mark.usefixtures("stub_component_codegen")
def test_looping_component_count_without_components_is_zero() -> None:
    """With no components the constexpr is still valid C++ (`= 0;`, not `= ;`)."""
    ch.CORE.add_job(ch.add_component_counts)
    ch.CORE.flush_tasks()
    rhs = _looping_count_statement().split("=", 1)[1]
    assert rhs.replace("\\\n", "").strip() == "0;"
    # The storage is sized at least 1 so a zero count is not a zero-length array
    assert any(
        "static Component *looping_components_storage[std::max<size_t>(ESPHOME_LOOPING_COMPONENT_COUNT, 1)];"
        in str(s)
        for s in ch.CORE.global_statements
    )


@pytest.mark.usefixtures("stub_component_codegen")
def test_component_counts_include_final_and_waiting_registrations() -> None:
    """Registrations from FINAL jobs, and from tasks that waited long enough
    to sink below FINAL, land in both counts before they are emitted."""
    ch.CORE.component_ids.update({"final_comp", "slow_comp", "slow_comp_2"})

    @coroutine_with_priority(CoroPriority.FINAL)
    async def final_registrar() -> None:
        await ch.register_component(_component_var("final_comp", "foo::Final"), {})

    async def slow_registrar() -> None:
        # Each yield lowers the task's priority by one, 1500 puts it below FINAL.
        for _ in range(1500):
            await FakeAwaitable(iter([None]))
        await ch.register_component(_component_var("slow_comp", "foo::Slow"), {})
        await ch.register_component(_component_var("slow_comp_2", "foo::Slow"), {})

    ch.CORE.add_job(ch.add_component_counts)
    ch.CORE.add_job(final_registrar)
    ch.CORE.add_job(slow_registrar)
    ch.CORE.flush_tasks()
    assert get_define_value("ESPHOME_COMPONENT_COUNT") == "3"
    # Summed per type, so each type is checked once at compile time.
    looping = _looping_count_statement()
    assert "(1 * HasLoopOverride<foo::Final>::value)" in looping
    assert "(2 * HasLoopOverride<foo::Slow>::value)" in looping


@pytest.mark.usefixtures("stub_component_codegen")
def test_component_count_reads_the_type_after_define() -> None:
    """A LatePvariable registered before define() is counted with its final class."""
    ch.CORE.component_ids.add("late_comp")
    late = cg.LatePvariable(
        ID("late_comp", is_declaration=True, type=cg.esphome_ns.class_("Provisional"))
    )

    async def registrar() -> None:
        await ch.register_component(late.var, {})
        late.define(cg.esphome_ns.class_("FinalComp"))

    ch.CORE.add_job(ch.add_component_counts)
    ch.CORE.add_job(registrar)
    ch.CORE.flush_tasks()
    looping = _looping_count_statement()
    assert "HasLoopOverride<FinalComp>" in looping
    assert "Provisional" not in looping


@pytest.mark.asyncio
@pytest.mark.usefixtures("stub_component_codegen")
async def test_component_count_register_after_emit_raises() -> None:
    """A registration after the counts were emitted would be dropped from
    App.components_ at run time, so it fails loudly and leaves the id alone."""
    ch.CORE.component_ids.add("too_late")
    ch.CORE.add_job(ch.add_component_counts)
    ch.CORE.flush_tasks()
    with pytest.raises(ValueError, match="after ESPHOME_COMPONENT_COUNT"):
        await ch.register_component(_component_var("too_late"), {})
    assert "too_late" in ch.CORE.component_ids


def _load_module(
    monkeypatch: pytest.MonkeyPatch, name: str, path: Path, source: str
) -> ModuleType:
    path.write_text(source, encoding="utf-8")
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    monkeypatch.setitem(sys.modules, name, module)
    spec.loader.exec_module(module)
    return module


@pytest.mark.parametrize(
    ("wrapper", "expected"),
    [
        # A plain wrapper returns the coroutine, so its frame is gone when
        # register_component looks for the source; an async one is still on the stack.
        ("def new_component(config):\n    return ", "fake_dev"),
        ("async def new_component(config):\n    return await ", "fake_bus"),
        # No bus: the device calls cg.new_component itself.
        (None, "fake_dev"),
    ],
)
@pytest.mark.asyncio
async def test_new_component_source_is_the_caller(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, wrapper: str | None, expected: str
) -> None:
    if wrapper is None:
        new_component = cg.new_component
    else:
        new_component = _load_module(
            monkeypatch,
            "esphome.components.fake_bus",
            tmp_path / "fake_bus.py",
            "from esphome import cpp_helpers as ch\n"
            "async def register_device(var, config):\n"
            "    pass\n"
            f"{wrapper}ch.new_bus_component(register_device, config)\n",
        ).new_component
    dev = _load_module(
        monkeypatch,
        "esphome.components.fake_dev",
        tmp_path / "fake_dev.py",
        "async def to_code(new_component, config):\n"
        "    return await new_component(config)\n",
    )
    var = _component_var("foo.bar")
    monkeypatch.setattr(ch, "new_Pvariable", Mock(return_value=var))
    monkeypatch.setattr(ch, "CORE", Mock(component_ids=["foo.bar"]))
    monkeypatch.setattr(ch, "add", Mock())
    monkeypatch.setattr(ch, "App", Mock())
    source = Mock(return_value=1)
    monkeypatch.setattr(ch, "register_component_source", source)
    result = await dev.to_code(new_component, {const.CONF_ID: "foo.bar"})
    assert result is var
    source.assert_called_once_with(expected)


@pytest.mark.parametrize(
    ("kwargs", "used_key"),
    [({}, const.CONF_ID), ({"id_key": const.CONF_OUTPUT_ID}, const.CONF_OUTPUT_ID)],
)
@pytest.mark.asyncio
async def test_new_component_id_key(
    monkeypatch: pytest.MonkeyPatch, kwargs: dict[str, str], used_key: str
) -> None:
    config = {const.CONF_ID: "light.state", const.CONF_OUTPUT_ID: "light.output"}
    var = _component_var(config[used_key])
    new_pvariable = Mock(return_value=var)
    monkeypatch.setattr(ch, "new_Pvariable", new_pvariable)
    register = AsyncMock(return_value=var)
    monkeypatch.setattr(ch, "register_component", register)
    result = await ch.new_component(config, 1, 2, **kwargs)
    assert result is var
    new_pvariable.assert_called_once_with(config[used_key], 1, 2)
    register.assert_awaited_once_with(var, config)


@pytest.mark.asyncio
@pytest.mark.parametrize("helper", [ch.add_pin, ch.add_variable])
async def test_add_helpers_skip_none(
    monkeypatch: pytest.MonkeyPatch, helper: Callable[..., Awaitable[Any]]
) -> None:
    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)
    setter = Mock()

    assert await helper(setter, None) is None
    setter.assert_not_called()
    add_mock.assert_not_called()


@pytest.mark.asyncio
@pytest.mark.parametrize(
    ("helper", "lookup"),
    [("add_pin", "gpio_pin_expression"), ("add_variable", "get_variable")],
)
async def test_add_helpers_pass_value_to_setter(
    monkeypatch: pytest.MonkeyPatch, helper: str, lookup: str
) -> None:
    value = Mock()
    lookup_mock = AsyncMock(return_value=value)
    monkeypatch.setattr(ch, lookup, lookup_mock)
    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)
    setter = Mock()
    arg = Mock()

    assert await getattr(ch, helper)(setter, arg) is value
    lookup_mock.assert_awaited_once_with(arg)
    setter.assert_called_once_with(value)
    add_mock.assert_called_once_with(setter.return_value)


@pytest.mark.parametrize("value", [0, False, "", 5])
def test_add_optional_passes_value_to_setter(
    monkeypatch: pytest.MonkeyPatch, value: Any
) -> None:
    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)
    setter = Mock()

    assert ch.add_optional(setter, value) is value
    setter.assert_called_once_with(value)
    add_mock.assert_called_once_with(setter.return_value)


def test_add_optional_skips_none(monkeypatch: pytest.MonkeyPatch) -> None:
    add_mock = Mock()
    monkeypatch.setattr(ch, "add", add_mock)
    setter = Mock()

    assert ch.add_optional(setter, None) is None
    setter.assert_not_called()
    add_mock.assert_not_called()


def _register_component_mocks(monkeypatch: pytest.MonkeyPatch) -> tuple[Mock, Mock]:
    base = Mock()
    base.__str__ = lambda self: "foo.bar"
    base.type = Mock()
    base.type.__str__ = lambda self: "foo::Bar"
    var = Mock(base=base)
    app_mock = Mock(register_component_=Mock(return_value=var))
    monkeypatch.setattr(ch, "App", app_mock)
    monkeypatch.setattr(ch, "CORE", Mock(component_ids=["foo.bar"]))
    monkeypatch.setattr(ch, "add", Mock())
    return var, app_mock


@pytest.mark.asyncio
async def test_register_component_stack_error_warns_and_skips_source(
    monkeypatch: pytest.MonkeyPatch, caplog: pytest.LogCaptureFixture
) -> None:
    var, app_mock = _register_component_mocks(monkeypatch)
    monkeypatch.setattr(inspect, "stack", Mock(side_effect=IndexError("no stack")))

    with caplog.at_level(logging.WARNING):
        assert await ch.register_component(var, {}) is var

    assert "Error while finding name of component" in caplog.text
    app_mock.register_component_.assert_called_once_with(var)


@pytest.mark.asyncio
async def test_register_component_without_module_has_no_source(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    var, app_mock = _register_component_mocks(monkeypatch)
    monkeypatch.setattr(inspect, "stack", Mock(return_value=[(None,), (None,)]))
    monkeypatch.setattr(inspect, "getmodule", lambda _: None)

    assert await ch.register_component(var, {}) is var

    app_mock.register_component_.assert_called_once_with(var)


@pytest.fixture(autouse=True)
def _isolated_slot_list_domains(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(ch, "_SLOT_LIST_DOMAINS", {})


def _emit_slot_lists(config: dict[str, Any]) -> None:
    ch.CORE.config = config
    ch.CORE.add_job(ch.emit_empty_slot_lists)
    ch.CORE.flush_tasks()


def test_slot_list_sizes_for_the_busiest_hub() -> None:
    """Hubs with 3, 1 and 0 children: the define is 3 (the max, not the sum or the
    first hub's count) and each call targets only its own hub."""
    register_item = ch.slot_list("TEST_SLOT_LIST_COUNT", "register_listener", "wiegand")
    hub_a = MockObj("hub_a", "->")
    hub_b = MockObj("hub_b", "->")
    calls = [
        register_item(hub_b, MockObj("listener_b1"), 7),
        register_item(hub_a, MockObj("listener_a1")),
        register_item(hub_a, MockObj("listener_a2")),
        register_item(hub_a, MockObj("listener_a3")),
    ]
    assert [str(c) for c in calls] == [
        "hub_b->register_listener(listener_b1, 7)",
        "hub_a->register_listener(listener_a1)",
        "hub_a->register_listener(listener_a2)",
        "hub_a->register_listener(listener_a3)",
    ]
    assert ch.get_slot_count("TEST_SLOT_LIST_COUNT") == 3
    _emit_slot_lists({"wiegand": []})
    assert get_define_value("TEST_SLOT_LIST_COUNT") == "3"


def test_slot_list_without_registrations_emits_zero() -> None:
    """A hub in the build that nothing registered into still gets its define, as 0."""
    ch.slot_list("TEST_SLOT_LIST_EMPTY", "register_listener", "wiegand")
    _emit_slot_lists({"wiegand": []})
    assert get_define_value("TEST_SLOT_LIST_EMPTY") == "0"


def test_slot_list_of_a_domain_not_in_the_build_emits_nothing() -> None:
    ch.slot_list("TEST_SLOT_LIST_UNUSED", "register_listener", "rc522")
    _emit_slot_lists({"wiegand": []})
    assert get_define_value("TEST_SLOT_LIST_UNUSED") is None


def test_slot_list_of_a_platform_domain_follows_the_platform() -> None:
    """A hub that is a platform (display: - platform: nextion) is built with it."""
    ch.slot_list("TEST_SLOT_LIST_PLATFORM", "register_listener", "uart")
    _emit_slot_lists({"binary_sensor": [{"platform": "uart"}]})
    assert get_define_value("TEST_SLOT_LIST_PLATFORM") == "0"


def test_slot_list_keeps_a_define_set_by_hand() -> None:
    ch.slot_list("TEST_SLOT_LIST_MANUAL", "register_listener", "wiegand")
    ch.add_define("TEST_SLOT_LIST_MANUAL", 3)
    _emit_slot_lists({"wiegand": []})
    values = [
        str(d.value) for d in ch.CORE.defines if d.name == "TEST_SLOT_LIST_MANUAL"
    ]
    assert values == ["3"]


def test_slot_list_declared_for_two_domains_raises() -> None:
    """Two components claiming one define would emit it for the wrong one."""
    ch.slot_list("TEST_SLOT_LIST_TWICE", "register_listener", "wiegand")
    with pytest.raises(ValueError, match="already belongs to wiegand"):
        ch.slot_list("TEST_SLOT_LIST_TWICE", "register_listener", "rc522")


_HUB_NS = cg.esphome_ns.namespace("hub")
_REGS = _HUB_NS.class_("Regs")


def _status_function(
    define: str | None = "USE_HUB_STATUS", direct: MockObj | None = None
) -> ch.HubFunction:
    return ch.HubFunction(
        "status",
        ct.void,
        [(_REGS.const_ref(), "status")],
        define=define,
        direct=direct,
    )


def _after_includes() -> list[str]:
    return [str(st) for st in ch.CORE.global_statements_after_includes]


def _main() -> list[str]:
    return [str(st) for st in ch.CORE.main_statements]


def test_hub_function_one_function_per_hub_in_add_order() -> None:
    """Each hub that got items gets its own function, items in the order added."""
    fn = _status_function()
    status = fn.param("status")
    hub_a, hub_b = cg.MockObj("hub_a", "->"), cg.MockObj("hub_b", "->")
    fn.add(hub_a, cg.MockObj("x", "->").publish_state(status[0]))
    fn.add(hub_b, cg.MockObj("y", "->").publish_state(status[1]))
    fn.add(hub_a, cg.statement(cg.MockObj("z", "->").publish_state(status[2])))
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "static void esphome__hub_a__status_fn(const hub::Regs & esphome__arg_status) {\n"
            "  x->publish_state(esphome__arg_status[0]);\n"
            "  z->publish_state(esphome__arg_status[2]);\n}"
        ),
        (
            "static void esphome__hub_b__status_fn(const hub::Regs & esphome__arg_status) {\n"
            "  y->publish_state(esphome__arg_status[1]);\n}"
        ),
    ]
    assert _main() == [
        "hub_a->set_status_publisher(esphome__hub_a__status_fn);",
        "hub_b->set_status_publisher(esphome__hub_b__status_fn);",
    ]
    assert [d.name for d in ch.CORE.defines].count("USE_HUB_STATUS") == 1


@pytest.mark.parametrize("direct", [None, _HUB_NS.publish_status])
def test_hub_function_without_items_emits_nothing(direct: MockObj | None) -> None:
    _status_function(direct=direct)
    ch.CORE.flush_tasks()
    assert _after_includes() == []
    assert _main() == []
    assert get_define_value("USE_HUB_STATUS") is None


def test_hub_functions_on_one_hub_stay_apart() -> None:
    """Two functions on one hub, such as press and release, keep their own items."""
    press = ch.HubFunction("press", ct.void, [(ct.uint8, "key")])
    release = ch.HubFunction("release", ct.void, [(ct.uint8, "key")])
    hub = cg.MockObj("keys", "->")
    press.add(hub, cg.MockObj("on")(press.param("key")))
    release.add(hub, cg.MockObj("off")(release.param("key")))
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        "static void esphome__keys__press_fn(uint8_t esphome__arg_key) {\n  on(esphome__arg_key);\n}",
        "static void esphome__keys__release_fn(uint8_t esphome__arg_key) {\n  off(esphome__arg_key);\n}",
    ]
    assert _main() == [
        "keys->set_press_publisher(esphome__keys__press_fn);",
        "keys->set_release_publisher(esphome__keys__release_fn);",
    ]


def test_hub_function_bool_returns_whether_any_item_was_true() -> None:
    fn = ch.HubFunction("claim", ct.bool_, [(ct.uint32, "id")])
    hub = cg.MockObj("reader", "->")
    fn.add(hub, cg.MockObj("card_a", "->").process(fn.param("id")))
    fn.add(hub, cg.MockObj("card_b", "->").process(fn.param("id")))
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "static bool esphome__reader__claim_fn(uint32_t esphome__arg_id) {\n"
            "  bool esphome__found = false;\n"
            "  (esphome__found |= card_a->process(esphome__arg_id));\n"
            "  (esphome__found |= card_b->process(esphome__arg_id));\n"
            "  return esphome__found;\n}"
        )
    ]


def test_hub_function_rejects_other_return_types() -> None:
    with pytest.raises(ValueError, match="void or bool"):
        ch.HubFunction("value", ct.int32, [])


def test_hub_function_items_cannot_be_hidden_by_their_names() -> None:
    """Parameters and the bool result are prefixed, so entity ids like status or any stay visible."""
    fn = ch.HubFunction("claim", ct.bool_, [(ct.bool_, "any")])
    fn.add(cg.MockObj("reader", "->"), cg.MockObj("any", "->").process(fn.param("any")))
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "static bool esphome__reader__claim_fn(bool esphome__arg_any) {\n"
            "  bool esphome__found = false;\n"
            "  (esphome__found |= any->process(esphome__arg_any));\n"
            "  return esphome__found;\n}"
        )
    ]


def test_hub_function_param_must_exist() -> None:
    with pytest.raises(ValueError, match="no parameter 'regs'"):
        _status_function().param("regs")


def test_hub_function_add_after_emit_raises() -> None:
    fn = _status_function()
    hub = cg.MockObj("hub_a", "->")
    fn.add(hub, cg.MockObj("x", "->").publish_state(1))
    ch.CORE.flush_tasks()
    with pytest.raises(ValueError, match="after the functions were emitted"):
        fn.add(hub, cg.MockObj("x", "->").publish_state(2))


def test_hub_function_without_define() -> None:
    fn = _status_function(define=None)
    fn.add(cg.MockObj("hub_a", "->"), cg.MockObj("x", "->").publish_state(1))
    ch.CORE.flush_tasks()
    assert not ch.CORE.defines
    assert _main() == ["hub_a->set_status_publisher(esphome__hub_a__status_fn);"]


def test_hub_function_emits_again_in_the_next_run() -> None:
    """A module-level instance starts empty in every run."""
    fn = _status_function()
    fn.add(cg.MockObj("hub_a", "->"), cg.MockObj("x", "->").publish_state(1))
    ch.CORE.flush_tasks()
    ch.CORE.reset()
    fn.add(cg.MockObj("hub_b", "->"), cg.MockObj("y", "->").publish_state(2))
    ch.CORE.flush_tasks()
    assert _main() == ["hub_b->set_status_publisher(esphome__hub_b__status_fn);"]


def test_hub_function_bool_rejects_statements() -> None:
    fn = ch.HubFunction("claim", ct.bool_, [(ct.uint32, "id")])
    with pytest.raises(ValueError, match="takes bool expressions"):
        fn.add(cg.MockObj("reader", "->"), cg.statement(cg.MockObj("f")()))


def test_hub_function_direct_defines_the_declared_function() -> None:
    """The body goes into the component's own function; no setter call and no static function."""
    fn = _status_function(direct=_HUB_NS.publish_status)
    hub = cg.MockObj("hub_a", "->")
    for index, var in enumerate(("x", "y")):
        fn.add(hub, cg.MockObj(var, "->").publish_state(fn.param("status")[index]))
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "void hub::publish_status(const hub::Regs & esphome__arg_status) {\n"
            "  x->publish_state(esphome__arg_status[0]);\n"
            "  y->publish_state(esphome__arg_status[1]);\n}"
        )
    ]
    assert _main() == []
    assert not ch.CORE.global_statements
    assert [d.name for d in ch.CORE.defines] == ["USE_HUB_STATUS"]


@pytest.mark.parametrize(
    ("second_type", "second_has_items", "message"),
    [
        ("Hub", False, "one hub, but the .* has hub_a, hub_b"),
        ("Hub", True, "one hub, but the .* has hub_a, hub_b"),
        ("Hub<2>", False, "one hub, but the .* has hub_a, hub_b"),
        ("OtherHub", True, "two functions named hub::publish_status"),
    ],
)
def test_hub_function_direct_refuses_a_second_hub(
    second_type: str, second_has_items: bool, message: str
) -> None:
    """A second hub would publish to the first one's children, even with none of its own."""
    fn = _status_function(direct=_HUB_NS.publish_status)
    for name, type_, has_items in (
        ("hub_a", "Hub", True),
        ("hub_b", second_type, second_has_items),
    ):
        hub = cg.MockObj(name, "->")
        ch.CORE.register_variable(ID(name, type=_HUB_NS.class_(type_)), hub)
        if has_items:
            fn.add(hub, cg.MockObj("x", "->").publish_state(1))
    with pytest.raises(ValueError, match=message):
        ch.CORE.flush_tasks()


def test_hub_function_direct_needs_a_define() -> None:
    with pytest.raises(ValueError, match="direct needs a define"):
        _status_function(define=None, direct=_HUB_NS.publish_status)


@pytest.mark.parametrize(
    ("direct", "name"),
    [
        (None, "esphome__hub_a__status_fn"),
        (_HUB_NS.publish_status, "hub::publish_status"),
    ],
)
def test_hub_functions_with_one_name_on_one_hub_raise(
    direct: MockObj | None, name: str
) -> None:
    hub = cg.MockObj("hub_a", "->")
    for _ in range(2):
        _status_function(direct=direct).add(hub, cg.MockObj("x", "->").publish_state(1))
    with pytest.raises(ValueError, match=f"two functions named {name}"):
        ch.CORE.flush_tasks()


@pytest.mark.parametrize(
    ("mask", "on"),
    [(0x01, (1,)), (0x01, (0,)), (0x03, (1,)), (0x07, (1, 2, 3, 4, 5, 6))],
)
def test_register_field_is_on_matches_the_on_values(
    mask: int, on: tuple[int, ...]
) -> None:
    """The generated test, also valid Python, is true for exactly the field values in on."""
    field = cg.RegisterField(register=0, shift=2, mask=mask, on=on)
    expr = str(field.is_on(MockObj("status")))
    for value in range(256):
        result = eval(expr, {"__builtins__": {}}, {"status": [value]})  # noqa: S307
        assert (result != 0) == (((value >> 2) & mask) in on), value


def test_register_field_is_on_reads_a_set_bit_directly() -> None:
    """Only a one-bit field that is on at 1 skips the bitmap."""
    status = MockObj("status")
    one_bit = cg.RegisterField(register=1, shift=3)
    assert str(one_bit.is_on(status)) == "((status[1] >> 3) & 0x01)"
    two_bit = cg.RegisterField(register=1, shift=3, mask=0x03)
    assert str(two_bit.is_on(status)) == "((0b0010 >> ((status[1] >> 3) & 0x03)) & 1)"
    assert str(cg.RegisterField(register=2).shifted(status)) == "(status[2] >> 0)"


@pytest.mark.parametrize(("mask", "on"), [(0x01, (2,)), (0x03, (4,))])
def test_register_field_rejects_values_outside_the_field(
    mask: int, on: tuple[int, ...]
) -> None:
    """An on value outside the field would be an undefined C++ shift."""
    with pytest.raises(ValueError, match="a value of the field"):
        cg.RegisterField(register=0, mask=mask, on=on)


def test_register_field_wide_mask_is_text_only() -> None:
    """A text field can be 6 bits wide; only the binary bitmap is limited to 0x1F."""
    field = cg.RegisterField(register=0, mask=0x3F)
    assert str(field.shifted(MockObj("status"))) == "(status[0] >> 0)"
    with pytest.raises(ValueError, match="at most 0x1F"):
        field.is_on(MockObj("status"))


def test_add_table_on_change_declares_last_and_publishes() -> None:
    """Each text sensor gets its own 0xFF-initialised last value and one call; fallback defaults to the last string."""
    from esphome.components import text_sensor

    fn = _status_function()
    status = fn.param("status")
    table = cg.esphome_ns.namespace("hub").namespace("HubStrings")
    hub = cg.MockObj("hub_a", "->")
    text_sensor.add_table_on_change(
        fn,
        hub,
        MockObj("tx_a"),
        status,
        cg.RegisterField(register=0, mask=0x03),
        table=table,
    )
    text_sensor.add_table_on_change(
        fn,
        hub,
        MockObj("tx_b"),
        status,
        cg.RegisterField(register=1, shift=4, mask=0x07),
        table=table,
        first=8,
        fallback=5,
    )
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "static void esphome__hub_a__status_fn(const hub::Regs & esphome__arg_status) {\n"
            "  static uint8_t esphome__tx_a__last = 0xFF;\n"
            "  text_sensor::publish_table_on_change<hub::HubStrings, 0x03, hub::HubStrings::LAST_INDEX>("
            "::tx_a, esphome__tx_a__last, (esphome__arg_status[0] >> 0), 0);\n"
            "  static uint8_t esphome__tx_b__last = 0xFF;\n"
            "  text_sensor::publish_table_on_change<hub::HubStrings, 0x07, 5>("
            "::tx_b, esphome__tx_b__last, (esphome__arg_status[1] >> 4), 8);\n}"
        )
    ]


def test_add_table_on_change_rejects_an_index_past_255() -> None:
    """The C++ index is a uint8_t, so first + mask past 255 would wrap round the fallback."""
    from esphome.components import text_sensor

    fn = _status_function()
    table = cg.esphome_ns.namespace("hub").namespace("HubStrings")
    with pytest.raises(ValueError, match="past the 255 string index"):
        text_sensor.add_table_on_change(
            fn,
            cg.MockObj("hub_a", "->"),
            MockObj("tx_a"),
            fn.param("status"),
            cg.RegisterField(register=0, mask=0x1F),
            table=table,
            first=240,
        )


@pytest.mark.asyncio
async def test_publish_children_publishes_only_configured_children() -> None:
    """Each configured child publishes its state in states order."""
    fn = _status_function()
    status = fn.param("status")
    hub = cg.MockObj("hub_a", "->")

    async def sub_entities(key: str, _: None) -> MockObj | None:
        return None if key == "absent" else MockObj(f"bs_{key}", "->")

    await fn.publish_children(
        hub, sub_entities, {"b": status[1], "absent": status[2], "a": status[0]}
    )
    ch.CORE.flush_tasks()
    assert _after_includes() == [
        (
            "static void esphome__hub_a__status_fn(const hub::Regs & esphome__arg_status) {\n"
            "  ::bs_b->publish_state(esphome__arg_status[1]);\n"
            "  ::bs_a->publish_state(esphome__arg_status[0]);\n}"
        )
    ]


async def _emit_component(
    create: Callable[[ConfigType], Awaitable[MockObj]], *args: Any
) -> tuple[MockObj, list[str]]:
    """Run ``create`` on a fresh CORE and return the var and the statements it added."""
    ch.CORE.reset()
    id_ = ID("comp", is_declaration=True, type=ct.Component)
    ch.CORE.component_ids.add("comp")
    var = await create({const.CONF_ID: id_, const.CONF_SETUP_PRIORITY: 800.0}, *args)
    statements = [str(s) for s in ch.CORE.main_statements]
    ch.CORE.flush_tasks()  # run the source table job register_component queued
    return var, statements


async def _two_line_form(config: ConfigType, *args: Any) -> MockObj:
    var = cg.new_Pvariable(config[const.CONF_ID], *args)
    await cg.register_component(var, config)
    return var


@pytest.mark.asyncio
@pytest.mark.parametrize(
    "args",
    [
        (),
        (42, cg.RawExpression("&foo")),
        (cg.TemplateArguments(cg.uint8),),
    ],
    ids=["no-args", "ctor-args", "template-args"],
)
async def test_new_component_matches_two_line_form(args: tuple[Any, ...]) -> None:
    expected_var, expected = await _emit_component(_two_line_form, *args)
    var, statements = await _emit_component(cg.new_component, *args)
    assert statements == expected
    assert str(var) == str(expected_var)
    assert str(var.base.type) == str(expected_var.base.type)
    assert any("App.register_component_(comp" in s for s in statements)


def _blocks() -> str:
    return "\n".join(s for s in _main() if "esphome__listener_" in s)


def test_entity_listeners_blocks_avoid_config_ids() -> None:
    """A config id that takes the block's name, such as a raw_data_id, pushes the block to another name."""
    ch.CORE.config = {"raw": [{"id": ID("esphome__listener_blocks")}]}
    key_listeners().add_callback(static_key("key_a"), cg.RawExpression("on_a"))
    ch.CORE.flush_tasks()
    text = "\n".join(_main())
    assert "} esphome__listener_blocks PROGMEM" not in text
    assert "install_flash_callbacks((&esphome__listener_blocks_2), 1);" in text


def test_entity_listeners_one_flash_block_per_entity() -> None:
    """Static entities get one record each in one PROGMEM struct, installed with one call."""
    ch.CORE.config = {}
    key_a, key_b = static_key("key_a"), static_key("key_b")
    listeners = key_listeners()
    listeners.add_callback(key_a, cg.RawExpression("on_a"))
    listeners.add_callback(key_b, cg.RawExpression("on_b"))
    listeners.add_callback(key_a, cg.RawExpression("on_a2"))
    ch.CORE.flush_tasks()
    text = _blocks()
    assert "ESPHOME_FLASH_CONSTINIT static const struct {" in text
    assert "esphome::FlashCallbackRecord<void(), 2> r0;" in text
    assert "esphome::FlashCallbackRecord<void(), 1> r1;" in text
    assert "} esphome__listener_blocks PROGMEM = {" in text
    assert text.count("(esphome::CallbackBlockHeader::FLASH | 2)") == 1
    assert _main()[-1] == (
        "esphome::install_flash_callbacks((&esphome__listener_blocks), 2);"
    )


_OBSERVER = cg.esphome_ns.class_("Observer")


def _observers(*names: str) -> list[cg.MockObj]:
    return [
        cg.new_Pvariable(ID(name, is_declaration=True, type=_OBSERVER))
        for name in names
    ]


def test_entity_listeners_method_thunk_and_parameters() -> None:
    """A static object's method needs no generated function; parameters reach both thunk kinds."""
    ch.CORE.config = {}
    key = static_key("key_a")
    mqtt = cg.new_Pvariable(
        ID("mqtt_a", is_declaration=True, type=cg.esphome_ns.class_("Mqtt"))
    )
    listeners = key_listeners([(ct.bool_, "state")])
    assert str(listeners.param("state")) == "esphome__arg_state"
    with pytest.raises(ValueError, match="has no parameter 'other'"):
        listeners.param("other")
    for kwargs in ({}, {"call": cg.MockObj("on")(), "method": (mqtt, KEY_ENTITY, "m")}):
        with pytest.raises(ValueError, match="give one of call and method"):
            listeners.register(key, **kwargs)
    listeners.register(key, method=(mqtt, cg.esphome_ns.class_("Mqtt"), "on_state"))
    listeners.register(key, cg.MockObj("other")(listeners.param("state")))
    ch.CORE.flush_tasks()
    text = _blocks()
    assert (
        "{(&esphome::callback_method_thunk<Mqtt, (&Mqtt::on_state), bool>), static_cast<Mqtt *>("
        in text
    )
    assert "&esphome::callback_function_thunk<bool>" in text
    assert "other(esphome__arg_state);" in "\n".join(_after_includes())


def test_entity_listeners_equal_calls_keep_their_own_function() -> None:
    """Two calls with the same text are not merged: a lambda in them may keep static state."""
    ch.CORE.config = {}
    listeners = key_listeners()
    call = "[]() { static int count = 0; count++; }()"
    for key in (static_key("key_a"), static_key("key_b")):
        listeners.register(key, cg.RawExpression(call))
    ch.CORE.flush_tasks()
    assert "\n".join(_after_includes()).count(call) == 2


def test_entity_listeners_alias_shares_the_entity_block() -> None:
    """An alias made with cg.Pvariable names the same entity: one block holds both entries."""
    ch.CORE.config = {}
    key = static_key("key_a")
    alias = cg.Pvariable(ID("key_alias", is_declaration=True, type=KEY_ENTITY), key)
    listeners = key_listeners()
    listeners.add_callback(key, cg.RawExpression("on_a"))
    listeners.add_callback(alias, cg.RawExpression("on_b"))
    ch.CORE.flush_tasks()
    assert "esphome::FlashCallbackRecord<void(), 2> r0;" in _blocks()
    assert (
        "esphome::install_flash_callbacks((&esphome__listener_blocks), 1);" in _main()
    )


@pytest.mark.parametrize(
    ("define", "member"),
    [
        (None, "callback_"),
        ("add_define", "raw_callback_"),
        ("build_flag", "raw_callback_"),
    ],
)
def test_entity_listeners_member_without_define(
    define: str | None, member: str
) -> None:
    """The listeners go to the member the define selects, whether it comes from add_define or a -D flag."""
    if define == "add_define":
        cg.add_define("USE_KEY_RAW")
    elif define == "build_flag":
        cg.add_build_flag("-DUSE_KEY_RAW")
    listeners = ch.EntityListeners(
        KEY_ENTITY, "raw_callback_", [], member_without=("USE_KEY_RAW", "callback_")
    )
    listeners.add_callback(static_key("key_a"), cg.RawExpression("on_a"))
    ch.CORE.flush_tasks()
    assert f"->{member})" in _blocks()


def test_entity_listeners_add_after_emit_raises() -> None:
    listeners = key_listeners()
    key = static_key("key_a")
    listeners.add_callback(key, cg.RawExpression("on_a"))
    ch.CORE.flush_tasks()
    with pytest.raises(ValueError, match="after the blocks were emitted"):
        listeners.add_callback(key, cg.RawExpression("on_a"))


def test_entity_listeners_method_converts_to_the_declaring_class() -> None:
    """The object is converted to the method's class before its type is erased, so a base that is not
    the first one gets its own address."""
    ch.CORE.config = {}
    key = static_key("key_a")
    (obs,) = _observers("obs")
    key_listeners().register(key, method=(obs, cg.esphome_ns.class_("Base"), "on"))
    ch.CORE.flush_tasks()
    assert "static_cast<Base *>(reinterpret_cast<Observer *>(" in _blocks()


def test_entity_listeners_followers_after_the_others() -> None:
    """Listeners from generated code run in the order added; followers after them, in the order
    registered, even when registered first."""
    ch.CORE.config = {}
    key = static_key("key_a")
    follower_1, follower_2, main_1, main_2 = _observers(
        "follower_1", "follower_2", "main_1", "main_2"
    )
    listeners = key_listeners()
    listeners.register(key, method=(follower_1, _OBSERVER, "on"), follower=True)
    listeners.register(key, method=(main_1, _OBSERVER, "on"))
    listeners.add_callback(key, cg.RawExpression("automation"))
    listeners.register(key, method=(follower_2, _OBSERVER, "on"), follower=True)
    listeners.register(key, method=(main_2, _OBSERVER, "on"))
    ch.CORE.flush_tasks()
    text = _blocks()
    order = [
        text.index("(&automation)" if name == "automation" else f"__{name}__pstorage")
        for name in ("main_1", "automation", "main_2", "follower_1", "follower_2")
    ]
    assert order == sorted(order)


def test_entity_listeners_method_needs_a_constant_address() -> None:
    """The entry holds the object's address, so an object without one needs a call instead."""
    with pytest.raises(EsphomeError, match="mqtt_a must be created .*pass a call"):
        key_listeners().register(
            static_key("key_a"),
            method=(cg.MockObj("mqtt_a", "->"), _OBSERVER, "on_state"),
        )


def test_entity_listeners_need_a_constant_address() -> None:
    """The block's record names the entity's address, so the entity must be made with cg.new_Pvariable."""
    with pytest.raises(
        EsphomeError, match=r"key_rt must be created .* to have listeners"
    ):
        key_listeners().add_callback(
            cg.MockObj("key_rt", "->"), cg.RawExpression("on_rt")
        )


def test_entity_listeners_of_a_late_entity() -> None:
    """An entity defined after its listeners are added gets its address in the block."""
    ch.CORE.config = {}
    late = cg.LatePvariable(ID("key_a", is_declaration=True, type=KEY_ENTITY))
    key_listeners().add_callback(late.var, cg.RawExpression("on_a"))
    late.define(KEY_ENTITY)
    ch.CORE.flush_tasks()
    assert "static_cast<keys::Key *>(" in _blocks()
    assert "install_flash_callbacks" in _main()[-1]


@pytest.mark.asyncio
async def test_entity_listeners_of_a_never_defined_entity_raise() -> None:
    """A LatePvariable that got a listener but was never defined has no address for its record."""
    late = cg.LatePvariable(ID("key_a", is_declaration=True, type=KEY_ENTITY))
    key_listeners().add_callback(late.var, cg.RawExpression("on_a"))
    with pytest.raises(EsphomeError, match="key_a has no static address"):
        await ch._emit_entity_listeners()


def test_after_listener_install_runs_after_the_install() -> None:
    """Statements added for after the install follow it, and are emitted without any block too."""
    ch.CORE.config = {}
    cg.add_after_listener_install(cg.RawExpression("publish_a()"))
    key_listeners().add_callback(static_key("key_a"), cg.RawExpression("on_a"))
    ch.CORE.flush_tasks()
    main = _main()
    install = next(i for i, s in enumerate(main) if "install_flash_callbacks" in s)
    assert main.index("publish_a();") > install
    with pytest.raises(ValueError, match="after the blocks were emitted"):
        cg.add_after_listener_install(cg.RawExpression("publish_b()"))


def test_after_listener_install_without_listeners() -> None:
    ch.CORE.config = {}
    cg.add_after_listener_install(cg.RawExpression("publish_a()"))
    ch.CORE.flush_tasks()
    assert _main() == ["publish_a();"]
