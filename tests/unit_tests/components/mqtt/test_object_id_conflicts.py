"""Tests that keep the MQTT collision check in step with the C++ MQTT components.

The check itself is tested in test_sub_device_topics.py.
"""

from pathlib import Path

from esphome.components.mqtt import _ENTITY_CLASSES, _SUB_TOPIC_PLATFORMS

COMPONENTS_DIR = Path(__file__).parents[4] / "esphome" / "components"

# MQTT infrastructure sources, not entity components
_NON_ENTITY_MQTT_SOURCES = {"mqtt_backend_esp32", "mqtt_client", "mqtt_component"}


def test_command_topic_platforms_in_sync() -> None:
    """Verify the MQTT classes with subscriptions match the MQTT components that subscribe.

    Drift silently reintroduces shared subscribe topics, so this derives the set
    from the C++ components that actually call subscribe(); that also catches
    platforms like text that subscribe a command topic without exposing a
    command_topic key in their schema.
    """
    expected: set[str] = set()
    for path in (COMPONENTS_DIR / "mqtt").glob("mqtt_*.cpp"):
        if path.stem in _NON_ENTITY_MQTT_SOURCES:
            continue
        if "this->subscribe" not in path.read_text(encoding="utf-8"):
            continue
        expected.add(path.stem.removeprefix("mqtt_"))
    assert expected == {
        component_type
        for component_type, subscriptions in _ENTITY_CLASSES.values()
        if subscriptions
    }


def test_sub_topic_platforms_in_sync() -> None:
    """Verify _SUB_TOPIC_PLATFORMS matches the MQTT components with sub-topics.

    Platforms whose MQTT headers use MQTT_COMPONENT_CUSTOM_TOPIC derive extra
    topics such as position/command from the object_id.
    """
    expected = {
        path.stem.removeprefix("mqtt_")
        for path in (COMPONENTS_DIR / "mqtt").glob("mqtt_*.h")
        if path.stem != "mqtt_component"
        and "MQTT_COMPONENT_CUSTOM_TOPIC" in path.read_text(encoding="utf-8")
    }
    assert expected == _SUB_TOPIC_PLATFORMS
