from collections.abc import Awaitable, Callable, Iterator
from contextlib import ExitStack
import sys
from typing import Any

from esphome import codegen as cg, config_validation as cv
from esphome.automation import ApplyAction, register_action
from esphome.components.const import CONF_SCALE
from esphome.config_validation import Schema
from esphome.const import (
    CONF_DEFAULT,
    CONF_GROUP,
    CONF_ID,
    CONF_MAX_VALUE,
    CONF_MIN_VALUE,
    CONF_PATH,
    CONF_STATE,
    CONF_TYPE,
)
from esphome.core import ID, EsphomeError, TimePeriod
from esphome.coroutine import FakeAwaitable
from esphome.cpp_generator import MockObj, call_lambda
from esphome.schema_extractors import EnableSchemaExtraction
from esphome.types import Expression

from ..defines import (
    CONF_DEBUG_OUTLINE,
    CONF_FLEX_ALIGN_CROSS,
    CONF_FLEX_ALIGN_MAIN,
    CONF_FLEX_ALIGN_TRACK,
    CONF_FLEX_FLOW,
    CONF_GRID_COLUMN_ALIGN,
    CONF_GRID_COLUMNS,
    CONF_GRID_ROW_ALIGN,
    CONF_GRID_ROWS,
    CONF_LAYOUT,
    CONF_MAIN,
    CONF_PAD_COLUMN,
    CONF_PAD_ROW,
    CONF_STYLES,
    CONF_WIDGETS,
    CUSTOM_FLAGS,
    FLAG_SETTER_ALIASES,
    LOGGER,
    OBJ_FLAGS,
    PARTS,
    STATES,
    LValidator,
    add_lv_use,
    add_warning,
    get_options,
    get_part_state_selector,
    get_styles_used,
    get_widget_map,
    literal,
    next_debug_outline_color,
)
from ..lv_validation import lv_int
from ..lvcode import (
    LocalVariable,
    add_line_marks,
    lv,
    lv_add,
    lv_assign,
    lv_expr,
    lv_global,
    lv_obj,
    lv_Pvariable,
    lvgl_static,
)
from ..types import LV_STATE, LvCompound, LvType, lv_coord_t, lv_obj_t, lv_obj_t_ptr

EVENT_LAMB = "event_lamb__"


def _build_update_schema(widget_type: "WidgetType") -> Schema:
    # Local import: ..schemas imports WidgetType from this module.
    from ..schemas import base_update_schema

    return base_update_schema(widget_type, widget_type.parts).extend(
        widget_type.modify_schema
    )


def _update_action_schema(
    widget_type: "WidgetType",
) -> Schema | Callable[[Any], Any]:
    # Eager when extracting so build_language_schema.py sees the mapping;
    # lazy otherwise to skip ~200 ms of import-time voluptuous work.
    if EnableSchemaExtraction:
        return _build_update_schema(widget_type)

    cached: Schema | None = None

    def validator(value: Any) -> Any:
        nonlocal cached
        if cached is None:
            cached = _build_update_schema(widget_type)
        return cached(value)

    return validator


