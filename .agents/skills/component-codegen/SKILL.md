---
name: component-codegen
description: Write the Python side of an ESPHome component - __init__.py and platform files (sensor.py, switch.py, ...), DOMAIN and other metadata, to_code, hub child entities with sub_sensors and friends, pins and referenced components, hub-forwarding entities (ApplyButton, ApplySwitch), uart/i2c/spi constructor helpers, and CORE.data state. Use when creating a component or changing its code generation.
---

# Component code generation

Read https://developers.esphome.io/architecture/components/ for the component lifecycle and how a
component is registered. Schema rules and schema extraction are in the `config-validation` skill;
automations (`on_*`, actions, conditions) in the `automations` skill.

## Files

```
components/[component_name]/
├── __init__.py          # Component configuration schema and code generation
├── [component].h        # C++ header file (if needed)
├── [component].cpp      # C++ implementation (if needed)
└── [platform]/          # Platform-specific implementations
    ├── __init__.py      # Platform-specific configuration
    ├── [platform].h     # Platform C++ header
    └── [platform].cpp   # Platform C++ implementation
```

## Metadata

- `DOMAIN`: required in every component's `__init__.py`, set to the component's own name as a plain string
  (e.g. `DOMAIN = "my_component"`). Other code refers to the component through it, e.g.
  `from esphome.components.my_component import DOMAIN`. Keep it in alphabetical order with the other
  metadata constants. CI (`lint_component_domain`) fails without it.
- `DEPENDENCIES`: list of required components.
- `AUTO_LOAD`: components to automatically load. Not a way to put entities under the component's own key;
  see "Entities of a hub" below.
- `CONFLICTS_WITH`: incompatible components.
- `CODEOWNERS`: GitHub usernames responsible for maintenance.
- `MULTI_CONF`: whether multiple instances are allowed.

## Basic pattern

```python
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_KEY, CONF_ID

DOMAIN = "my_component"
CONF_PARAM = "param"  # A constant that does not yet exist in esphome/const.py

my_component_ns = cg.esphome_ns.namespace("my_component")
MyComponent = my_component_ns.class_("MyComponent", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(MyComponent),
        cv.Required(CONF_KEY): cv.string,
        cv.Optional(CONF_PARAM, default=42): cv.int_,
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = await cg.new_component(config)
    cg.add(var.set_key(config[CONF_KEY]))
    cg.add(var.set_param(config[CONF_PARAM]))
```

```cpp
namespace esphome::my_component {

class MyComponent : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_key(const char *key) { this->key_ = StringRef(key); }
  void set_param(int param) { this->param_ = param; }

 protected:
  StringRef key_;
  int param_{0};
};

}  // namespace esphome::my_component
```

When the setter takes the value unchanged, use `cg.add_optional(var.set_blah, config.get(CONF_BLAH))`; it
is not awaited, and it skips only `None`, so `0` and `False` are still set. Required, invariant
dependencies are constructor arguments to `cg.new_Pvariable()`, not setters.

## Entity platforms

**Sensor:**
```python
from esphome.components import sensor

CONFIG_SCHEMA = sensor.sensor_schema(MySensor).extend(
    cv.polling_component_schema("60s")
)


async def to_code(config):
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
```

**Binary sensor:**
```python
from esphome.components import binary_sensor

CONFIG_SCHEMA = binary_sensor.binary_sensor_schema().extend({...})


async def to_code(config):
    var = await binary_sensor.new_binary_sensor(config)
```

**Switch:**
```python
from esphome.components import switch

CONFIG_SCHEMA = switch.switch_schema().extend({...})


async def to_code(config):
    var = await switch.new_switch(config)
```

## Entities of a hub

A new component's entities go in platform files (`sensor.py`, `binary_sensor.py`, ...) that take the hub's
id, never under the hub's own key with their platforms added to `AUTO_LOAD` to make that work. Auto loading
a platform because the C++ uses its type is fine. See
https://developers.esphome.io/architecture/components/#exposing-multiple-entities.
```yaml
# Bad - entities under the hub's key
my_hub:
  connected:
    name: Connected

# Good - the hub, then one platform entry that holds its entities
my_hub:
  id: hub1
binary_sensor:
  - platform: my_hub
    my_hub_id: hub1  # optional with a single hub
    connected:
      name: Connected
```

