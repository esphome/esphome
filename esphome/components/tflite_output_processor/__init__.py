"""Output processing for TFLite Micro model results.

Library-only component: no user-facing configuration. Loaded as a
dependency of tflite_micro_runtime; converts raw model output tensors
into (value, confidence) pairs using the configured processing mode
(argmax, softmax, qat_quantized or auto_detect).  The caller passes the
mode and scale factor, so this component does not depend on the model loader.

It also exports the OutputProcessing enum plus OUTPUT_PROCESSING, so the
caller validates the mode with cv.enum and passes the enum value instead of
comparing strings on every inference.
"""

import esphome.codegen as cg
import esphome.config_validation as cv

CODEOWNERS = ["@nliaudat"]
DEPENDENCIES = ["esp32"]
DOMAIN = "tflite_output_processor"

# Shared by every model kind that decodes an output, so each is defined once.
CONF_DECODER_ID = "decoder_id"
CONF_OUTPUT_PROCESSING = "output_processing"
CONF_SCALE_FACTOR = "scale_factor"

output_processor_ns = cg.esphome_ns.namespace("tflite_output_processor")

OutputProcessing = output_processor_ns.enum("OutputProcessing", is_class=True)
OUTPUT_PROCESSING = OutputProcessing.options(
    "argmax",
    "softmax",
    "qat_quantized",
    "auto_detect",
    prefix="OUTPUT_PROCESSING_",
)

# Library-only component: the empty schema lets the component be loaded (and
# tested) on its own. It emits no build flags: the float processing needs no
# runtime, and a component that decodes TfLiteTensors brings TFLite Micro itself.
CONFIG_SCHEMA = cv.Schema({})
