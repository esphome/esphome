from collections import Counter
from collections.abc import Awaitable, Callable, Hashable, Mapping
from dataclasses import dataclass, field
import logging
from typing import TYPE_CHECKING, Any, NamedTuple

from esphome.const import (
    CONF_ID,
    CONF_SAFE_MODE,
    CONF_SETUP_PRIORITY,
    CONF_TYPE_ID,
    CONF_UPDATE_INTERVAL,
    KEY_PAST_SAFE_MODE,
)
from esphome.core import (
    CORE,
    ID,
    CoroPriority,
    core_data_accessor,
    coroutine,
    coroutine_with_priority,
)
from esphome.coroutine import FakeAwaitable
from esphome.cpp_generator import (
    ArrayInitializer,
    AssignmentExpression,
    BinOpExpression,
    HexIntLiteral,
    MockObj,
    MockObjClass,
    RawExpression,
    RawStatement,
    Statement,
    StaticCastExpression,
    UnaryOpExpression,
    add,
    add_define,
    add_global,
    defined_values,
    get_variable,
    new_Pvariable,
    safe_exp,
    shared_static_function,
    statement,
    static_function,
    static_pointer_address,
    unique_global_id,
)
from esphome.cpp_types import App, nullptr, void
from esphome.helpers import cpp_string_escape
from esphome.types import (
    ConfigFragmentType,
    ConfigType,
    Expression,
    SafeExpType,
    TemplateArgsType,
)
from esphome.util import Registry, RegistryEntry

if TYPE_CHECKING:
    from esphome.core.entity_helpers import SubEntities

_LOGGER = logging.getLogger(__name__)

_COMPONENT_SOURCE_DOMAIN = "component_source_pool"

# Maximum unique component source names (8-bit index, 0 = not set)
_MAX_COMPONENT_SOURCES = 0xFF  # 255


@dataclass
class ComponentSourcePool:
    """Pool of component source names for PROGMEM lookup table.

    Source names are registered during to_code() and assigned 1-based indices.
    Index 0 means "not set" (returns LOG_STR("<unknown>")). At render time,
    the pool generates a C++ PROGMEM table + lookup function.
    """

    sources: dict[str, int] = field(default_factory=dict)
    table_registered: bool = False


_get_source_pool = core_data_accessor(_COMPONENT_SOURCE_DOMAIN, ComponentSourcePool)


_REGISTERED_COMPONENTS_DOMAIN = "registered_components"

# Below every finite priority, so the job runs only once every other job,
# including FINAL ones and to_code tasks pushed down by waiting, is done.
_AFTER_ALL_JOBS = float("-inf")
# setup_priority::DATA, the Component default
_DATA_PRIORITY = 600.0


@dataclass
class _RegisteredComponents:
    """C++ type of each register_component() call, which sizes App.components_
    and App.looping_components_."""

    types: list[str] = field(default_factory=list)
    emitted: bool = False
    # Component ids in registration order
    setup: list[str] = field(default_factory=list)
    # Setup priority overrides by _component_key(), from YAML or set_setup_priority()
    priority_overrides: dict[str, float] = field(default_factory=dict)


def _component_key(var: MockObj) -> str:
    # A cg.Pvariable alias shares the static address of the object it names
    return static_pointer_address(var) or str(var.base)


_get_registered_components = core_data_accessor(
    _REGISTERED_COMPONENTS_DOMAIN, _RegisteredComponents
)


@coroutine_with_priority(_AFTER_ALL_JOBS)
async def add_component_counts() -> None:
    """Emit ESPHOME_COMPONENT_COUNT and ESPHOME_LOOPING_COMPONENT_COUNT from the
    components actually registered; declared but unregistered ids take no slot."""
    registered = _get_registered_components()
    registered.emitted = True
    add_define("ESPHOME_COMPONENT_COUNT", len(registered.types))
    # Exact looping count, summed per type at C++ compile time. HasLoopOverride<T>
    # handles an ambiguous &T::loop from multiple inheritance.
    terms = [
        f"({count} * HasLoopOverride<{cpp_type}>::value)"
        for cpp_type, count in Counter(registered.types).items()
    ] or ["0"]
    constexpr_expr = " + \\\n  ".join(terms)
    add_global(
        RawStatement(
            f"static constexpr size_t ESPHOME_LOOPING_COMPONENT_COUNT = \\\n"
            f"  {constexpr_expr};"
        )
    )
    # In namespace esphome so analyze-memory counts it as core; at least 1 to avoid a zero-length array
    add_global(
        RawStatement(
            "namespace esphome {\n"
            "static Component *looping_components_storage[std::max<size_t>(ESPHOME_LOOPING_COMPONENT_COUNT, 1)];\n"
            "}  // namespace esphome"
        )
    )