**Optional child entities of a hub:** bind the config once with `sensor.sub_sensors(config)` (or
`sub_binary_sensors`, `sub_text_sensors`, `sub_buttons`, `sub_switches`, `sub_numbers`, `sub_selects`, `sub_texts` in
their domains), adding `parent=hub` for entities that derive from `Parented<T>`, or else `hub=hub` for the object
that owns the setters. A call creates the entity only when its key is configured, passes it to the setter and
returns it (or `None`); extra arguments such as `min_value` or `options` go on the call. The setter defaults
to `set_<key>_<domain>` on that object (`set_temperature_sensor`, `set_restart_button`), and
`each(*keys)` creates several keys that use it. Pass a setter only when its name differs, `None` when the hub
keeps no pointer, and never build one with `getattr` and an f-string. Numbered groups (`target_1`.., phases)
use `indexed(groups, *keys, prefix=...)`, which calls `hub.set_<prefix>_<key>_<domain>(index, entity)` for
each configured group, index being the group's position in `groups`; with no keys the group itself is the
entity; `config_order=True` creates a group's entities in the order the user wrote them, so a filter can
use a sibling above it. Other loops whose setter also takes an index, such as `set_gate_threshold(x, n)`, stay
as they are.
```python
# my_hub/sensor.py
# The schema adds these with cv.indexed_keys
TARGET_KEYS = cv.numbered_keys("target_{}", 3)


async def to_code(config):
    hub = await cg.get_variable(config[CONF_MY_HUB_ID])
    sensors = sensor.sub_sensors(config, hub=hub)
    await sensors.each(CONF_TEMPERATURE, CONF_HUMIDITY)
    # set_target_x_sensor(0, s) for target_1 and so on
    await sensors.indexed(TARGET_KEYS, CONF_X, CONF_Y, prefix="target")


# my_hub/button.py
async def to_code(config):
    hub = await cg.get_variable(config[CONF_MY_HUB_ID])
    buttons = button.sub_buttons(config, parent=hub)
    await buttons(CONF_RESTART)
    await buttons(CONF_IDENTIFY, hub.set_identify_trigger_button)
```

**Hub forwarding entities need no C++ class:** a button, switch, number, select or text that only calls its hub
uses `button.ApplyButton` (`switch.ApplySwitch`, `number.ApplyNumber`, `select.ApplySelect`, `text.ApplyText`)
in its schema and `apply=` on the `sub_*` call. The body is a call on the hub with `entity` and `state`, `value`
or `index`/`option` in scope; on a switch, number, select or text `publish="before"` or `"after"` publishes the
state, and `publish="on_success"` publishes only when the hub call returns true (a write the device can
refuse). `publish="momentary"` is only for legacy action switches (restart, factory reset): it publishes off
and runs the body only when turned on. Never use it for a new entity; an action is a button. The setter
still defaults to `set_<key>_<domain>`, so pass `None` when the hub keeps no pointer to the entity.
```python
switches = switch.sub_switches(config, parent=hub)
await switches(CONF_BLUETOOTH, None, apply="set_bluetooth(state)", publish="after")
```
Restore an owned or standalone switch in `setup()` with `sw->restore()`, or `restore(default)` to still
drive a state when the restore mode is disabled. A hub that applies its switches' restored states itself
reads `sw->get_initial_write_state()`, which already applies `inverted`.

**A hub that forwards data to its children:** when what each child does with the data is known at build time
(decode a register field, match a key or tag, publish a value), declare a `cg.HubFunction` once in the hub's
`__init__.py` and have each platform add one item per entity, built from codegen expressions. Code generation writes
one function per hub. Pass `define=` and put the hub's `HUB_PUBLISHER(<name>, args...)` (in a public section; it
ends on `public:`) and its call under that `#ifdef`; call the pointer only when it is not null. The children stay
plain entities, with no listener class or list. A child that lost a `Component` base keeps its dump lines through
a second hub function (`"dump"`, a `const char *` tag parameter, no define of its own) that the hub's
`dump_config()` calls inside the value function's `#ifdef` (see `mk2pvrouter`); every child adds to both.
A hub that can exist only once (a top-level component without `MULTI_CONF`, not a platform entry) saves the stored
pointer with `direct=` (see `api`): its header declares `void publish_status(const Regs &status);` in the component's
namespace, `cg.HubFunction(..., define=..., direct=my_ns.publish_status)` generates the body, and the hub calls it
under the `#ifdef`, with no `HUB_PUBLISHER` and no null check. Direct functions may share a define only if each of
them has an item whenever it is set; a function without items is not defined, and the call fails to link.