class WidgetType:
    """
    Describes a type of Widget, e.g. "bar" or "line"
    """

    def __init__(
        self,
        name: str,
        w_type: LvType,
        parts: tuple,
        schema=None,
        modify_schema=None,
        lv_name=None,
        is_mock: bool = False,
    ):
        """
        :param name: The widget name, e.g. "bar"
        :param w_type: The C type of the widget
        :param parts: What parts this widget supports
        :param schema: The config schema for defining a widget
        :param modify_schema: A schema to update the widget, defaults to the same as the schema
        :param lv_name: The name of the LVGL widget in the LVGL library, if different from the name
        :param is_mock: Whether this widget is a mock widget, i.e. not a real LVGL widget
        """
        self.name = name
        self.lv_name = lv_name or name
        self.w_type = w_type
        self.parts = parts
        if not isinstance(schema, Schema):
            schema = Schema(schema or {})
        self.schema = schema
        if modify_schema is None:
            modify_schema = schema
        if not isinstance(modify_schema, Schema):
            modify_schema = Schema(modify_schema)
        self.modify_schema = modify_schema
        self.mock_obj = MockObj(f"lv_{self.lv_name}", "_")

        # Local import to avoid circular import
        from ..automation import update_to_code
        from ..schemas import WIDGET_TYPES

        if not is_mock:
            if self.name in WIDGET_TYPES:
                raise EsphomeError(f"Duplicate definition of widget type '{self.name}'")
            WIDGET_TYPES[self.name] = self

            register_action(
                f"lvgl.{self.name}.update",
                ApplyAction,
                _update_action_schema(self),
                synchronous=True,
            )(update_to_code)

    @property
    def animated(self):
        return False

    @property
    def required_component(self):
        return None

    def is_compound(self):
        return self.w_type.inherits_from(LvCompound)

    def supports_child_ref(self) -> bool:
        # Override to False for types whose update codegen needs creation-time config,
        # which a ref-resolved widget (built with an empty config) doesn't have.
        return not self.is_compound()

    async def create_to_code(self, config: dict, parent: MockObj) -> "Widget":
        """
        Generate code for a widget creation.
        :param config: The configuration for the widget
        :param parent: The parent to which it should be attached
        """

        creator = await self.obj_creator(parent, config)
        add_lv_use(self.name)
        add_lv_use(*self.get_uses())
        wid = config[CONF_ID]
        add_line_marks(wid)
        if self.is_compound():
            var = cg.new_Pvariable(wid, *await self.get_ctor_args(config))
            lv_add(var.set_obj(creator))
            await self.on_create(var.obj, config)
        else:
            var = lv_Pvariable(lv_obj_t, wid)
            lv_assign(var, creator)
            await self.on_create(var, config)

        w = Widget.create(wid, var, self, config)
        apply_theme_styles(w)
        await set_obj_properties(w, config)
        apply_debug_outline(w)
        await add_widgets(w, config)
        await self.to_code(w, config)
        return w

    async def to_code(self, w: "Widget", config: dict) -> None:
        """
        Generate code for widget properties and actions.
        :param config:
        :return:
        """

    async def update_to_code(self, w: "Widget", config: dict) -> None:
        """
        Update a widget. Defaults to calling to_code when the widget declares
        update options; a widget with an empty modify_schema has nothing
        widget-specific to update because the shared update path already
        applies the common properties. Can be overridden.
        :param w: The widget to update
        :param config: The configuration for the update
        """
        if not self.modify_schema.schema:
            return
        await self.to_code(w, config)

    async def obj_creator(self, parent: MockObj, config: dict):
        """
        Create an instance of the widget type
        :param parent: The parent to which it should be attached
        :param config:  Its configuration
        :return: Generated code as a single text line
        """
        return lv_expr.call(f"{self.lv_name}_create", parent)

    async def on_create(self, var: MockObj, config: dict):
        """
        Called from to_code when the widget is created, to set up any initial properties
        :param var: The variable representing the widget
        :param config: Its configuration
        """

    async def get_ctor_args(self, config: dict) -> list:
        """
        Get extra arguments for a compound widget's constructor. Anything the widget needs
        before it builds its parts belongs here, since a setter would be called too late.
        :param config: Its configuration
        :return:
        """
        return []

    def obj_targets(self, w: "Widget", prop: str) -> list["Widget"]:
        """
        Get the widgets one object property, as opposed to a style, applies to. A widget
        built out of other widgets can point a property at the ones it really concerns, such
        as sending a touch margin to the parts that are actually pressed.
        :param w: The widget being configured
        :param prop: The property name, one of OBJ_PROPERTIES
        :return:
        """
        return [w]

    def part_targets(self, w: "Widget", part: str) -> list[tuple["Widget", str]]:
        """
        Get the widgets a part's styles should be applied to, each paired with the part to
        use on it. A widget built out of other widgets can point a part at those, so that
        styling it works the same as it does for a plain widget.
        :param w: The widget being styled
        :param part: The configured part name
        :return:
        """
        return [(w, part)]

    def child_containers(self, config: dict) -> list[tuple[int, dict]]:
        """
        Get the configs whose ``widgets:`` become children of this widget, each paired with
        the number of LVGL objects the widget creates between itself and those children.
        :param config: Its configuration
        :return:
        """
        return [(0, config)]

    def internal_depth(self, config: dict) -> int:
        """
        Get the number of levels of LVGL objects the widget creates below itself, apart from
        its configured children, such as the label inside a textarea.
        :param config: Its configuration
        :return:
        """
        return 0

    def get_uses(self) -> tuple:
        """
        Get a list of other widgets used by this one
        :return:
        """
        return ()

    async def get_max(self, config: dict):
        return sys.maxsize

    async def get_min(self, config: dict):
        return -sys.maxsize

    def get_step(self, config: dict):
        return 1

    def get_scale(self, config: dict):
        return 1.0

    def validate(self, value):
        """
        Provides an opportunity for custom validation for a given widget type
        :param value:
        :return:
        """
        return value

    def final_validate(self, widget, update_config, widget_config, path):
        """
        Allow final validation for a given widget type update action
        :param widget: A widget
        :param update_config: The configuration for the update action
        :param widget_config: The configuration for the widget itself
        :param path: The path to the widget, for error reporting
        """


