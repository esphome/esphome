import esphome.codegen as cg
from esphome.components.light import enable_caller_id, enable_publish_reason
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # Enables light_json_schema.cpp without USE_MQTT, which pulls mqtt code into core/util.cpp
    async def to_code_testing(config):
        cg.add_define("USE_WEBSERVER")
        # api_connection.cpp reports the port whenever USE_WEBSERVER is set
        cg.add_define("USE_WEBSERVER_PORT", 80)
        # The gamma table and its stored gamma are behind this define
        cg.add_define("USE_LIGHT_GAMMA_LUT")
        # The current estimate and limit of addressable lights
        cg.add_define("USE_LIGHT_POWER_ESTIMATION")
        # write_on_setup's flag and its write in setup()
        cg.add_define("USE_LIGHT_WRITE_ON_SETUP")
        # The tests attach effects with add_effects()
        cg.add_define("USE_LIGHT_EFFECTS")
        # constant_brightness: color_temperature_priority
        cg.add_define("USE_LIGHT_COLOR_TEMPERATURE_PRIORITY")
        # Relative brightness of white channels of unequal light output
        cg.add_define("USE_LIGHT_WHITE_RELATIVE_BRIGHTNESS")
        # Linear moves, LightState::perform_move() and stop_move()
        cg.add_define("USE_LIGHT_MOVE")
        # Moves of color temperature
        cg.add_define("USE_LIGHT_MOVE_COLOR_TEMPERATURE")
        # A move during a strip flash's fade back
        cg.add_define("USE_LIGHT_FLASH_TRANSITION_LENGTH")
        # The move tests save and restore the light
        cg.add_define("USE_LIGHT_PREFERENCES")
        # Color modes and transitions, compiled in unless every light is on/off only
        cg.add_define("USE_LIGHT_BRIGHTNESS")
        enable_caller_id()
        enable_publish_reason()
        # Every optional flag of LightState, so the layout test sees the fullest flag byte
        cg.add_define("USE_LIGHT_TRANSITION_PUBLISH_INTERVAL")
        cg.add_define("USE_LIGHT_RESUME_EFFECT")

    manifest.to_code = to_code_testing
    manifest.dependencies = manifest.dependencies + ["json"]
