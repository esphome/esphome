"""Text pipeline for tflite_micro_runtime.

A text model takes token ids, an attention mask and a segment mask as int32 tensors,
and returns logits or start/end positions. The tokenizer stays in the consumer.
"""

from pathlib import Path

import esphome.codegen as cg
from esphome.components.tflite_micro_runtime import (
    CONF_PIPELINE_ID,
    PER_MODEL_SCHEMA,
    declare_model,
    final_validate,
)
from esphome.components.tflite_model_io.model_reader import TensorSpec, read_model_io
from esphome.components.tflite_model_source import resolve_model_source
from esphome.components.tflite_output_processor import CONF_DECODER_ID
import esphome.config_validation as cv
from esphome.types import ConfigType

CODEOWNERS = ["@nliaudat"]
DOMAIN = "tflite_text"

# The runtime is loaded for the model; only this component appears in the YAML.
AUTO_LOAD = ["tflite_micro_runtime"]
MULTI_CONF = True

CONF_POSITION_OUTPUT = "position_output"

# Logits go through process_output(); start and end positions are read one by one.
LOGIT_TYPES = ("float32", "uint8", "int8")
POSITION_TYPES = (*LOGIT_TYPES, "int32")

tflite_text_ns = cg.esphome_ns.namespace("tflite_text")
TextInputPipeline = tflite_text_ns.class_("TextInputPipeline")
TextDecoder = tflite_text_ns.class_("TextDecoder")


TEXT_SCHEMA = cv.Schema(
    {
        # A two-entry output is ambiguous: two class logits or start/end positions.
        cv.Optional(CONF_POSITION_OUTPUT, default=False): cv.boolean,
        cv.GenerateID(CONF_PIPELINE_ID): cv.declare_id(TextInputPipeline),
        cv.GenerateID(CONF_DECODER_ID): cv.declare_id(TextDecoder),
    }
)

CONFIG_SCHEMA = cv.All(
    PER_MODEL_SCHEMA.extend(TEXT_SCHEMA).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
)


def resolve_input_roles(
    inputs: tuple[TensorSpec, ...], name: str
) -> tuple[int, int, int]:
    """Return the input index of the token ids, attention mask and segment ids.

    The flatbuffer order does not identify the roles, so the tensor names do. A
    layout the names cannot settle is rejected; -1 marks a role the model lacks.
    A model without names (the converter may drop them) must use the order tokens,
    mask, segment.
    """
    if len(inputs) == 1:
        return 0, -1, -1
    roles: dict[str, int] = {}
    for index, spec in enumerate(inputs):
        lowered = spec.name.lower()
        if not lowered:
            role = ("tokens", "mask", "segment")[index]
        elif "segment" in lowered or "type_id" in lowered:
            role = "segment"
        elif "mask" in lowered:
            role = "mask"
        elif "id" in lowered or "token" in lowered:
            role = "tokens"
        else:
            raise cv.Invalid(
                f"Model '{name}' input {index} is named '{spec.name}'; its role "
                f"(token ids, attention mask or segment ids) cannot be told"
            )
        if role in roles:
            raise cv.Invalid(
                f"Model '{name}' has two {role} inputs; the layout is not supported"
            )
        roles[role] = index
    if "tokens" not in roles or "mask" not in roles:
        raise cv.Invalid(
            f"Model '{name}' needs token ids and an attention mask among its inputs"
        )
    return roles["tokens"], roles["mask"], roles.get("segment", -1)


def validate_model_io(
    model_path: Path, position_output: bool = False
) -> tuple[tuple[int, int, int], int]:
    """Reject a model the text pipeline cannot fill; return its input roles and length."""
    try:
        model_io = read_model_io(model_path)
    except ValueError as err:
        raise cv.Invalid(str(err)) from err
    name = Path(str(model_path)).name
    if not 1 <= len(model_io.inputs) <= 3:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.inputs)} input tensors; a text "
            f"model has 1 to 3"
        )
    for index, spec in enumerate(model_io.inputs):
        if (
            spec.type != "int32"
            or len(spec.shape) != 2
            or spec.shape[0] != 1
            or spec.shape[1] <= 0
        ):
            raise cv.Invalid(
                f"Model '{name}' input {index} is {spec.type} {list(spec.shape)}; "
                f"a text model needs [1, length] int32 tensors"
            )
    roles = resolve_input_roles(model_io.inputs, name)
    if len(model_io.outputs) != 1:
        raise cv.Invalid(
            f"Model '{name}' declares {len(model_io.outputs)} output tensors; a "
            f"text model needs one"
        )
    output = model_io.outputs[0]
    allowed = POSITION_TYPES if position_output else LOGIT_TYPES
    if output.type not in allowed:
        raise cv.Invalid(
            f"Model '{name}' declares a {output.type} output; the decoder reads "
            f"{', '.join(allowed)}"
        )
    if len(output.shape) != 2 or output.shape[0] != 1 or output.shape[1] <= 0:
        raise cv.Invalid(
            f"Model '{name}' declares the output {list(output.shape)}; the "
            f"decoder needs [1, classes]"
        )
    if not position_output and output.shape[1] < 2:
        raise cv.Invalid(
            f"Model '{name}' declares the output {list(output.shape)}; a classifier "
            f"needs at least two classes to softmax"
        )
    if position_output and output.shape[1] != 2:
        raise cv.Invalid(
            f"position_output needs a [1, 2] output (start and end), but model "
            f"'{name}' declares {list(output.shape)}"
        )
    return roles, model_io.inputs[roles[0]].shape[1]


def _final_validate(config: ConfigType) -> None:
    """Check the model while validating, so a bad one is a config error."""
    final_validate(config)
    validate_model_io(resolve_model_source(config)[0], config[CONF_POSITION_OUTPUT])


FINAL_VALIDATE_SCHEMA = _final_validate


async def configure(var: cg.MockObj, config: ConfigType, model_path: Path) -> None:
    """Create the token pipeline and the output decoder for one model."""
    roles, length = validate_model_io(model_path, config[CONF_POSITION_OUTPUT])
    pipeline = cg.new_Pvariable(config[CONF_PIPELINE_ID])
    cg.add(pipeline.set_roles(*roles))
    cg.add(var.set_input_pipeline(pipeline))
    decoder = cg.new_Pvariable(
        config[CONF_DECODER_ID], config[CONF_POSITION_OUTPUT], length
    )
    cg.add(var.set_output_decoder(decoder))


async def to_code(config: ConfigType) -> None:
    """Create the runtime helper from this entry, then the pipeline and decoder."""
    var, model_path = await declare_model(config)
    await configure(var, config, model_path)