def apply_theme_styles(w: "Widget") -> None:
    """Apply the current theme's styles for this widget's type"""
    from ..styles import get_widget_theme_styles

    for style, part, state in get_widget_theme_styles(w.type.name):
        for target, target_part in w.type.part_targets(w, part):
            target.add_style(style, get_part_state_selector(target_part, state))


def apply_debug_outline(w: "Widget") -> None:
    """
    When `debug_outline` is set, outline this widget in the next palette colour.
    An outline is drawn outside the widget's own box, so it doesn't take up layout
    space and doesn't touch the widget's own `border_*` style, unlike a border.
    """
    if not get_options().get(CONF_DEBUG_OUTLINE):
        return
    r, g, b = next_debug_outline_color()
    w.set_style("outline_width", 1)
    w.set_style("outline_pad", 0)
    w.set_style("outline_color", f"lv_color_make({r}, {g}, {b})")
    w.set_style("outline_opa", "LV_OPA_COVER")


class Widget:
    """
    Represents a Widget.
    This class has a lot of methods. Adding any more runs foul of lint checks ("too many public methods").
    """

    def __init__(
        self, var: MockObj | ID, wtype: WidgetType, config: dict | None = None
    ) -> None:
        self.var = var
        self.type = wtype
        self.config = config
        self.scale = 1.0
        self.range_from = -sys.maxsize
        self.range_to = sys.maxsize
        if wtype.is_compound():
            self.obj = MockObj(f"{self.var}->obj")
        else:
            self.obj = var
        self.outer = None
        self.move_to_foreground = False
        # True if resolved via a widget-child-ref (`{parent:, path:}`) rather than a
        # declared id -- see `_resolve_widget_ref` below.
        self.from_ref = False
        # Properties for linear equations
        self.slope = None
        self.y_int = None
        self.parent = None

    @staticmethod
    def create(
        name: ID | str, var: MockObj, wtype: WidgetType, config: dict | None = None
    ) -> "Widget":
        w = Widget(var, wtype, config)
        get_widget_map()[name] = w
        return w

    def set_state(self, state: MockObj, value: bool | Expression) -> None:
        lv_add(lvgl_static.lv_obj_set_state_value(self.obj, state, value))

    def has_state(self, state: MockObj) -> MockObj:
        return lv_expr.obj_has_state(self.obj, state)

    def is_pressed(self) -> MockObj:
        return self.has_state(LV_STATE.PRESSED)

    def is_checked(self) -> MockObj:
        return self.has_state(LV_STATE.CHECKED)

    def set_flag(self, flag: str, value: bool | Expression) -> None:
        """
        Set or clear an object flag, given as the lower case name without the LV_OBJ_FLAG_ prefix
        """
        flag = FLAG_SETTER_ALIASES.get(flag, flag)
        if flag in CUSTOM_FLAGS:
            lv_add(
                lvgl_static.lv_obj_set_custom_flag(
                    self.obj, literal(f"LV_OBJ_FLAG_{flag.upper()}"), value
                )
            )
        else:
            lv_obj.call(f"set_{flag}", self.obj, value)

    def add_style(self, style_id: ID, state: MockObj | str = LV_STATE.DEFAULT) -> None:
        lv_obj.add_style(self.obj, MockObj(style_id), literal(state))

    async def set_property(
        self,
        prop: str,
        value: Any,
        animated: bool | None = None,
        lv_name: str | None = None,
        processor: LValidator | Callable[[Any], Awaitable[Any]] | None = None,
    ) -> None:
        """
        Set a property of the widget.
        :param prop:  The property name
        :param value:  The value
        :param animated:  If the change should be animated
        :param lv_name:  The base type of the widget e.g. "obj"
        """

        from ..schemas import ALL_STYLES, remap_property

        if isinstance(value, dict):
            value = value.get(prop)
            if value is None:
                return
            if not processor and isinstance(ALL_STYLES.get(prop), LValidator):
                processor = ALL_STYLES[prop]
            if isinstance(processor, LValidator):
                processor = processor.process
            if processor:
                value = await processor(value)
        elif value is None:
            return
        prop = remap_property(prop)
        if isinstance(value, TimePeriod):
            value = value.total_milliseconds
        elif isinstance(value, str):
            value = literal(value)
        elif isinstance(value, ID):
            value = MockObj(value)
        lv_name = lv_name or self.type.lv_name
        if animated is None or self.type.animated is not True:
            lv.call(f"{lv_name}_set_{prop}", self.obj, value)
        else:
            lv.call(
                f"{lv_name}_set_{prop}",
                self.obj,
                value,
                literal("LV_ANIM_ON" if animated else "LV_ANIM_OFF"),
            )

    def get_property(self, prop: str, ltype: str | None = None) -> cg.RawExpression:
        ltype = ltype or self.__type_base()
        return cg.RawExpression(f"lv_{ltype}_get_{prop}({self.obj})")

    def set_style(
        self, prop: str, value: Any, state: MockObj | str = LV_STATE.DEFAULT
    ) -> None:
        if value is None:
            return
        get_styles_used().add(prop)
        if isinstance(value, str):
            value = literal(value)
        lv.call(f"obj_set_style_{prop}", self.obj, value, state)

    def __type_base(self) -> str:
        wtype = self.type.w_type
        base = str(wtype)
        if base.startswith("Lv"):
            return f"{wtype}".removeprefix("Lv").removesuffix("Type").lower()
        return f"{wtype}".removeprefix("lv_").removesuffix("_t")

    def __str__(self) -> str:
        return f"({self.var}, {self.type})"

    def get_args(self) -> list[tuple[MockObj, str]]:
        if isinstance(self.type.w_type, LvType):
            return self.type.w_type.args.copy()
        return [(lv_obj_t_ptr, "obj")]

    def get_value(self) -> Expression:
        if isinstance(self.type.w_type, LvType):
            result = self.type.w_type.value(self)
            if isinstance(result, list):
                return result[0]
            return result
        return self.obj

    def get_values(self) -> list[Expression]:
        if isinstance(self.type.w_type, LvType):
            result = self.type.w_type.value(self)
            if isinstance(result, list):
                return result
            return [result]
        return [self.obj]

    def get_number_value(self) -> Expression:
        value = self.type.mock_obj.get_value(self.obj)
        if self.scale == 1.0:
            return value
        return value / float(self.scale)

    def is_selected(self) -> MockObj | None:
        """
        Overridable property to determine if the widget is selected. Will be None except
        for matrix buttons
        :return:
        """
        return

    def get_scale(self) -> float:
        return self.type.get_scale(self.config)


