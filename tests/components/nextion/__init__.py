import esphome.codegen as cg
from esphome.components.logger import request_log_listener
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # nextion.h includes esphome/components/display/display.h and
    # esphome/components/uart/uart.h.  Declare both as test dependencies
    # so their headers are in the include path during C++ unit test builds.
    deps = list(manifest.dependencies or [])
    for dep in ("display", "uart"):
        if dep not in deps:
            deps.append(dep)
    manifest.dependencies = deps

    # The command queue ordering code under test is gated on
    # USE_NEXTION_COMMAND_SPACING, which the component only defines when
    # command_spacing is configured. Define it here so the C++ unit test build
    # compiles those paths.
    async def to_code_testing(config: ConfigType) -> None:
        # The display restart tests need a sensor, max_queue_size, start_up_page and wave_channel_id
        cg.add_define("NEXTION_SENSOR_COUNT", 1)
        cg.add_define("USE_NEXTION_CONF_START_UP_PAGE")
        cg.add_define("USE_NEXTION_MAX_QUEUE_SIZE")
        cg.add_define("USE_NEXTION_COMMAND_SPACING")
        # The waveform tests need wave_channel_id and max_commands_per_loop
        cg.add_define("USE_NEXTION_MAX_COMMANDS_PER_LOOP")
        cg.add_define("USE_NEXTION_WAVEFORM")
        # The pacer tests read the warning logged when lost commands are dropped
        request_log_listener()

    manifest.to_code = to_code_testing