def _ensure_source_table_registered() -> None:
    """Schedule the table generation job (once)."""
    pool = _get_source_pool()
    if pool.table_registered:
        return
    pool.table_registered = True
    CORE.add_job(_generate_component_source_table)


def register_component_source(name: str) -> int:
    """Register a component source name and return its 1-based index.

    Deduplicates: multiple components from the same source share one index.
    """
    if not name:
        return 0
    pool = _get_source_pool()
    if name in pool.sources:
        return pool.sources[name]
    idx = len(pool.sources) + 1
    if idx > _MAX_COMPONENT_SOURCES:
        if not CORE.testing_mode:
            _LOGGER.warning(
                "Too many unique component source names (max %d), "
                "'%s' will show as '<unknown>'",
                _MAX_COMPONENT_SOURCES,
                name,
            )
        return 0
    pool.sources[name] = idx
    _ensure_source_table_registered()
    return idx


def _generate_source_table_code(
    table_var: str,
    lookup_fn: str,
    strings: dict[str, int],
) -> str:
    """Generate C++ PROGMEM table + LogString* lookup for component sources.

    Same pattern as entity_helpers._generate_category_code but returns
    const LogString* instead of const char* (needed for LOG_STR_ARG).
    """
    if not strings:
        return ""

    sorted_strings = sorted(strings.items(), key=lambda x: x[1])
    count = len(sorted_strings)

    # Emit individual PROGMEM char arrays so string data lives in flash on ESP8266
    lines: list[str] = []
    var_names: list[str] = []
    for i, (s, _) in enumerate(sorted_strings):
        var_name = f"{table_var}_STR_{i}"
        var_names.append(var_name)
        lines.append(
            f"static const char {var_name}[] PROGMEM = {cpp_string_escape(s)};"
        )

    entries = ", ".join(var_names)
    lines.append(f"static const char *const {table_var}[] PROGMEM = {{{entries}}};")
    lines.append(f"const LogString *{lookup_fn}(uint8_t index) {{")
    cond = "index == 0" if count >= 255 else f"index == 0 || index > {count}"
    lines.append(f'  if ({cond}) return LOG_STR("<unknown>");')
    lines.append("  return reinterpret_cast<const LogString *>(")
    lines.append(f"    progmem_read_ptr(&{table_var}[index - 1]));")
    lines.append("}")
    return "\n".join(lines) + "\n"


@coroutine_with_priority(CoroPriority.FINAL)
async def _generate_component_source_table() -> None:
    """Generate the component source lookup table as a FINAL-priority job.

    Runs after all component to_code() calls have registered their sources.
    """
    pool = _get_source_pool()
    if code := _generate_source_table_code(
        "COMP_SRC_TABLE", "component_source_lookup", pool.sources
    ):
        add_global(
            RawStatement(f"namespace esphome {{\n{code}}}  // namespace esphome")
        )


_SLOT_COUNTER_DOMAIN = "slot_counter"


@dataclass
class _SlotCounterState:
    """Per-run slot counter state: requested counts per define and key, and
    already-emitted defines."""

    counts: dict[str, dict[Hashable, int]] = field(default_factory=dict)
    emitted: set[str] = field(default_factory=set)


_get_slot_counter_state = core_data_accessor(_SLOT_COUNTER_DOMAIN, _SlotCounterState)


def get_slot_count(define: str) -> int:
    """Value `define` would be emitted with so far: the largest count requested
    under any one key, which is the plain request count when no key is used."""
    counts = _get_slot_counter_state().counts.get(define)
    return max(counts.values()) if counts else 0