class LvScrActType(WidgetType):
    """
    A "widget" representing the active screen.
    """

    def __init__(self):
        super().__init__("lv_screen_active()", lv_obj_t, (), is_mock=True)

    async def to_code(self, w, config: dict):
        pass


def get_screen_active(lv_comp: MockObj) -> Widget:
    return Widget(lv_comp.get_screen_active(), LvScrActType(), {})


def get_widget_generator(wid):
    """
    Used to wait for a widget during code generation.
    :param wid:
    :return:
    """
    widget_map = get_widget_map()
    while True:
        if obj := widget_map.get(wid):
            return obj
        yield


async def get_widget_(wid):
    if obj := get_widget_map().get(wid):
        return obj
    return await FakeAwaitable(get_widget_generator(wid))


async def _resolve_widget_ref(ref) -> Widget:
    """
    Resolve one entry of an update action's (already-validated) `id:` list: either a
    plain declared id (the usual case, handled via `get_widget_`), or a widget-child-ref
    -- `{parent:, path:}` (validated in `schemas.py::_update_id_item_schema`) -- built by walking
    `lv_obj_get_child()` from the (always-resolvable, since it's a declared id itself)
    parent widget, no new registry or ordering concerns needed.
    """
    from ..schemas import (
        _REF_WIDGET_TYPE_KEY,
        CONF_PARENT,
        WIDGET_TYPES,
        is_widget_child_ref,
    )

    if not is_widget_child_ref(ref):
        return await get_widget_(ref)

    container = await get_widget_(ref[CONF_PARENT])
    indices = [await lv_int.process(element) for element in ref[CONF_PATH]]
    path = ", ".join(str(index) for index in indices)
    expr = cg.RawExpression(
        f"lvgl::lv_obj_get_child_by_path({container.obj}, {{{path}}})"
    )
    w = Widget(expr, WIDGET_TYPES[ref[_REF_WIDGET_TYPE_KEY]], {})
    w.from_ref = True
    return w


