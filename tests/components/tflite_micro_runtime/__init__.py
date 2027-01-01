"""Compile the runtime result lifecycle with host-only inference-engine and platform doubles."""

import shlex

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
from esphome.types import ConfigType
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["host"]
    # Header only and used by the code under test, so its real sources are built
    manifest.auto_load = ["tflite_invoke_lock"]
    manifest.config_schema = cv.Schema({})
    # A multi_conf component gets an empty list in the test build, so to_code would not run
    manifest.multi_conf = False

    async def to_code_testing(config: ConfigType) -> None:
        sdk = CORE.relative_src_path("tflite_micro_runtime", "__sdk")
        cg.add_build_flag(f"-I{shlex.quote(str(sdk))}")
        # micro_wake_word doubles the same TensorFlow header path for its own tests. Every suite shares the
        # include path, so this one's is only searched for quoted includes, which the runtime uses and
        # micro_wake_word, with angle brackets, does not.
        cg.add_build_flag(f"-iquote{shlex.quote(str(sdk / 'quoted'))}")

    manifest.to_code = to_code_testing
