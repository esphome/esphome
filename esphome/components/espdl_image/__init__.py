"""Image input for an ESP-DL model.

The model's input tensor supplies the size and the channel count. The pipeline
fills it from an RGB888 frame, with the channel order, normalization and
inversion the model was trained with.
"""

import esphome.codegen as cg
from esphome.components.const import (
    CONF_FRAME_HEIGHT,
    CONF_FRAME_WIDTH,
    CONF_INPUT_ORDER,
    CONF_MEAN,
    CONF_STD,
)
from esphome.components.espdl_runtime import (
    PER_MODEL_SCHEMA,
    declare_model,
    final_validate,
)
import esphome.config_validation as cv
from esphome.const import CONF_INVERT
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "espdl_image"
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["espdl_runtime", "image_fill"]
MULTI_CONF = True

CONF_PIPELINE_ID = "pipeline_id"

espdl_image_ns = cg.esphome_ns.namespace("espdl_image")
ImageInputPipeline = espdl_image_ns.class_("ImageInputPipeline")

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(
        {
            cv.GenerateID(CONF_PIPELINE_ID): cv.declare_id(ImageInputPipeline),
            # A single-channel model takes the gray level of the frame.
            cv.Optional(CONF_INPUT_ORDER, default="RGB"): cv.one_of(
                "RGB", "BGR", upper=True
            ),
            # The model's input is (pixel - mean) / std, the pixel on the 0-255
            # scale. The default suits a model trained on 0..1.
            cv.Optional(CONF_MEAN, default=0.0): cv.float_range(min=0.0, max=255.0),
            cv.Optional(CONF_STD, default=255.0): cv.float_range(
                min=0.0, max=255.0, min_included=False
            ),
            cv.Optional(CONF_INVERT, default=False): cv.boolean,
            cv.Inclusive(CONF_FRAME_WIDTH, "frame"): cv.int_range(min=8, max=4096),
            cv.Inclusive(CONF_FRAME_HEIGHT, "frame"): cv.int_range(min=8, max=4096),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)

FINAL_VALIDATE_SCHEMA = final_validate


async def to_code(config: ConfigType) -> None:
    var = await declare_model(config)
    pipeline = cg.new_Pvariable(config[CONF_PIPELINE_ID])
    cg.add(pipeline.set_swap_red_blue(config[CONF_INPUT_ORDER] == "BGR"))
    cg.add(pipeline.set_normalization(config[CONF_MEAN], config[CONF_STD]))
    cg.add(pipeline.set_invert(config[CONF_INVERT]))
    if CONF_FRAME_WIDTH in config:
        cg.add(
            pipeline.set_frame_geometry(
                config[CONF_FRAME_WIDTH], config[CONF_FRAME_HEIGHT]
            )
        )
    cg.add(var.set_input_pipeline(pipeline))