async def get_widgets(config: dict | list, id: str = CONF_ID) -> list[Widget]:
    if not config:
        return []
    if not isinstance(config, list):
        config = [config]
    return [await _resolve_widget_ref(c[id]) for c in config if id in c]


def collect_props(config):
    """
    Collect all properties from a configuration
    :param config:
    :return:
    """

    from ..schemas import ALL_STYLES

    props = {}
    for prop in [*ALL_STYLES, *OBJ_FLAGS, CONF_STYLES, CONF_GROUP]:
        if prop in config:
            if prop == CONF_SCALE:
                props[CONF_SCALE + "_x"] = config[prop]
                props[CONF_SCALE + "_y"] = config[prop]
            else:
                props[prop] = config[prop]
    return props


def collect_states(config):
    """
    Collect prperties for each state of a widget
    :param config:
    :return:
    """
    states = {CONF_DEFAULT: collect_props(config)}
    for state in STATES:
        if state in config:
            states[state] = collect_props(config[state])
    return states


def misplaced_obj_properties(
    config: dict, include_top: bool = False
) -> Iterator[tuple[str, str]]:
    """
    Find object properties set where LVGL has no way to apply them. They belong to a widget
    as a whole, taking neither a part nor a state, so anywhere else they are quietly dropped.
    :param config: A widget, style or theme configuration
    :param include_top: Also report the top level, as for a style, which never holds them
    :return: Each place one was found, as a part/state path ("" for the top level), paired
        with the property name
    """
    from ..schemas import OBJ_PROPERTIES

    def scan(sub: Any, where: str) -> Iterator[tuple[str, str]]:
        if isinstance(sub, dict):
            for prop in sorted(OBJ_PROPERTIES.intersection(sub)):
                yield where, prop

    if include_top:
        yield from scan(config, "")
    for state in STATES:
        if state in config:
            yield from scan(config[state], state)
    for part in PARTS:
        if part not in config:
            continue
        yield from scan(config[part], part)
        for state in STATES:
            if state in config[part]:
                yield from scan(config[part][state], f"{part}/{state}")


def collect_parts(config):
    """
    Collect properties and states for all widget parts
    :param config:
    :return:
    """
    parts = {CONF_MAIN: collect_states(config)}
    for part in PARTS:
        if part in config:
            parts[part] = collect_states(config[part])
    return parts


def _size_to_str(value):
    if isinstance(value, float):
        return f"lv_pct({int(value * 100)})"
    return str(value)