def slot_counter(define: str) -> Callable[..., None]:
    """Create a request_slot function for codegen-sized storage.

    The pattern behind a StaticVector listener array: a consumer's to_code
    calls the returned function once per slot it will occupy at runtime, and
    at FINAL priority — after every consumer's to_code has run — `define` is
    emitted with the requested count. No requests, no define: the guarded
    storage and its registration method compile out entirely.

    When several objects each declare the storage at the same size (one list
    per receiver, per hub, ...) the caller passes the owning object as `key`
    and the define becomes the largest count any one key requested, not the
    total. Requests without a key share one count.

    The counts live in a table under CORE.data, which clears between runs.
    A request arriving after the define was already emitted raises instead of
    silently undercounting: the define would keep the stale smaller value and
    StaticVector::push_back would drop the extra listener at runtime.
    """

    @coroutine_with_priority(CoroPriority.FINAL)
    async def emit_job() -> None:
        state = _get_slot_counter_state()
        state.emitted.add(define)
        # Scheduled only by the first request, so there is at least one count here.
        add_define(define, max(state.counts[define].values()))

    def request_slot(key: Hashable = None) -> None:
        state = _get_slot_counter_state()
        if define in state.emitted:
            raise ValueError(
                f"slot_counter('{define}'): slot requested after the count "
                f"define was emitted; request slots from to_code, not from a "
                f"job running after FINAL emission"
            )
        counts = state.counts.get(define)
        if counts is None:
            counts = state.counts[define] = {}
            CORE.add_job(emit_job)
        elif (key is None) != (None in counts):
            # a keyed and an unkeyed request would compare buckets instead of adding up
            raise ValueError(
                f"slot_counter('{define}'): every request must use a key, or none of them"
            )
        counts[key] = counts.get(key, 0) + 1

    return request_slot


# Define of every cg.slot_list() -> its hub's domain. Filled at import time, so no per-run state.
_SLOT_LIST_DOMAINS: dict[str, str] = {}


def slot_list(define: str, register: str, domain: str) -> Callable[..., Expression]:
    """Create the codegen side of a `SLOT_LIST` (esphome/core/helpers.h).

    `register_item(hub, *args)` reserves a slot for `hub` and returns the
    `hub->register(args...)` call. `define` is the largest count of any one hub, and 0
    when `domain` (the hub's DOMAIN) is built but nothing registered. Call it in the
    hub's `__init__.py`, since a platform module may not be imported.
    """
    if _SLOT_LIST_DOMAINS.setdefault(define, domain) != domain:
        raise ValueError(
            f"cg.slot_list('{define}') already belongs to {_SLOT_LIST_DOMAINS[define]}"
        )
    request_slot = slot_counter(define)

    def register_item(hub: MockObj, *args: Any) -> Expression:
        request_slot(str(hub))
        return getattr(hub, register)(*args)

    return register_item


@coroutine_with_priority(CoroPriority.FINAL)
async def emit_empty_slot_lists() -> None:
    """Emit 0 for each `cg.slot_list()` define of a built hub that nothing registered into."""
    from esphome.config import iter_components

    state = _get_slot_counter_state()
    # components and platforms; C++ unit tests have no MULTI_CONF hub entry and set the define
    built = {name.rpartition(".")[2] for name, _ in iter_components(CORE.config)}
    # leave a define set by hand (a test manifest override) alone
    done = state.counts.keys() | {d.name for d in CORE.defines}
    for define, domain in _SLOT_LIST_DOMAINS.items():
        if domain in built and define not in done:
            state.emitted.add(define)
            add_define(define, 0)


_HUB_FUNCTION_DOMAIN = "hub_function"


@dataclass
class _HubFunctionState:
    """One run's items per hub (keyed by ``str(hub)``) for one HubFunction."""

    hubs: dict[str, tuple[MockObj, list[Expression | Statement]]] = field(
        default_factory=dict
    )
    emitted: bool = False


@dataclass
class _HubFunctionData:
    """One run's state for every HubFunction, keyed by the instance, plus the names emitted."""

    states: dict["HubFunction", _HubFunctionState] = field(default_factory=dict)
    names: set[str] = field(default_factory=set)


_hub_function_data = core_data_accessor(_HUB_FUNCTION_DOMAIN, _HubFunctionData)


def _arg(name: str) -> str:
    # Prefixed, so a parameter cannot hide an entity id the items name
    return f"esphome__arg_{name}"


