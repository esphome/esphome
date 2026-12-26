"""Tests for the script component's config validation."""

from typing import Any
from unittest.mock import AsyncMock, MagicMock, patch

import pytest

from esphome import automation
import esphome.codegen as cg
from esphome.components.const import CONF_ON_STOP
from esphome.components.script import (
    CONF_SCRIPT_STOP,
    SCRIPT_MODES,
    Script,
    ScriptWaitAction,
    default_script_stop_ids,
    script_wait_action_to_code,
    to_code,
)
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_MODE, CONF_PARAMETERS, CONF_THEN
from esphome.core import CORE, ID
from esphome.cpp_generator import MockObj


def _plan(made: list[MagicMock]) -> Any:
    """A plan_automation stand-in whose plans need an Automation; ``made`` collects them."""

    async def plan(args: Any, config: Any) -> Any:
        made.append(MagicMock(direct=False))
        return made[-1]

    return plan


def test_bare_script_stop_defaults_to_enclosing_script() -> None:
    config = [
        {
            CONF_ID: "my_script",
            CONF_THEN: [
                CONF_SCRIPT_STOP,
                {CONF_SCRIPT_STOP: None},
                {CONF_SCRIPT_STOP: {}},
                {CONF_SCRIPT_STOP: "other_script"},
                {CONF_SCRIPT_STOP: {CONF_ID: "other_script"}},
                {"if": {"condition": "x", CONF_THEN: [CONF_SCRIPT_STOP]}},
            ],
            "on_stop": [{CONF_SCRIPT_STOP: None}],
        },
        {CONF_ID: "second", CONF_THEN: [CONF_SCRIPT_STOP]},
    ]

    result = default_script_stop_ids(config)

    assert result[0][CONF_THEN] == [
        {CONF_SCRIPT_STOP: {CONF_ID: "my_script"}},
        {CONF_SCRIPT_STOP: {CONF_ID: "my_script"}},
        {CONF_SCRIPT_STOP: {CONF_ID: "my_script"}},
        {CONF_SCRIPT_STOP: "other_script"},
        {CONF_SCRIPT_STOP: {CONF_ID: "other_script"}},
        {
            "if": {
                "condition": "x",
                CONF_THEN: [{CONF_SCRIPT_STOP: {CONF_ID: "my_script"}}],
            }
        },
    ]
    assert result[0]["on_stop"] == [{CONF_SCRIPT_STOP: {CONF_ID: "my_script"}}]
    assert result[1][CONF_THEN] == [{CONF_SCRIPT_STOP: {CONF_ID: "second"}}]
    # The input is not modified
    assert config[1][CONF_THEN] == [CONF_SCRIPT_STOP]


def test_unchanged_script_config_is_not_copied() -> None:
    then = [{"logger.log": "hello"}]
    config = [{CONF_ID: "my_script", CONF_THEN: then}]

    result = default_script_stop_ids(config)

    assert result[0] is config[0]
    assert result[0][CONF_THEN] is then


def test_script_stop_without_id_outside_script_is_invalid() -> None:
    with pytest.raises(cv.Invalid, match="can only be used inside a script"):
        automation.validate_action(CONF_SCRIPT_STOP)


def test_script_stop_with_id_is_valid() -> None:
    result = automation.validate_action({CONF_SCRIPT_STOP: "my_script"})

    assert result[CONF_SCRIPT_STOP][CONF_ID].id == "my_script"


@pytest.mark.parametrize(
    "value",
    [
        pytest.param("my_script", id="not_a_list_or_mapping"),
        pytest.param({CONF_THEN: [CONF_SCRIPT_STOP]}, id="mapping_without_id"),
        pytest.param(["my_script", {CONF_THEN: [CONF_SCRIPT_STOP]}], id="no_id"),
    ],
)
def test_script_stop_ids_left_alone_without_script_id(value: Any) -> None:
    assert default_script_stop_ids(value) == value


def test_bare_script_stop_in_single_script_mapping() -> None:
    config = {CONF_ID: "my_script", CONF_THEN: [CONF_SCRIPT_STOP]}

    result = default_script_stop_ids(config)

    assert result[CONF_THEN] == [{CONF_SCRIPT_STOP: {CONF_ID: "my_script"}}]


@pytest.mark.asyncio
async def test_on_stop_sets_stop_callback() -> None:
    stop_conf = {CONF_THEN: []}
    config = [
        {
            CONF_ID: ID("my_script", is_declaration=True, type=SCRIPT_MODES["single"]),
            CONF_MODE: "single",
            CONF_PARAMETERS: {},
            CONF_THEN: [],
            CONF_ON_STOP: stop_conf,
        },
        {
            CONF_ID: ID(
                "other_script", is_declaration=True, type=SCRIPT_MODES["single"]
            ),
            CONF_MODE: "single",
            CONF_PARAMETERS: {},
            CONF_THEN: [],
        },
    ]
    with (
        patch("esphome.codegen.add") as add,
        patch("esphome.codegen.add_define") as add_define,
        patch(
            "esphome.automation.build_automation", new_callable=AsyncMock
        ) as build_automation,
        patch(
            "esphome.automation.plan_automation", side_effect=_plan(plans := [])
        ) as plan_automation,
        patch(
            "esphome.automation.build_trigger_callback",
            new_callable=AsyncMock,
            return_value=MockObj("stop_fn"),
        ) as build_trigger_callback,
    ):
        await to_code(config)

    add_define.assert_called_once_with("USE_SCRIPT_ON_STOP")

    assert [c.args for c in plan_automation.await_args_list] == [
        ([], config[0]),
        ([], config[1]),
    ]
    assert [str(plan.build.call_args.args[0]) for plan in plans] == [
        "my_script",
        "other_script",
    ]
    build_automation.assert_not_awaited()
    build_trigger_callback.assert_awaited_once_with([], stop_conf, params=[])
    assert "my_script->set_on_stop(stop_fn)" in [
        str(c.args[0]) for c in add.call_args_list
    ]


@pytest.mark.asyncio
async def test_no_on_stop_define_without_on_stop() -> None:
    config = [
        {
            CONF_ID: ID("my_script", is_declaration=True, type=SCRIPT_MODES["single"]),
            CONF_MODE: "single",
            CONF_PARAMETERS: {},
            CONF_THEN: [],
        }
    ]
    with (
        patch("esphome.codegen.add"),
        patch("esphome.codegen.add_define") as add_define,
        patch("esphome.automation.plan_automation", side_effect=_plan([])),
    ):
        await to_code(config)

    add_define.assert_not_called()


@pytest.mark.asyncio
async def test_script_wait_on_script_declared_elsewhere() -> None:
    """A Script that the script: list did not declare is waited on with its own class."""
    other = cg.esphome_ns.class_("OtherScript", Script)
    other_id = ID("other_script", is_declaration=True, type=other)
    cg.new_Pvariable(other_id)
    action_id = ID("wait_action", is_declaration=True, type=ScriptWaitAction)

    with patch("esphome.codegen.register_component", new_callable=AsyncMock):
        var = await script_wait_action_to_code(
            {CONF_ID: ID("other_script", type=Script)},
            action_id,
            cg.TemplateArguments(),
            [],
        )

    assert str(var) == "wait_action"
    assert "script::ScriptWaitAction<OtherScript>" in CORE.cpp_global_section