def _grid_descriptor_array(name: str, specs) -> MockObj:
    """Generate a file-scope ``static const`` grid row/column descriptor array
    and return a reference to it."""
    values = ",".join(_size_to_str(x) for x in specs)
    initializer = "{" + values + ", LV_GRID_TEMPLATE_LAST}"
    arr_id = ID(name, is_declaration=True, type=lv_coord_t)
    return cg.static_const_array(arr_id, cg.RawExpression(initializer))


def _set_layout_options(w: Widget, layout: dict, base_name: str | None) -> None:
    """Apply the layout options present in ``layout`` to ``w``.

    Only options actually present are applied, so this works both for widget
    creation (where every option is supplied) and for update actions (where the
    layout ``type`` and grid structure are fixed and only the style options are
    changed). ``base_name`` names the generated grid descriptor arrays and is
    only required at creation, when ``grid_rows``/``grid_columns`` are present.
    """
    if (pad_row := layout.get(CONF_PAD_ROW)) is not None:
        w.set_style(CONF_PAD_ROW, pad_row)
    if (pad_column := layout.get(CONF_PAD_COLUMN)) is not None:
        w.set_style(CONF_PAD_COLUMN, pad_column)
    if (rows := layout.get(CONF_GRID_ROWS)) is not None:
        w.set_style(
            "grid_row_dsc_array", _grid_descriptor_array(f"{base_name}_row_dsc", rows)
        )
    if (columns := layout.get(CONF_GRID_COLUMNS)) is not None:
        w.set_style(
            "grid_column_dsc_array",
            _grid_descriptor_array(f"{base_name}_column_dsc", columns),
        )
    if (align := layout.get(CONF_GRID_COLUMN_ALIGN)) is not None:
        w.set_style(CONF_GRID_COLUMN_ALIGN, literal(align))
    if (align := layout.get(CONF_GRID_ROW_ALIGN)) is not None:
        w.set_style(CONF_GRID_ROW_ALIGN, literal(align))
    if (flow := layout.get(CONF_FLEX_FLOW)) is not None:
        lv_obj.set_flex_flow(w.obj, literal(flow))
    if (main := layout.get(CONF_FLEX_ALIGN_MAIN)) is not None:
        w.set_style("flex_main_place", literal(main))
    if (cross := layout.get(CONF_FLEX_ALIGN_CROSS)) is not None:
        # Stretch is implemented at creation time by sizing the children; at
        # runtime we can only fall back to centering.
        if cross == "LV_FLEX_ALIGN_STRETCH":
            LOGGER.warning(
                "Flex cross alignment 'stretch' is not supported at runtime; using 'center' instead"
            )
            cross = "LV_FLEX_ALIGN_CENTER"
        w.set_style("flex_cross_place", literal(cross))
    if (track := layout.get(CONF_FLEX_ALIGN_TRACK)) is not None:
        w.set_style("flex_track_place", literal(track))


def _widget_name(w: Widget) -> str:
    """The id a widget was given, for naming it in a warning."""
    if isinstance(w.config, dict) and (wid := w.config.get(CONF_ID)) is not None:
        return str(wid)
    return str(w.var)