class HubFunction:
    """One generated function per hub, ``esphome__<hub>__<name>_fn``, built from the items its children
    ``add`` in ``to_code`` and passed to the ``set_<name>_publisher()`` that ``HUB_PUBLISHER`` declares.
    A hub without items keeps ``nullptr``. ``void`` items are statements or expressions; ``bool`` items
    are expressions that all run (no short-circuit), and the function returns whether any was true.
    """

    def __init__(
        self,
        name: str,
        return_type: MockObj,
        parameters: TemplateArgsType,
        *,
        define: str | None = None,
    ) -> None:
        if str(return_type) not in ("void", "bool"):
            raise ValueError(f"HubFunction '{name}' returns void or bool")
        self._name = name
        self._return_type = return_type
        self._returns_bool = str(return_type) == "bool"
        self._parameters = [(type_, _arg(arg)) for type_, arg in parameters]
        self._define = define

        @coroutine_with_priority(CoroPriority.FINAL)
        async def emit_job() -> None:
            self._emit()

        self._emit_job = emit_job

    def param(self, name: str) -> MockObj:
        """The parameter ``name``, for use in the items."""
        arg = _arg(name)
        if arg not in (param for _, param in self._parameters):
            raise ValueError(f"HubFunction '{self._name}' has no parameter '{name}'")
        return MockObj(arg)

    def add(self, hub: MockObj, item: Expression | Statement) -> None:
        """Append ``item`` to the function of ``hub``, a plain variable such as ``cg.get_variable``'s."""
        if self._returns_bool and isinstance(item, Statement):
            raise ValueError(f"HubFunction '{self._name}' takes bool expressions")
        state = self._state()
        if state.emitted:
            raise ValueError(
                f"HubFunction '{self._name}': item for {hub} added after the "
                f"functions were emitted; add items from to_code"
            )
        if not state.hubs:
            CORE.add_job(self._emit_job)
        state.hubs.setdefault(str(hub), (hub, []))[1].append(item)

    def _state(self) -> _HubFunctionState:
        # Keyed by the instance, which lives for the process; CORE.data clears between runs
        return _hub_function_data().states.setdefault(self, _HubFunctionState())

    def _body(self, items: list[Expression | Statement]) -> list[Statement]:
        if not self._returns_bool:
            return [statement(item) for item in items]
        any_ = MockObj("esphome__found")
        return [
            statement(AssignmentExpression(self._return_type, "", any_, False)),
            *(statement(BinOpExpression(any_, "|=", item)) for item in items),
            RawStatement(f"return {any_};"),
        ]

    def _emit(self) -> None:
        state = self._state()
        state.emitted = True
        if self._define is not None:
            add_define(self._define)
        names = _hub_function_data().names
        for hub, items in state.hubs.values():
            name = f"esphome__{hub}__{self._name}_fn"
            if name in names:
                raise ValueError(f"HubFunction: two functions named {name}")
            names.add(name)
            fn = static_function(
                name, self._return_type, self._parameters, self._body(items)
            )
            add(getattr(hub, f"set_{self._name}_publisher")(fn))

    async def publish_children(
        self,
        hub: MockObj,
        sub_entities: "SubEntities",
        states: Mapping[str, Expression],
    ) -> None:
        """Create each configured child of ``states`` and add ``::<child>->publish_state(<state>);``."""
        from esphome.automation import parent_ref

        for key, state in states.items():
            if (var := await sub_entities(key, None)) is not None:
                self.add(hub, parent_ref(var).publish_state(state))


_ENTITY_LISTENERS_DOMAIN = "entity_listeners"


class _ListenerEntry(NamedTuple):
    listeners: "EntityListeners"
    entity: MockObj
    entry: ArrayInitializer
    # (component, default priority) of a setup-time listener
    setup: tuple[MockObj, float] | None


class _ListenerBlock(NamedTuple):
    listeners: "EntityListeners"
    entity: MockObj
    member: str
    entries: list[ArrayInitializer]


@dataclass
class _EntityListenersData:
    entries: list[_ListenerEntry] = field(default_factory=list)
    # Generated statements that must run once the blocks are installed
    after_install: list[Statement] = field(default_factory=list)
    scheduled: bool = False
    emitted: bool = False


def _listeners_data_to_add(what: str) -> _EntityListenersData:
    data = _entity_listeners_data()
    if data.emitted:
        raise ValueError(
            f"{what} added after the blocks were emitted; add it from to_code"
        )
    if not data.scheduled:
        data.scheduled = True
        CORE.add_job(_emit_entity_listeners)
    return data


def add_after_listener_install(expression: Expression | Statement) -> None:
    """Emit ``expression`` in the generated setup after the listener blocks are installed.

    For a publish from generated code, such as an initial state, that the entity's build-time listeners
    must see.
    """
    _listeners_data_to_add(f"{expression}").after_install.append(statement(expression))


