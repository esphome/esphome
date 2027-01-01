"""Compile the model loader's file and compressed readers on the host."""

import shlex

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.core import CORE
from tests.testing_helpers import ComponentManifestOverride


def override_manifest(manifest: ComponentManifestOverride) -> None:
    manifest.dependencies = ["host"]
    manifest.auto_load = []
    manifest.config_schema = cv.Schema({})
    manifest.multi_conf = False

    async def to_code_testing(config) -> None:
        # miniz.h is in the ESP32 ROM
        sdk = CORE.relative_src_path("tflite_model_loader", "__sdk")
        cg.add_build_flag(f"-I{shlex.quote(str(sdk))}")

    manifest.to_code = to_code_testing