async def set_obj_properties(w: Widget, config):
    """Generate a list of C++ statements to apply properties to an lv_obj_t"""

    from ..schemas import ALL_STYLES, OBJ_PROPERTIES, remap_property

    if layout := config.get(CONF_LAYOUT):
        # The layout `type` (and the grid row/column structure) is only present
        # when a widget is created; update actions only change the layout style
        # options, leaving the type and grid structure unchanged.
        layout_type = layout.get(CONF_TYPE)
        if layout_type is not None:
            add_lv_use(layout_type)
            lv_obj.set_layout(w.obj, literal(f"LV_LAYOUT_{layout_type.upper()}"))
            # The widget's own id gives the grid descriptor arrays stable names.
            base_name = str(config[CONF_ID])
        else:
            base_name = None
        _set_layout_options(w, layout, base_name)
    for where, prop in misplaced_obj_properties(config):
        add_warning(
            f"'{prop}' applies to a widget as a whole, not to one part or state of it, so "
            f"setting it under '{where}' of widget '{_widget_name(w)}' has no effect. Set it "
            f"on the widget itself instead."
        )
    parts = collect_parts(config)
    for part, states in parts.items():
        targets = w.type.part_targets(w, part)
        for state, props in states.items():
            style_ids = props.get(CONF_STYLES, ())
            # Each value is worked out once and then given to every target. A widget built
            # out of others has one target per part, and a lambda is written out in full
            # wherever it appears, so with more than one target it goes into a variable
            # rather than being repeated. The blocks holding those variables stay open
            # until every target has been dealt with.
            with ExitStack() as stack:
                values = []
                for prop, value in {
                    k: v for k, v in props.items() if k in ALL_STYLES
                }.items():
                    validator = ALL_STYLES[prop]
                    if isinstance(validator, LValidator):
                        is_lambda = isinstance(value, cv.Lambda)
                        value = await validator.process(value)
                        if is_lambda and len(targets) > 1:
                            value = stack.enter_context(
                                LocalVariable(prop, validator.rtype, value, modifier="")
                            )
                    values.append((remap_property(prop), value))
                for target, target_part in targets:
                    lv_state = get_part_state_selector(target_part, state)
                    for style_id in style_ids:
                        target.add_style(style_id, lv_state)
                    for prop_r, value in values:
                        target.set_style(prop_r, value, lv_state)
    if group := config.get(CONF_GROUP):
        group = await lv_global(group)
        lv.group_add_obj(group, w.obj)
    props = parts[CONF_MAIN][CONF_DEFAULT]
    for flag, value in props.items():
        if flag not in OBJ_FLAGS:
            continue
        if isinstance(value, cv.Lambda):
            value = call_lambda(
                await cg.process_lambda(value, [], capture="=", return_type=cg.bool_)
            )
        w.set_flag(flag, value)

    for key, value in config.get(CONF_STATE, {}).items():
        if isinstance(value, cv.Lambda):
            value = call_lambda(
                await cg.process_lambda(value, [], capture="=", return_type=cg.bool_)
            )
        state = getattr(LV_STATE, key.upper())
        w.set_state(state, value)

    for property in OBJ_PROPERTIES:
        for target in w.type.obj_targets(w, property):
            await target.set_property(property, config, lv_name="obj")


async def add_widgets(parent: Widget, config: dict):
    """
    Add all widgets to an object
    :param parent: The enclosing obj
    :param config: The configuration
    :return:
    """
    for w in config.get(CONF_WIDGETS, ()):
        w_type, w_cnfig = next(iter(w.items()))
        await widget_to_code(w_cnfig, w_type, parent.obj)


def _widgets_depth(container: dict) -> int:
    from ..schemas import WIDGET_TYPES

    deepest = 0
    for entry in container.get(CONF_WIDGETS, ()):
        w_type, w_config = next(iter(entry.items()))
        spec = w_type if isinstance(w_type, WidgetType) else WIDGET_TYPES[w_type]
        deepest = max(deepest, widget_depth(spec, w_config))
    return deepest


def widget_depth(spec: WidgetType, config: dict) -> int:
    """Return the number of LVGL objects on the longest path down from a widget, itself included."""
    return 1 + max(
        spec.internal_depth(config),
        *(
            extra + _widgets_depth(container)
            for extra, container in spec.child_containers(config)
        ),
    )


async def widget_to_code(w_cnfig, w_type: WidgetType | str, parent) -> Widget:
    """
    Converts a Widget definition to C code.
    :param w_cnfig: The widget configuration
    :param w_type:  The Widget type
    :param parent: The parent to which the widget should be added
    :return:
    """

    from ..schemas import WIDGET_TYPES

    spec: WidgetType = (
        w_type if isinstance(w_type, WidgetType) else WIDGET_TYPES[w_type]
    )
    return await spec.create_to_code(w_cnfig, parent)


class NumberType(WidgetType):
    async def get_max(self, config: dict):
        return await lv_int.process(config.get(CONF_MAX_VALUE, 100))

    async def get_min(self, config: dict):
        return await lv_int.process(config.get(CONF_MIN_VALUE, 0))