_entity_listeners_data = core_data_accessor(
    _ENTITY_LISTENERS_DOMAIN, _EntityListenersData
)


_FLASH_BLOCK = MockObj("esphome::CallbackBlockHeader::FLASH")
_CONSTANT_BLOCK = MockObj("esphome::ConstantCallbackBlock")
_CALLBACK_MANAGER = MockObj("esphome::LazyCallbackManager")


class EntityListeners:
    """The compile-time listeners of one ``LazyCallbackManager`` member, one flash block per entity.

    With ``member_without=(define, member)`` they go to ``member`` when ``define`` is not set.
    """

    def __init__(
        self,
        entity_type: MockObjClass,
        member: str,
        parameters: TemplateArgsType,
        *,
        member_without: tuple[str, str] | None = None,
    ) -> None:
        self._entity_type = entity_type
        self._member = member
        self._member_without = member_without
        self._parameters = [(type_, _arg(arg)) for type_, arg in parameters]
        types = ", ".join(str(safe_exp(type_)) for type_, _ in parameters)
        self._signature = f"void({types})"

    def __repr__(self) -> str:
        return f"EntityListeners '{self._entity_type}::{self._member}'"

    @property
    def entity_type(self) -> MockObjClass:
        return self._entity_type

    @property
    def signature(self) -> str:
        """The callback signature, such as ``void(bool)``."""
        return self._signature

    @property
    def parameters(self) -> TemplateArgsType:
        """Every parameter in order as ``(type, name)``."""
        return self._parameters

    def resolve_member(self) -> str:
        """The member the listeners go to with the defines set so far."""
        if self._member_without is None:
            return self._member
        define, member = self._member_without
        return self._member if define in defined_values() else member

    def param(self, name: str) -> MockObj:
        """The parameter ``name``, for use in a call passed to ``register``."""
        arg = _arg(name)
        if arg not in (param for _, param in self._parameters):
            raise ValueError(f"{self!r} has no parameter '{name}'")
        return MockObj(arg)

    def register(
        self,
        entity: MockObj,
        call: Expression | Statement | None = None,
        *,
        method: tuple[MockObj, MockObjClass, str] | None = None,
        setup_of: MockObj | None = None,
        setup_priority: float | None = None,
    ) -> None:
        """Run ``call`` (built with ``parent_ref`` and ``param()``) or ``Class::name`` of ``obj`` for
        ``method=(obj, Class, "name")``; ``setup_of`` marks a listener its ``setup()`` used to add (DATA
        priority unless ``setup_priority`` says otherwise)."""
        if (call is None) == (method is None):
            raise ValueError(f"{self!r}: give one of call and method")
        if setup_of is None:
            if setup_priority is not None:
                raise ValueError(f"{self!r}: setup_priority needs setup_of")
            setup = None
        else:
            setup = (
                setup_of,
                _DATA_PRIORITY if setup_priority is None else setup_priority,
            )
        if method is None:
            self._add_function(entity, call, setup)
        else:
            self._add_method(entity, *method, setup)

    def add_callback(self, entity: MockObj, function: Expression) -> None:
        """Call the static ``function``, which takes the parameters as ``_apply_params`` does, for ``entity``."""
        self._add_entry(entity, self._function_entry(function), None)

    def _add_method(
        self,
        entity: MockObj,
        obj: MockObj,
        class_: MockObjClass,
        method: str,
        setup: tuple[MockObj, float] | None,
    ) -> None:
        """Call ``class_::method`` of ``obj`` with the parameters for ``entity``; one shared function serves
        every static ``obj``."""
        if (address := static_pointer_address(obj)) is None:
            from esphome.automation import parent_ref

            # Through class_, as the static path calls it
            target = StaticCastExpression(class_.operator("ptr"), parent_ref(obj))
            call = getattr(MockObj(target, "->"), method)(
                *(MockObj(arg) for _, arg in self._parameters)
            )
            self._add_function(entity, call, setup)
            return
        member = UnaryOpExpression("&", getattr(MockObj(class_, "::"), method))
        thunk = MockObj("esphome::callback_method_thunk").template(
            class_, member, *self._types
        )
        ctx = StaticCastExpression(class_.operator("ptr"), RawExpression(address))
        self._add_entry(
            entity, ArrayInitializer(UnaryOpExpression("&", thunk), ctx), setup
        )

    @property
    def _types(self) -> list[SafeExpType]:
        return [type_ for type_, _ in self._parameters]

    def _function_entry(self, function: Expression) -> ArrayInitializer:
        thunk = MockObj("esphome::callback_function_thunk").template(*self._types)
        typed = MockObj("static_cast").template(
            MockObj("esphome::callback_function_t").template(*self._types)
        )(UnaryOpExpression("&", function))
        ctx = MockObj("reinterpret_cast").template(void.operator("ptr"))(typed)
        return ArrayInitializer(UnaryOpExpression("&", thunk), ctx)

    def _add_function(
        self,
        entity: MockObj,
        call: Expression | Statement,
        setup: tuple[MockObj, float] | None,
    ) -> None:
        from esphome.automation import _apply_params

        function = shared_static_function(
            f"esphome__{entity}__listener",
            void,
            _apply_params(self._parameters),
            [statement(call)],
        )
        self._add_entry(entity, self._function_entry(function), setup)

    def _add_entry(
        self,
        entity: MockObj,
        entry: ArrayInitializer,
        setup: tuple[MockObj, float] | None,
    ) -> None:
        _listeners_data_to_add(f"{self!r}: listener for {entity}").entries.append(
            _ListenerEntry(self, entity, entry, setup)
        )


