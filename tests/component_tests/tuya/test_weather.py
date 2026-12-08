"""Tests for the Tuya weather service configuration validation."""

import pytest

from esphome import config_validation as cv
from esphome.components import script  # noqa: F401  registers script.execute
from esphome.components.tuya import (
    CONF_ON_WEATHER_REQUEST,
    CONF_WEATHER,
    CONFIG_SCHEMA,
    SEND_WEATHER_SCHEMA,
    WEATHER_LABELS,
    weather_takes_sensor,
    weather_values,
)
from esphome.const import CONF_UPDATE_INTERVAL


def test_weather_labels_map_to_distinct_tuya_keys() -> None:
    assert WEATHER_LABELS["temperature"] == "w.temp"
    assert WEATHER_LABELS["pm2_5"] == "w.pm25"
    assert WEATHER_LABELS["city"] == "c.city"
    assert len(set(WEATHER_LABELS.values())) == len(WEATHER_LABELS)


def test_weather_label_types() -> None:
    assert weather_takes_sensor("humidity")
    assert weather_takes_sensor("wind_speed")
    assert not weather_takes_sensor("condition_code")


def test_weather_sources() -> None:
    config = CONFIG_SCHEMA(
        {CONF_WEATHER: {"temperature": "temp_id", "condition_code": "condition_id"}}
    )

    weather = config[CONF_WEATHER]
    assert weather["temperature"].id == "temp_id"
    assert weather["condition_code"].id == "condition_id"
    assert weather[CONF_UPDATE_INTERVAL].total_milliseconds == 30 * 60 * 1000
    assert [(label, key) for label, key, _ in weather_values(weather)] == [
        ("temperature", "w.temp"),
        ("condition_code", "w.conditionNum"),
    ]


def test_weather_update_interval_never() -> None:
    config = CONFIG_SCHEMA(
        {CONF_WEATHER: {"temperature": "temp_id", CONF_UPDATE_INTERVAL: "never"}}
    )

    interval = config[CONF_WEATHER][CONF_UPDATE_INTERVAL].total_milliseconds
    assert interval == cv.SCHEDULER_DONT_RUN


def test_weather_unknown_key() -> None:
    with pytest.raises(cv.Invalid, match="extra keys not allowed"):
        CONFIG_SCHEMA({CONF_WEATHER: {"rain": "rain_id"}})


def test_weather_tuya_key_is_not_a_label() -> None:
    with pytest.raises(cv.Invalid, match="extra keys not allowed"):
        CONFIG_SCHEMA({CONF_WEATHER: {"w.temp": "temp_id"}})


def test_weather_needs_a_source() -> None:
    with pytest.raises(cv.Invalid, match="needs at least one entity id"):
        CONFIG_SCHEMA({CONF_WEATHER: {CONF_UPDATE_INTERVAL: "30min"}})


def test_weather_request_automation_alone() -> None:
    config = CONFIG_SCHEMA({CONF_WEATHER: {CONF_ON_WEATHER_REQUEST: {"then": []}}})

    assert len(config[CONF_WEATHER][CONF_ON_WEATHER_REQUEST]) == 1


def test_weather_update_interval_minimum() -> None:
    with pytest.raises(cv.Invalid, match="at least 1min"):
        CONFIG_SCHEMA(
            {CONF_WEATHER: {"temperature": "temp_id", CONF_UPDATE_INTERVAL: "30s"}}
        )


def test_send_weather() -> None:
    config = SEND_WEATHER_SCHEMA({"temperature": 21, "wind_direction": "NE"})

    assert weather_values(config) == [
        ("temperature", "w.temp", 21),
        ("wind_direction", "w.windDir", "NE"),
    ]


def test_send_weather_forecast() -> None:
    config = SEND_WEATHER_SCHEMA(
        {"forecast": [{"day": 1, "temperature_low": 3}, {"day": 2, "sunrise": "6:10"}]}
    )

    assert weather_values(config) == [
        ("temperature_low", "w.tlow.1", 3),
        ("sunrise", "w.sunrise.2", "6:10"),
    ]


def test_send_weather_on_error() -> None:
    config = SEND_WEATHER_SCHEMA({"temperature": 21, "on_error": [{"delay": "1s"}]})

    assert "on_error" in config


def test_send_weather_string_for_int_key() -> None:
    with pytest.raises(cv.Invalid):
        SEND_WEATHER_SCHEMA({"temperature": "warm"})


def test_send_weather_needs_a_key() -> None:
    with pytest.raises(cv.Invalid, match="needs at least one value"):
        SEND_WEATHER_SCHEMA({})


def test_weather_request_rejects_deferring_actions() -> None:
    with pytest.raises(cv.Invalid, match="Deferring actions"):
        CONFIG_SCHEMA(
            {CONF_WEATHER: {CONF_ON_WEATHER_REQUEST: {"then": [{"delay": "1s"}]}}}
        )


def test_weather_forecast_source() -> None:
    forecast = [{"day": 1, "temperature_high": "high_id"}]
    config = CONFIG_SCHEMA({CONF_WEATHER: {"forecast": forecast}})

    ((label, key, source),) = weather_values(config[CONF_WEATHER])
    assert (label, key, source.id) == ("temperature_high", "w.thigh.1", "high_id")


@pytest.mark.parametrize(
    ("forecast", "error"),
    [
        ([{"day": 0, "temperature": "id"}], "value must be at least 1"),
        ([{"day": 7, "temperature": "id"}], "value must be at most 6"),
        ([{"temperature": "id"}], "required key not provided"),
        ([{"day": 1, "city": "id"}], "extra keys not allowed"),
        ([{"day": 1, "humidity": "a"}, {"day": 1, "pm10": "b"}], "given twice"),
    ],
)
def test_weather_forecast_is_validated(forecast: list[dict], error: str) -> None:
    with pytest.raises(cv.Invalid, match=error):
        CONFIG_SCHEMA({CONF_WEATHER: {"forecast": forecast}})


def test_weather_request_rejects_script_execute() -> None:
    with pytest.raises(cv.Invalid, match="script.execute is not allowed here"):
        CONFIG_SCHEMA(
            {
                CONF_WEATHER: {
                    CONF_ON_WEATHER_REQUEST: {"then": [{"script.execute": "send"}]}
                }
            }
        )
