"""Integration test for the Duco component against a model of the ventilation box.

Every entity reads its value from the box, a select or number change reaches the box, the clock
is sent and discovery reports the nodes. The CO2 answer holds an 0xAA byte and the status answer an
escaped AA 55, so the byte stuffing is exercised too. Most entities do not poll: their values come
from one burst of requests at boot, more than the hub could once keep open.
"""

from __future__ import annotations

import asyncio

from aioesphomeapi import (
    EntityCategory,
    EntityState,
    NumberInfo,
    SelectInfo,
    SensorInfo,
    TextSensorInfo,
)
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

EXPECTED_SENSORS = {
    "co2": 682.0,
    "temperature": 21.5,
    "humidity": 54.32,
    "filter_remaining": 120.0,
    "flow_level": 45.0,
    "flow_level_node_2": 70.0,
    "flow_level_node_3": 0.0,
    "flow_level_request_node_2": 10.0,
    "flow_level_request_node_3": 20.0,
    "time_remaining": 21930.0,
    "time_remaining_node_2": 600.0,
    "time_remaining_node_3": 0.0,
    "time_remaining_node_4": 3600.0,
    "bypass": 50.0,
    "temperature_oda": -3.5,
    "temperature_sup": 19.5,
    "temperature_eta": 22.0,
    "temperature_eha": 8.0,
}