@coroutine_with_priority(_AFTER_ALL_JOBS)
async def _emit_entity_listeners() -> None:
    """Emit each entity's constant listener blocks and install them once every automation is built, then
    the statements that must run after."""
    data = _entity_listeners_data()
    data.emitted = True
    if data.entries:
        _emit_blocks(data)
    for after in data.after_install:
        add(after)


def _emit_blocks(data: _EntityListenersData) -> None:
    from esphome.automation import parent_ref

    blocks: dict[tuple[str, str], _ListenerBlock] = {}
    # Keyed like the entity blocks, so an alias of a registered component finds it
    registered = _get_registered_components()
    components = {
        key: (i, registered.priority_overrides.get(key))
        for i, key in enumerate(
            _component_key(MockObj(name)) for name in registered.setup
        )
    }

    def setup_order(entry: _ListenerEntry) -> tuple[int, float, int]:
        # Main-time first, then as setup() ran
        if entry.setup is None:
            return (0, 0.0, 0)
        component, priority = entry.setup
        if (found := components.get(_component_key(component))) is None:
            raise ValueError(
                f"{entry.listeners!r}: setup_of {component.base} must be a registered component"
            )
        position, override = found
        if override is not None:
            priority = override
        return (1, -priority, position)

    # Stable, so equal keys keep the order added
    for entry in sorted(data.entries, key=setup_order):
        member = entry.listeners.resolve_member()
        # A cg.Pvariable alias shares the static address of the object it names
        key = (static_pointer_address(entry.entity) or str(entry.entity), member)
        blocks.setdefault(
            key, _ListenerBlock(entry.listeners, entry.entity, member, [])
        ).entries.append(entry.entry)
    records: list[tuple[MockObj, ArrayInitializer]] = []
    # Entities without a constant address get a null manager in flash and theirs at install
    managers: list[UnaryOpExpression] = []
    for block in blocks.values():
        count = len(block.entries)
        address = static_pointer_address(block.entity)
        owner = StaticCastExpression(
            block.listeners.entity_type.operator("ptr"),
            parent_ref(block.entity) if address is None else RawExpression(address),
        )
        manager = UnaryOpExpression("&", getattr(MockObj(owner, "->"), block.member))
        if address is None:
            # Typed first, so a manager of another signature fails to compile
            managers.append(
                MockObj("static_cast").template(
                    _CALLBACK_MANAGER.template(
                        RawExpression(block.listeners.signature)
                    ).operator("ptr")
                )(manager)
            )
            manager = nullptr
        record = ArrayInitializer(
            manager,
            ArrayInitializer(BinOpExpression(_FLASH_BLOCK, "|", count)),
            ArrayInitializer(*block.entries),
        )
        type_ = _CONSTANT_BLOCK.template(
            RawExpression(block.listeners.signature), count
        )
        records.append((type_, record))
    # Local to setup(), which the entity types let name their callback managers. A config id such as a
    # raw_data_id can take the plain name; emitted last, so nothing claims it later
    name = unique_global_id("esphome__listener_blocks", None).id
    members = " ".join(f"{t} r{i};" for i, (t, _) in enumerate(records))
    initializer = ArrayInitializer(*(r for _, r in records))
    add(
        RawStatement(
            f"ESPHOME_FLASH_CONSTINIT static const struct {{ {members} }} {name} PROGMEM = {initializer};"
        )
    )
    args: list[SafeExpType] = [UnaryOpExpression("&", MockObj(name)), len(records)]
    if managers:
        managers_name = unique_global_id("esphome__listener_managers", None).id
        add(
            RawStatement(
                f"void *const {managers_name}[] = {ArrayInitializer(*managers)};"
            )
        )
        args.append(MockObj(managers_name))
    add(MockObj("esphome::callback_blocks_install")(*args))


