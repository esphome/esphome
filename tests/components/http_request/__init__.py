import esphome.codegen as cg
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    # The send action tests read the response body, both as a view and as a copy, and use on_response and on_error,
    # which the real to_code enables for configs that use them.
    async def to_code_testing(config):
        cg.add_define("USE_HTTP_REQUEST_RESPONSE")
        cg.add_define("USE_HTTP_REQUEST_RESPONSE_COPY")
        cg.add_define("USE_HTTP_REQUEST_ON_RESPONSE")
        cg.add_define("USE_HTTP_REQUEST_ON_ERROR")

    manifest.to_code = to_code_testing