@pytest.mark.asyncio
async def test_uart_mock_duco(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test Duco entity reads and mode, comfort temperature and setpoint writes."""
    waiter = LineWaiter()
    states: dict[int, EntityState] = {}

    async def wait_for(condition, what: str) -> None:
        try:
            async with asyncio.timeout(10.0):
                while not condition():
                    await asyncio.sleep(0.05)
        except TimeoutError:
            pytest.fail(f"Timeout waiting for {what}; states: {states}")

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()
        sensors = {
            key: require_entity(entities, key, SensorInfo, exact=True)
            for key in EXPECTED_SENSORS
        }
        mode = require_entity(entities, "mode", SelectInfo, exact=True)
        mode_2 = require_entity(entities, "mode_node_2", SelectInfo, exact=True)
        mode_3 = require_entity(entities, "mode_node_3", SelectInfo, exact=True)
        mode_4 = require_entity(entities, "mode_node_4", SelectInfo, exact=True)

        bypass_control = require_entity(
            entities, "bypass_control", SelectInfo, exact=True
        )
        adaptive_bypass = require_entity(
            entities, "adaptive_bypass_control", SelectInfo, exact=True
        )
        assert bypass_control.entity_category == EntityCategory.CONFIG
        assert adaptive_bypass.entity_category == EntityCategory.CONFIG
        comfort = require_entity(entities, "comfort_temperature", NumberInfo)
        comfort_zone_1 = require_entity(
            entities, "comfort_temperature_zone_1", NumberInfo
        )
        comfort_zone_2 = require_entity(
            entities, "comfort_temperature_zone_2", NumberInfo
        )
        co2_setpoint = require_entity(entities, "co2_setpoint", NumberInfo)
        rh_setpoint = require_entity(entities, "rh_setpoint", NumberInfo)

        assert co2_setpoint.entity_category == EntityCategory.CONFIG
        assert rh_setpoint.entity_category == EntityCategory.CONFIG

        serial = require_entity(entities, "serial_number", TextSensorInfo, exact=True)
        node_serial = require_entity(entities, "serial_number_node_2", TextSensorInfo)
        invalid_serial = require_entity(
            entities, "invalid_serial_number", TextSensorInfo
        )
        version = require_entity(entities, "version", TextSensorInfo)
        node_error = require_entity(entities, "node_error", TextSensorInfo)
        node_no_error = require_entity(entities, "node_without_errors", TextSensorInfo)
        zero_errors = require_entity(entities, "node_zero_errors", TextSensorInfo)
        short_errors = require_entity(entities, "node_short_errors", TextSensorInfo)
        many_errors = require_entity(entities, "node_many_errors", TextSensorInfo)
        uptime = require_entity(entities, "uptime", TextSensorInfo)
        node_type = require_entity(entities, "node_type", TextSensorInfo)
        node_network_type = require_entity(
            entities, "node_network_type", TextSensorInfo
        )

        client.subscribe_states(lambda state: states.__setitem__(state.key, state))

        def state_of(entity):
            state = states.get(entity.key)
            return None if state is None or state.missing_state else state.state

        for key, expected in EXPECTED_SENSORS.items():
            await wait_for(
                lambda e=sensors[key], v=expected: state_of(e) == pytest.approx(v),
                key,
            )
        await wait_for(lambda: state_of(mode) == "MAN1", "mode")
        await wait_for(lambda: state_of(bypass_control) == "AUTO", "bypass control")
        await wait_for(lambda: state_of(adaptive_bypass) == "ON", "adaptive bypass")
        await wait_for(lambda: state_of(mode_2) == "MAN2", "node 2 mode")
        await wait_for(lambda: state_of(mode_3) == "MAN3", "node 3 mode")
        await wait_for(lambda: state_of(mode_4) == "AUTO", "node 4 mode")
        await wait_for(lambda: state_of(comfort) == pytest.approx(21.0), "comfort")
        await wait_for(
            lambda: state_of(comfort_zone_1) == pytest.approx(21.1), "zone 1 comfort"
        )
        await wait_for(
            lambda: state_of(comfort_zone_2) == pytest.approx(21.2), "zone 2 comfort"
        )
        for entity, value in ((co2_setpoint, 800), (rh_setpoint, 70)):
            await wait_for(
                lambda e=entity, v=value: state_of(e) == pytest.approx(v),
                f"{entity.object_id} {value}",
            )
        await wait_for(lambda: state_of(serial) == "SN1234", "serial number")
        await wait_for(lambda: state_of(node_serial) == "SN2234", "node serial number")
        await wait_for(lambda: state_of(version) == "1.2.3.4", "version")
        await wait_for(
            lambda: (
                state_of(node_error)
                == "E31.19.01  Filters need replacement.\nE99.99.99  Unknown DUCO error\n"
            ),
            "node error",
        )
        await wait_for(lambda: state_of(node_no_error) == "No errors", "no errors")
        await wait_for(lambda: state_of(zero_errors) == "No errors", "zero errors")
        # four descriptions do not fit the 255 character state, so only the codes are listed
        await wait_for(
            lambda: (
                state_of(many_errors) == "E03.01.04\nE04.01.04\nE06.01.04\nE16.01.04\n"
            ),
            "many errors",
        )
        await wait_for(lambda: state_of(uptime) == "1d 12h 30m", "uptime")
        await wait_for(lambda: state_of(node_type) == "BSRH", "node type")
        await wait_for(
            lambda: state_of(node_network_type) == "Virtual", "node network type"
        )
        assert state_of(invalid_serial) is None
        assert state_of(short_errors) is None
        await waiter.wait_for("Time set to")

        for entity, value, node, item in (
            (co2_setpoint, 900, 3, 3),
            (rh_setpoint, 75, 2, 4),
        ):
            client.number_command(entity.key, value)
            await waiter.wait_for(
                f"Setpoint write node {node} item {item} value {value}"
            )
            await wait_for(
                lambda e=entity, v=value: state_of(e) == pytest.approx(v),
                f"new {entity.object_id} {value}",
            )

        client.select_command(mode.key, "CNT2")
        await waiter.wait_for("Mode address 1 set to 09")
        await wait_for(lambda: state_of(mode) == "CNT2", "new mode")
        client.select_command(mode_2.key, "AUTO")
        await waiter.wait_for("Mode address 2 set to 00")
        await wait_for(lambda: state_of(mode_2) == "AUTO", "new node 2 mode")
        client.select_command(mode_3.key, "MAN1x2")
        await waiter.wait_for("Mode address 3 set to 84")
        await wait_for(lambda: state_of(mode_3) == "MAN1x2", "new node 3 mode")
        client.select_command(mode_4.key, "MAN2")
        await waiter.wait_for("Mode address 4 set to 05")
        await wait_for(lambda: state_of(mode_4) == "MAN2", "new node 4 mode")
        assert state_of(mode) == "CNT2"
        assert state_of(mode_2) == "AUTO"
        assert state_of(mode_3) == "MAN1x2"

        for option, code in (("OPEN", "02"), ("CLOSED", "01"), ("AUTO", "00")):
            read_count = waiter.count("Bypass read parameter 10")
            client.select_command(bypass_control.key, option)
            await waiter.wait_for(f"Bypass set to {code}")
            await waiter.wait_count("Bypass read parameter 10", read_count + 1)
            await wait_for(
                lambda expected=option: state_of(bypass_control) == expected, option
            )
            # Both injected polls must be suppressed; only the delayed readback is sent.
            assert waiter.count("Bypass read parameter 10") == read_count + 1
            if option == "AUTO":
                await waiter.wait_for("Parameter 10 write response timed out")

        for option, code in (("OFF", "00"), ("ON", "01")):
            read_count = waiter.count("Bypass read parameter 11")
            client.select_command(adaptive_bypass.key, option)
            await waiter.wait_for(f"Adaptive bypass set to {code}")
            await waiter.wait_count("Bypass read parameter 11", read_count + 1)
            await wait_for(
                lambda expected=option: state_of(adaptive_bypass) == expected, option
            )

        read_count = waiter.count("Bypass read parameter 10")
        scheduled = waiter.expect("Parameter 10 write response id")
        client.select_command(bypass_control.key, "OPEN")
        await waiter.wait(scheduled)
        client.select_command(bypass_control.key, "CLOSED")
        await waiter.wait_count("Bypass read parameter 10", read_count + 1)
        await wait_for(lambda: state_of(bypass_control) == "CLOSED", "latest bypass")
        await asyncio.sleep(0.3)
        assert waiter.count("Bypass read parameter 10") == read_count + 1

        client.number_command(comfort.key, 22.3)
        await waiter.wait_for("Comfort set to 223")
        await wait_for(lambda: state_of(comfort) == pytest.approx(22.3), "new comfort")

        client.number_command(comfort_zone_1.key, 23.1)
        await waiter.wait_for("Comfort address 13 set to 231")
        await wait_for(
            lambda: state_of(comfort_zone_1) == pytest.approx(23.1),
            "new zone 1 comfort",
        )
        assert state_of(comfort_zone_2) == pytest.approx(21.2)

        client.number_command(comfort_zone_2.key, 24.2)
        await waiter.wait_for("Comfort address 14 set to 242")
        await wait_for(
            lambda: state_of(comfort_zone_2) == pytest.approx(24.2),
            "new zone 2 comfort",
        )
        assert state_of(comfort_zone_1) == pytest.approx(23.1)
        assert state_of(comfort) == pytest.approx(22.3)

        await waiter.wait_for_each(
            "Found node 1: type 17", "Found node 3: type 12", timeout=40.0
        )