@dataclass(frozen=True, kw_only=True)
class RegisterField:
    """The field ``(values[register] >> shift) & mask`` of a hub's register array.

    ``on`` lists the field values a binary sensor reads as on.
    """

    register: int
    shift: int = 0
    mask: int = 0x01
    on: tuple[int, ...] = (1,)

    def __post_init__(self) -> None:
        # Checked when the table row is built, so a bad row fails on import, not only when configured
        if any(value & ~self.mask for value in self.on):
            raise ValueError(
                f"RegisterField mask {self.mask:#x} with on values {self.on}: "
                "every on value must be a value of the field"
            )

    def shifted(self, values: MockObj) -> MockObj:
        """``(values[register] >> shift)``, unmasked: the C++ text helper applies the mask itself."""
        return values[self.register] >> self.shift

    def is_on(self, values: MockObj) -> MockObj:
        """Whether the field is one of ``on``.

        A one-bit field on at 1 is ``((status[1] >> 7) & 0x01)``; any other is a lookup in a bitmap of the
        on values, ``((0b0110 >> ((status[0] >> 5) & 0x03)) & 1)`` for ``mask=0x03, on=(1, 2)``.
        """
        # The bitmap is shifted by the field value, so wider fields would be an undefined C++ shift
        if self.mask > 0x1F:
            raise ValueError(
                f"RegisterField mask {self.mask:#x}: a binary field's mask must be at most 0x1F"
            )
        bits = self.shifted(values) & HexIntLiteral(self.mask)
        if self.mask == 0x01 and self.on == (1,):
            return bits
        bitmap = sum(1 << value for value in set(self.on))
        return (MockObj(f"{bitmap:#06b}") >> bits) & 1


async def gpio_pin_expression(conf):
    """Generate an expression for the given pin option.

    This is a coroutine, you must await it with a 'await' expression!
    """
    if conf is None:
        return None
    from esphome import pins

    for key, (func, _, _) in pins.PIN_SCHEMA_REGISTRY.items():
        if key in conf:
            return await coroutine(func)(conf)
    return await coroutine(pins.PIN_SCHEMA_REGISTRY[CORE.target_platform][0])(conf)


async def add_pin(
    setter: Callable[[MockObj], Expression], pin_config: ConfigType | None
) -> MockObj | None:
    """Pass the pin built from ``pin_config`` to ``setter`` and return it; skip None."""
    if (pin := await gpio_pin_expression(pin_config)) is not None:
        add(setter(pin))
    return pin


async def add_variable(
    setter: Callable[[MockObj], Expression], id_: ID | None
) -> MockObj | None:
    """Pass the variable declared by ``id_`` to ``setter`` and return it; skip None."""
    if id_ is None:
        return None
    var = await get_variable(id_)
    add(setter(var))
    return var


def add_optional[T](setter: Callable[[T], Expression], value: T | None) -> T | None:
    """Pass ``value`` to ``setter`` and return it; skip None."""
    if value is not None:
        add(setter(value))
    return value


def set_setup_priority(var, priority: float) -> None:
    """Emit a setup-priority override for the given component.

    Pairs the ``set_setup_priority()`` call with the ``USE_SETUP_PRIORITY_OVERRIDE``
    define that compiles in the core override support, so callers cannot emit one
    without the other.
    """
    add_define("USE_SETUP_PRIORITY_OVERRIDE")
    add(var.set_setup_priority(priority))
    _get_registered_components().priority_overrides[_component_key(var)] = priority


