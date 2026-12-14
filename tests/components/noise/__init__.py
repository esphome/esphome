import esphome.codegen as cg
from esphome.components import logger, noise
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # to_code must run: it defines USE_NOISE and adds the noise-c library
    # the component sources under test need.
    manifest.enable_codegen()
    real_to_code = manifest.to_code

    async def to_code_testing(config):
        await real_to_code(config)
        cg.add_define("USE_NOISE_SPARE_EPHEMERAL")
        # The stream gtests link the filtered stream source, with a key set at runtime.
        noise.require_stream()
        cg.add_define("USE_NOISE_STREAM_INITIATOR")
        cg.add_define("USE_NOISE_STREAM_RESPONDER")
        cg.add_define("USE_NOISE_STREAM_RUNTIME_KEY")
        # The api may get its key at runtime, so a stream gtest asks which keys the links use.
        cg.add_define("USE_API_NOISE")
        # One stream gtest reads the log.
        logger.request_log_listener()

    manifest.to_code = to_code_testing