**Entities that each watch a register field:** when every field is known at build time, use the rule above
(see `bq25186`). Describe each field with `cg.RegisterField(register=..., shift=..., mask=..., on=...)`.
`on` lists the field values a binary sensor reads as on; it defaults to `(1,)`. It is a keyword-only dataclass,
so a platform's table subclasses it with its own fields, such as `key` and `device_class`.
`field.is_on(STATUS)` gives the binary sensor's state. A text sensor names its field from a
`PROGMEM_STRING_TABLE` with `text_sensor.add_table_on_change(...)`, which publishes only when the field changes:
```python
# hub __init__.py
STATUS_PUBLISHER = cg.HubFunction(
    "status",  # esphome__<hub>__status_fn, passed to HUB_PUBLISHER(status, ...)'s setter
    cg.void,
    [(BQ25186StatusRegisters.const_ref(), "status")],
    define="USE_BQ25186_STATUS_PUBLISHER",
)
STATUS = STATUS_PUBLISHER.param("status")


# binary_sensor.py
@dataclass(frozen=True, kw_only=True)
class _StatusBit(cg.RegisterField):
    key: str
    device_class: str = cv.UNDEFINED


_FIELDS = (
    _StatusBit(key="ts", register=REG_STAT0, shift=7),
    _StatusBit(key="charging", register=REG_STAT0, shift=5, mask=0x03, on=(1, 2)),
)

# binary_sensor.py to_code
sensors = binary_sensor.sub_binary_sensors(config)
for field in _FIELDS:
    if (var := await sensors(field.key, None)) is not None:
        STATUS_PUBLISHER.add(hub, parent_ref(var).publish_state(field.is_on(STATUS)))
# ::bs_ts->publish_state(((esphome__arg_status[0] >> 7) & 0x01));
# ::bs_charging->publish_state(((0b0110 >> ((esphome__arg_status[0] >> 5) & 0x03)) & 1));

# text_sensor.py to_code, per configured entity
text_sensor.add_table_on_change(
    STATUS_PUBLISHER, hub, var, STATUS, field, table=STRINGS, first=field.first
)
# static uint8_t esphome__tx__last = 0xFF;
# text_sensor::publish_table_on_change<bq25186::BQ25186StatusStrings, 0x03,
#     bq25186::BQ25186StatusStrings::LAST_INDEX>(::tx, esphome__tx__last, (esphome__arg_status[1] >> 3), 4);
```
The mask and fallback are template arguments, so there is one instantiation per table and mask. When each
child's state is a fixed expression in a dict, `await HUB_FN.publish_children(hub, sub_entities, states)` adds
one `publish_state` per configured child (see `sy6970`).
Store a field description per entity (a struct in a `SlotList` sized by `cg.slot_list`) only when the
field is chosen at run time, as in `sen6x`, where the status bit depends on the variant read in `setup()`.
Never a template per bit or a virtual listener base (a second vptr per entity).

## Other helpers

- **Pins and referenced components:** set them with `await cg.add_pin(var.set_cs_pin, config[CONF_CS_PIN])`
  and `await cg.add_variable(var.set_bus, config[CONF_BUS_ID])`; both skip a `None` value, so pass
  `config.get(KEY)` for an optional key, and return what they created. Use `cg.register_parented` for
  `set_parent`.
- `cg.new_component(config, *ctor_args)` constructs and registers a component with no bus in one call. When the
  component is declared under another key (a light's `CONF_OUTPUT_ID`), pass `id_key=`.
- `uart.new_uart_component(config, *ctor_args)` (and `i2c.new_i2c_component`, `spi.new_spi_component`,
  `modbus.new_modbus_client_component`, `ble_client.new_ble_node_component`) constructs, registers and
  attaches in one call.
- `FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(DOMAIN, baud_rate=9600, framing=uart.Framing.F_8N1)`
  checks the bus's data bits, parity and stop bits together; use `data_bits=`, `parity=` or `stop_bits=` alone
  only when the device leaves the others free.
- A fixed buffer sized from the config is a file-scope static (BSS, not heap):
  `buf = cg.static_buffer(config[CONF_ID], cg.uint8, size)`, named after its owner so `esphome analyze-memory`
  counts it there; pass `buf` to the constructor.
  A buffer that may live in PSRAM takes `psram=True`: PSRAM builds get a zeroed `psram_buffer<T>(size)` allocation
  instead, so pass `buf` once and mark the component failed in `setup()` if it is nullptr. `align=4` emits
  `alignas(4)`, so a word-aligned byte buffer stays `uint8`. `size` may be an expression such as `MyClass.static_("buffer_size")(n)`, which renders
  `ns::MyClass::buffer_size(n)`.
- `cg.static_storage(config[CONF_ID], T, count)` is raw aligned storage for `count` objects as a `std::span<T>`,
  for `StaticFixedVector::init()` when codegen knows the count.
- `display.add_writer(var, config)` sets the lambda.
- `MyEnum.options("on", prefix="MY_ENUM_")` builds an enum dict.
- `button.restart_button_schema(cls)` (and `factory_reset_`, `query_`) are button presets.
- `fv.get_declaring_config(id)` finds a hub's config in final validation.
- Another component's settings come from its own helper, never from its keys in `fv.full_config` or
  `CORE.config`: `logger.serial_hardware_uart()` and `logger.configured_hardware_uart()` in final validation,
  `network.configured_interfaces()` and `debug_scheduler_enabled()` (`esphome.core.config`) in `to_code`. Add one
  to the owner when none exists.

## State during code generation

Use `CORE.data` for component state that needs to persist during configuration generation, namespaced
under the component's `DOMAIN` and held in a `@dataclass`. Avoid module-level mutable globals: they
persist between compilation runs if the host process (e.g. device-builder) doesn't fork/exec, whereas
`CORE.data` is cleared between runs.

```python
from dataclasses import dataclass, field

from esphome.core import core_data_accessor

DOMAIN = "my_component"


@dataclass
class MyComponentData:
    feature_enabled: bool = False
    item_count: int = 0
    items: list[str] = field(default_factory=list)


_get_data = core_data_accessor(DOMAIN, MyComponentData)


def request_feature() -> None:
    _get_data().feature_enabled = True
```

Don't use flat keys such as `CORE.data["my_component_feature"] = True`. Some components use `TypedDict`
instead of a dataclass; both are acceptable.