async def register_component(var, config):
    """Register the given obj as a component.

    This is a coroutine, you must await it with a 'await' expression!

    :param var: The variable representing the component.
    :param config: The configuration for the component.
    """
    import inspect

    id_ = str(var.base)
    if id_ not in CORE.component_ids:
        raise ValueError(
            f"Component ID {id_} was not declared to inherit from Component, or was registered twice. Please create a bug report with your configuration."
        )
    registered = _get_registered_components()
    if registered.emitted:
        raise ValueError(
            f"Component ID {id_} was registered after ESPHOME_COMPONENT_COUNT was emitted. Please create a bug report with your configuration."
        )
    CORE.component_ids.remove(id_)
    registered.setup.append(id_)
    if CONF_SETUP_PRIORITY in config:
        set_setup_priority(var, config[CONF_SETUP_PRIORITY])
    if CONF_UPDATE_INTERVAL in config:
        add(var.set_update_interval(config[CONF_UPDATE_INTERVAL]))

    # Set component source by inspecting the stack and getting the callee module
    # https://stackoverflow.com/a/1095621
    name = None
    try:
        for frm in inspect.stack()[1:]:
            mod = inspect.getmodule(frm[0])
            if mod is None:
                continue
            name = mod.__name__
            if name.startswith("esphome.components."):
                name = name[len("esphome.components.") :]
                break
            if name == "esphome.automation":
                name = "automation"
                # continue looking further up in stack in case we find a better one
            if name == "esphome.coroutine":
                # Only works for async-await coroutine syntax
                break
    except (KeyError, AttributeError, IndexError) as e:
        _LOGGER.warning(
            "Error while finding name of component, please report this", exc_info=e
        )
    if name is not None:
        idx = register_component_source(name)
        add(App.register_component_(var, idx))
    else:
        add(App.register_component_(var))

    registered.types.append(str(var.base.type))

    return var


async def new_component(
    config: ConfigType, *args: SafeExpType, id_key: str = CONF_ID
) -> MockObj:
    """Create the component declared by ``config[id_key]`` and register it; extra args go to the constructor."""
    var = new_Pvariable(config[id_key], *args)
    await register_component(var, config)
    return var


async def new_bus_component(
    register_device: Callable[[MockObj, ConfigType], Awaitable[None]],
    config: ConfigType,
    *args: SafeExpType,
) -> MockObj:
    """Create a component, register it and attach it to its bus.

    Extra args go to the constructor. Bus wrappers must be plain functions
    returning this coroutine, so the component source stays their caller.
    """
    var = await new_component(config, *args)
    await register_device(var, config)
    return var


async def register_parented(var, value):
    if isinstance(value, ID):
        paren = await get_variable(value)
    else:
        paren = value
    add(var.set_parent(paren))


def extract_registry_entry_config(
    registry: Registry,
    full_config: ConfigType,
) -> tuple[RegistryEntry, ConfigFragmentType]:
    key, config = next((k, v) for k, v in full_config.items() if k in registry)
    return registry[key], config


async def build_registry_entry(registry, full_config):
    registry_entry, config = extract_registry_entry_config(registry, full_config)
    type_id = full_config[CONF_TYPE_ID]
    builder = registry_entry.coroutine_fun
    return await builder(config, type_id)


async def build_registry_list(registry, config):
    actions = []
    for conf in config:
        action = await build_registry_entry(registry, conf)
        actions.append(action)
    return actions


async def build_registry_list_merged(
    registry: Registry,
    config: list[ConfigType],
    merge: Callable[[ConfigType, ConfigType], tuple[Any, list] | None],
) -> list[MockObj]:
    """Like build_registry_list, but two neighbouring entries that ``merge`` accepts are built as one Component.

    ``merge(first, second)`` returns the merged class and its constructor arguments, or None.
    """
    built = []
    i = 0
    while i < len(config):
        if i + 1 < len(config) and (merged := merge(config[i], config[i + 1])):
            type_id = config[i][CONF_TYPE_ID].copy()
            type_id.type, args = merged
            var = new_Pvariable(type_id, *args)
            await register_component(var, {})
            built.append(var)
            i += 2
            continue
        built.append(await build_registry_entry(registry, config[i]))
        i += 1
    return built


async def past_safe_mode():
    if CONF_SAFE_MODE not in CORE.config:
        return None

    def _safe_mode_generator():
        while True:
            if CORE.data.get(CONF_SAFE_MODE, {}).get(KEY_PAST_SAFE_MODE, False):
                return
            yield

    return await FakeAwaitable(_safe_mode_generator())
