"""Unit tests for script/api_protobuf/api_protobuf.py generator logic.

ci-api-proto.yml only checks that the committed output matches what the
generator currently produces, so a semantic regression in the generator would
be committed and matched without anything failing. These tests pin the
semantics directly.
"""

from __future__ import annotations

from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).parents[4] / "script" / "api_protobuf"))

import aioesphomeapi.api_options_pb2 as pb  # noqa: E402
from api_protobuf import (  # noqa: E402
    MAX_MESSAGE_ID,
    RECEIVE_CASES,
    SOURCE_BOTH,
    SOURCE_CLIENT,
    SOURCE_SERVER,
    _make_ifdef_line,
    build_message_type,
    build_service_message_type,
    create_field_type_info,
    get_varint64_ifdef,
    validate_message_id,
)
from google.protobuf import descriptor_pb2  # noqa: E402


def _file_with_messages(
    *messages: tuple[str, int, bool],
) -> descriptor_pb2.FileDescriptorProto:
    """Build a FileDescriptorProto with one single-field message per entry.

    Each entry is (message_name, field_type, deprecated).
    """
    file_desc = descriptor_pb2.FileDescriptorProto(name="test.proto")
    for name, field_type, deprecated in messages:
        msg = file_desc.message_type.add(name=name)
        field = msg.field.add()
        field.CopyFrom(_field(field_type))
        field.options.deprecated = deprecated
    return file_desc


UINT64 = descriptor_pb2.FieldDescriptorProto.TYPE_UINT64
MESSAGE = descriptor_pb2.FieldDescriptorProto.TYPE_MESSAGE
DOUBLE = descriptor_pb2.FieldDescriptorProto.TYPE_DOUBLE
INT64 = descriptor_pb2.FieldDescriptorProto.TYPE_INT64
SINT64 = descriptor_pb2.FieldDescriptorProto.TYPE_SINT64
UINT32 = descriptor_pb2.FieldDescriptorProto.TYPE_UINT32
INT32 = descriptor_pb2.FieldDescriptorProto.TYPE_INT32
SINT32 = descriptor_pb2.FieldDescriptorProto.TYPE_SINT32
FIXED64 = descriptor_pb2.FieldDescriptorProto.TYPE_FIXED64
FIXED32 = descriptor_pb2.FieldDescriptorProto.TYPE_FIXED32
FLOAT = descriptor_pb2.FieldDescriptorProto.TYPE_FLOAT
BOOL = descriptor_pb2.FieldDescriptorProto.TYPE_BOOL
STRING = descriptor_pb2.FieldDescriptorProto.TYPE_STRING
BYTES = descriptor_pb2.FieldDescriptorProto.TYPE_BYTES


def test_no_varint64_fields() -> None:
    file_desc = _file_with_messages(("A", UINT32, False), ("B", FIXED64, False))
    assert get_varint64_ifdef(file_desc, {}) == (False, None)


@pytest.mark.parametrize("field_type", [UINT64, INT64, SINT64])
def test_single_guard_is_kept(field_type: int) -> None:
    file_desc = _file_with_messages(("A", field_type, False))
    assert get_varint64_ifdef(file_desc, {"A": "USE_X"}) == (True, "USE_X")


def test_two_guards_emit_the_union() -> None:
    # The regression this pins: multiple guards used to collapse to
    # unconditional, pulling 64-bit varint support into unrelated builds.
    file_desc = _file_with_messages(("A", UINT64, False), ("B", INT64, False))
    guards = {"A": "USE_X", "B": "USE_Y"}
    assert get_varint64_ifdef(file_desc, guards) == (True, "USE_X || USE_Y")


def test_union_is_sorted_for_deterministic_output() -> None:
    file_desc = _file_with_messages(("B", UINT64, False), ("A", INT64, False))
    guards = {"B": "USE_Y", "A": "USE_X"}
    assert get_varint64_ifdef(file_desc, guards) == (True, "USE_X || USE_Y")


def test_any_unconditional_message_wins() -> None:
    file_desc = _file_with_messages(("A", UINT64, False), ("B", INT64, False))
    assert get_varint64_ifdef(file_desc, {"A": "USE_X"}) == (True, None)


def test_deprecated_fields_and_messages_are_ignored() -> None:
    file_desc = _file_with_messages(("A", UINT64, True), ("B", INT64, False))
    file_desc.message_type[1].options.deprecated = True
    assert get_varint64_ifdef(file_desc, {"A": "USE_X", "B": "USE_Y"}) == (False, None)


def test_make_ifdef_line_simple_identifier() -> None:
    assert _make_ifdef_line("USE_X") == "#ifdef USE_X"


def test_make_ifdef_line_union_wraps_each_identifier() -> None:
    # The second half of the varint64 union guard: compound conditions must
    # become #if defined(A) || defined(B), never #ifdef of the raw string.
    assert _make_ifdef_line("USE_X || USE_Y") == "#if defined(USE_X) || defined(USE_Y)"


def test_make_ifdef_line_conjunction_and_negation() -> None:
    assert (
        _make_ifdef_line("USE_X && !USE_Y") == "#if defined(USE_X) && !defined(USE_Y)"
    )


def test_message_id_at_maximum_is_accepted() -> None:
    # 16383 is the largest ID whose plaintext type varint fits the 2 bytes
    # budgeted in HEADER_PADDING.
    validate_message_id(MAX_MESSAGE_ID, "MaxMessage")


def test_message_id_above_maximum_is_rejected() -> None:
    with pytest.raises(ValueError, match="exceeds the plaintext"):
        validate_message_id(MAX_MESSAGE_ID + 1, "TooBigMessage")


def _field(
    field_type: int, number: int = 1, *, force: bool = False, repeated: bool = False
) -> descriptor_pb2.FieldDescriptorProto:
    field = descriptor_pb2.FieldDescriptorProto(
        name="value", number=number, type=field_type
    )
    if repeated:
        field.label = descriptor_pb2.FieldDescriptorProto.LABEL_REPEATED
    if force:
        field.options.Extensions[pb.force] = True
    return field


def _encode_field(
    field_type: int, number: int = 1, force: bool = False, repeated: bool = False
) -> str:
    """Return the encode statement the generator emits for one encode-only field."""
    field = _field(field_type, number, force=force, repeated=repeated)
    return create_field_type_info(
        field, needs_decode=False, needs_encode=True
    ).encode_content


SCALAR_TYPES = [
    BOOL,
    UINT32,
    INT32,
    UINT64,
    INT64,
    SINT32,
    FLOAT,
    FIXED32,
    STRING,
    BYTES,
]


@pytest.mark.parametrize("field_type", SCALAR_TYPES)
def test_forced_fields_use_the_force_overload_or_raw_writes(field_type: int) -> None:
    content = _encode_field(field_type, force=True)
    assert (
        "_force(" in content
        or "write_raw_byte(" in content
        or "write_tag_and_fixed32(" in content
    ), content


@pytest.mark.parametrize("field_type", [FLOAT, FIXED32])
def test_single_byte_tag_fixed32_shares_the_outlined_writer(field_type: int) -> None:
    unconditional = _encode_field(field_type, force=True)
    assert unconditional.count("write_tag_and_fixed32(pos, 13,") == 1, unconditional
    guarded = _encode_field(field_type, force=False)
    assert guarded.startswith("if ("), guarded
    assert "[[likely]]" in guarded
    assert "write_tag_and_fixed32(pos, 13," in guarded


@pytest.mark.parametrize("field_type", [FLOAT, FIXED32])
def test_multi_byte_tag_fixed32_falls_back_to_the_generic_helper(
    field_type: int,
) -> None:
    content = _encode_field(field_type, number=16)
    assert "write_tag_and_fixed32" not in content, content
    assert content.startswith("pos = ProtoEncode::encode_"), content


@pytest.mark.parametrize(("number", "tag"), [(3, 24), (15, 120)])
def test_repeated_sint32_single_byte_tag_uses_the_short_varint(
    number: int, tag: int
) -> None:
    content = _encode_field(SINT32, number, repeated=True)
    assert f"write_raw_byte(pos, {tag});" in content, content
    assert "encode_varint_raw_short(pos, encode_zigzag32(it));" in content, content
    assert "encode_sint32_force" not in content, content


def test_repeated_sint32_multi_byte_tag_falls_back_to_the_force_overload() -> None:
    content = _encode_field(SINT32, 16, repeated=True)
    assert "encode_sint32_force(pos, 16, it);" in content, content
    assert "write_raw_byte" not in content, content


@pytest.mark.parametrize("field_type", [UINT32, UINT64])
def test_other_repeated_varints_keep_the_force_overload(field_type: int) -> None:
    content = _encode_field(field_type, 3, repeated=True)
    assert "_force(pos, 3, it);" in content, content
    assert "write_raw_byte" not in content, content


def _decode_case(field_type: int, number: int, *, repeated: bool = False) -> str:
    """Return the decode_field() case the generator emits for one decoded field."""
    field = _field(field_type, number, repeated=repeated)
    if field_type == MESSAGE:
        field.type_name = ".Sub"
    return create_field_type_info(
        field, needs_decode=True, needs_encode=False
    ).decode_content


@pytest.mark.parametrize(
    ("needs_decode", "force", "member"),
    [
        (False, False, "StringRef value{nullptr, 0};  // null until set, encode only"),
        (True, False, "StringRef value{};"),
        (False, True, "StringRef value{};"),
    ],
)
def test_string_fields_default_to_null_only_when_never_read(
    needs_decode: bool, force: bool, member: str
) -> None:
    """Only a string that is neither decoded nor force encoded may start as a null StringRef."""
    ti = create_field_type_info(
        _field(STRING, force=force), needs_decode=needs_decode, needs_encode=True
    )
    assert ti.public_content == [member]


@pytest.mark.parametrize(
    ("field_type", "number", "wire_type", "accessor"),
    [
        (UINT32, 2, "WIRE_TYPE_VARINT", "value.as_varint()"),
        (BOOL, 3, "WIRE_TYPE_VARINT", "value.as_bool()"),
        (STRING, 1, "WIRE_TYPE_LENGTH_DELIMITED", "value.data()"),
        (FLOAT, 4, "WIRE_TYPE_FIXED32", "value.as_float()"),
        (FIXED32, 5, "WIRE_TYPE_FIXED32", "value.as_fixed32()"),
    ],
)
def test_decode_cases_carry_field_number_and_wire_type(
    field_type: int, number: int, wire_type: str, accessor: str
) -> None:
    """Each decoded field yields one case keyed on its number and declared wire type."""
    case = _decode_case(field_type, number)
    lines = case.splitlines()
    assert lines[0] == f"case proto_tag({number}, {wire_type}):", case
    assert accessor in lines[1], case
    assert lines[-1].strip() == "break;", case


@pytest.mark.parametrize(
    ("field_type", "repeated", "wire_type", "store"),
    [
        (UINT32, True, "WIRE_TYPE_VARINT", "this->value.push_back(value.as_varint());"),
        (
            STRING,
            True,
            "WIRE_TYPE_LENGTH_DELIMITED",
            "this->value.push_back(value.as_string());",
        ),
        (
            MESSAGE,
            False,
            "WIRE_TYPE_LENGTH_DELIMITED",
            "value.decode_to_message(this->value);",
        ),
        (
            MESSAGE,
            True,
            "WIRE_TYPE_LENGTH_DELIMITED",
            "value.decode_to_message(this->value.emplace_back());",
        ),
    ],
)
def test_repeated_and_message_fields_decode_through_the_same_case_shape(
    field_type: int, repeated: bool, wire_type: str, store: str
) -> None:
    """Repeated and sub message fields land in the one switch with their own store."""
    case = _decode_case(field_type, 7, repeated=repeated)
    lines = case.splitlines()
    assert lines[0] == f"case proto_tag(7, {wire_type}):", case
    assert store in case, case
    assert lines[-1].strip() == "break;", case


def test_a_fixed64_field_fails_at_generation_time() -> None:
    """The decode loop has no 64 bit wire type path, so such a field must never reach it silently."""
    desc = descriptor_pb2.DescriptorProto(name="Wide")
    desc.field.add(name="ratio", number=1, type=DOUBLE)
    with pytest.raises(
        ValueError, match="64-bit type 'double' .*ratio.* not supported"
    ):
        build_message_type(desc, {}, {"Wide": SOURCE_CLIENT})


def test_message_decodes_through_one_static_decode_field() -> None:
    """All wire types of a decoded message land in one static decode_field() switch that the
    inline decode() hands to the shared loop."""
    desc = descriptor_pb2.DescriptorProto(name="Mixed")
    desc.field.add(name="name", number=1, type=STRING)
    desc.field.add(name="count", number=2, type=UINT32)
    desc.field.add(name="level", number=3, type=FLOAT)
    header, cpp, _ = build_message_type(desc, {}, {"Mixed": SOURCE_CLIENT})
    decl = "static void decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar);"
    assert header.count(decl) == 1
    assert (
        cpp.count(
            "void Mixed::decode_field(void *self, uint32_t tag, const uint8_t *data, proto_varint_value_t scalar) {"
        )
        == 1
    )
    assert "switch (tag) {" in cpp
    assert "const ProtoFieldValue value(data, scalar);" in cpp
    for number, wire_type in (
        (1, "WIRE_TYPE_LENGTH_DELIMITED"),
        (2, "WIRE_TYPE_VARINT"),
        (3, "WIRE_TYPE_FIXED32"),
    ):
        assert f"case proto_tag({number}, {wire_type}):" in cpp, cpp
    # The static body works on the cast message, never on this
    assert "auto &msg = *static_cast<Mixed *>(self);" in cpp
    assert "this->" not in cpp
    assert (
        header.count(
            "ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);"
        )
        == 1
    )


def test_fixed_vector_message_keeps_its_own_decode() -> None:
    """A message that sizes a FixedVector first decodes through its own decode(), not the inline one."""
    desc = descriptor_pb2.DescriptorProto(name="Sized")
    field = desc.field.add(name="values", number=1, type=UINT32)
    field.label = descriptor_pb2.FieldDescriptorProto.LABEL_REPEATED
    field.options.Extensions[pb.fixed_vector] = True
    header, cpp, _ = build_message_type(desc, {}, {"Sized": SOURCE_CLIENT})
    assert (
        "ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);"
        not in header
    )
    assert header.count("void decode(const uint8_t *buffer, size_t length);") == 1
    assert "void Sized::decode(const uint8_t *buffer, size_t length) {" in cpp
    assert (
        cpp.count(
            "ProtoDecodableMessage::decode_fields(this, buffer, length, &decode_field);"
        )
        == 1
    )


def test_fixed_vector_fields_are_counted_in_one_pass() -> None:
    """Every FixedVector field of a message is counted by one scan, then each is sized from its slot."""
    desc = descriptor_pb2.DescriptorProto(name="Sized")
    for name, number in (("first", 2), ("second", 5)):
        field = desc.field.add(name=name, number=number, type=UINT32)
        field.label = descriptor_pb2.FieldDescriptorProto.LABEL_REPEATED
        field.options.Extensions[pb.fixed_vector] = True
    _, cpp, _ = build_message_type(desc, {}, {"Sized": SOURCE_CLIENT})
    assert cpp.count("count_repeated_fields(") == 1
    assert (
        "static constexpr uint16_t TAGS[] PROGMEM = {proto_tag(2, WIRE_TYPE_VARINT), proto_tag(5, WIRE_TYPE_VARINT)};"
        in cpp
    )
    assert "this->first.init(counts[0]);" in cpp
    assert "this->second.init(counts[1]);" in cpp


@pytest.mark.parametrize("source", [SOURCE_CLIENT, SOURCE_SERVER, SOURCE_BOTH])
def test_repeated_strings_generate_in_every_direction(source: int) -> None:
    """A repeated string builds its element type from the type map, so the null
    default plumbing on the pointer string type never sees it."""
    desc = descriptor_pb2.DescriptorProto(name="Names")
    desc.field.add(
        name="names",
        number=1,
        type=STRING,
        label=descriptor_pb2.FieldDescriptorProto.LABEL_REPEATED,
    )
    header, cpp, _ = build_message_type(desc, {}, {"Names": source})
    assert "std::vector<std::string> names{};" in header
    assert "nullptr" not in header
    if source != SOURCE_SERVER:
        assert "case proto_tag(1, WIRE_TYPE_LENGTH_DELIMITED):" in cpp


def _progmem_field(
    *, pointer_to_buffer: bool = True, force: bool = False, repeated: bool = False
) -> descriptor_pb2.FieldDescriptorProto:
    field = _field(12, force=force, repeated=repeated)
    field.options.Extensions[pb.progmem] = True
    if pointer_to_buffer:
        field.options.Extensions[pb.pointer_to_buffer] = True
    return field


@pytest.mark.parametrize(
    ("force", "encode_fn"),
    [(False, "encode_progmem_bytes("), (True, "encode_progmem_bytes_force(")],
)
def test_progmem_bytes_field_copies_from_flash(force: bool, encode_fn: str) -> None:
    """A (progmem) field encodes and dumps through the progmem_memcpy helpers."""
    ti = create_field_type_info(_progmem_field(force=force), needs_decode=False)
    assert encode_fn in ti.encode_content
    assert "encode_bytes" not in ti.encode_content
    assert "dump_progmem_bytes_field(" in ti.dump_content


@pytest.mark.parametrize(
    "field",
    [
        pytest.param(_progmem_field(pointer_to_buffer=False), id="no_pointer"),
        pytest.param(_progmem_field(repeated=True), id="repeated"),
    ],
)
def test_progmem_rejected_where_it_cannot_apply(
    field: descriptor_pb2.FieldDescriptorProto,
) -> None:
    """(progmem) on a field that would not copy from flash fails instead of silently using memcpy."""
    with pytest.raises(ValueError, match="progmem on field 'value'"):
        create_field_type_info(field, needs_decode=False)


def test_progmem_rejected_in_a_decoded_message() -> None:
    """Received data is never in flash, so a decoded message cannot use (progmem)."""
    desc = descriptor_pb2.DescriptorProto(name="Received")
    desc.field.add().CopyFrom(_progmem_field())
    with pytest.raises(ValueError, match="progmem on field 'value' of Received"):
        build_message_type(desc, {}, {"Received": SOURCE_CLIENT})


def test_progmem_rejected_on_non_bytes_field() -> None:
    """(progmem) only applies to string and bytes fields."""
    field = _field(13)
    field.options.Extensions[pb.progmem] = True
    with pytest.raises(ValueError, match="progmem on field 'value'"):
        create_field_type_info(field, needs_decode=False)


@pytest.mark.parametrize(
    ("force", "max_len", "encode_fn"),
    [
        (True, 120, "encode_short_progmem_string_force("),
        (False, None, "encode_progmem_string("),
        (True, None, "encode_progmem_string_force("),
    ],
)
def test_progmem_string_field_copies_from_flash(
    force: bool, max_len: int | None, encode_fn: str
) -> None:
    """A (progmem) string field is a ProgmemStringRef that encodes and dumps through the progmem helpers."""
    field = _field(9, force=force)
    field.options.Extensions[pb.progmem] = True
    if max_len is not None:
        field.options.Extensions[pb.max_data_length] = max_len
    ti = create_field_type_info(field, needs_decode=False)
    assert "ProgmemStringRef value{};" in ti.public_content
    assert encode_fn in ti.encode_content
    assert "encode_string" not in ti.encode_content
    assert "dump_progmem_string_field(" in ti.dump_content


def test_progmem_rejected_on_repeated_string() -> None:
    """(progmem) on a repeated string field fails instead of silently using memcpy."""
    field = _field(9, repeated=True)
    field.options.Extensions[pb.progmem] = True
    with pytest.raises(ValueError, match="progmem on field 'value'"):
        create_field_type_info(field, needs_decode=False)


def _sent_message(*arrays: str) -> descriptor_pb2.DescriptorProto:
    """A sent message with a count and, per ifdef given, an array of values only those builds have."""
    desc = descriptor_pb2.DescriptorProto(name="Batch")
    desc.options.Extensions[pb.id] = 200
    desc.field.add(name="count", number=1, type=UINT32)
    for number, ifdef in enumerate(arrays, start=2):
        field = desc.field.add(name=f"values_{number}", number=number, type=UINT32)
        field.label = descriptor_pb2.FieldDescriptorProto.LABEL_REPEATED
        field.options.Extensions[pb.field_ifdef] = ifdef
        field.options.Extensions[pb.fixed_array_with_length_define] = "VALUE_COUNT"
    return desc


def test_estimated_size_counts_an_optional_array_only_with_its_define() -> None:
    header, _, _ = build_message_type(
        _sent_message("USE_X"), {}, {"Batch": SOURCE_SERVER}
    )
    # A uint32 is estimated at 4 bytes, a tag and a typical varint; the array at 8 of them
    lines = [line.strip() for line in header.splitlines()]
    start = lines.index("#ifdef USE_X")
    assert lines[start : start + 5] == [
        "#ifdef USE_X",
        "static constexpr uint8_t ESTIMATED_SIZE = 36;",
        "#else",
        "static constexpr uint8_t ESTIMATED_SIZE = 4;",
        "#endif",
    ]


def test_estimated_size_takes_one_define() -> None:
    with pytest.raises(ValueError, match="arrays under different field_ifdef"):
        build_message_type(
            _sent_message("USE_X", "USE_Y"), {}, {"Batch": SOURCE_SERVER}
        )


def _received(
    name: str, id_: int, *, fields: bool = True
) -> descriptor_pb2.DescriptorProto:
    desc = descriptor_pb2.DescriptorProto(name=name)
    if fields:
        desc.field.add(name="value", number=1, type=UINT32)
    desc.options.Extensions[pb.id] = id_
    return desc


@pytest.mark.parametrize(
    ("name", "fields", "reply", "declaration", "calls"),
    [
        (
            "FooRequest",
            True,
            None,
            "void on_foo_request(const FooRequest &msg);\n",
            ["this->on_foo_request(msg);"],
        ),
        (
            "DisconnectRequest",
            True,
            "DisconnectResponse",
            "void on_disconnect_request(const DisconnectRequest &msg, DisconnectResponse &resp);\n",
            [
                "DisconnectResponse resp;",
                "this->on_disconnect_request(msg, resp);",
                "this->send_or_fatal_(resp);",
            ],
        ),
        (
            "DeviceWizardRequest",
            False,
            "DeviceWizardResponse",
            "void on_device_wizard_request(DeviceWizardResponse &resp);\n",
            [
                "DeviceWizardResponse resp;",
                "this->on_device_wizard_request(resp);",
                "this->send_or_fatal_(resp);",
            ],
        ),
        (
            "PingRequest",
            False,
            None,
            "void on_ping_request();\n",
            ["this->on_ping_request();"],
        ),
        (
            "BluetoothGATTReadRequest",
            True,
            None,
            "",
            ["bluetooth_proxy::global_bluetooth_proxy->bluetooth_gatt_read(msg);"],
        ),
    ],
)
def test_received_message_handler_and_dispatch(
    name: str, fields: bool, reply: str | None, declaration: str, calls: list[str]
) -> None:
    """Each received message gets one APIConnection handler declaration, unless the dispatcher
    forwards it on its own; reply handlers fill the reply the dispatcher sends."""
    id_ = 9000
    hout = build_service_message_type(
        _received(name, id_, fields=fields),
        {name: SOURCE_CLIENT},
        {name: reply} if reply else {},
    )
    case = RECEIVE_CASES.pop(id_)[0]
    assert hout == declaration
    lines = [line.strip() for line in case.splitlines()]
    positions = [lines.index(call) for call in calls]
    assert positions == sorted(positions), case
    assert lines[-1] == "break;"
    if not declaration:
        assert "this->on_" not in case


def test_server_only_message_has_no_handler() -> None:
    """A message the device only sends gets no handler and no dispatch case."""
    assert (
        build_service_message_type(
            _received("FooResponse", 9001), {"FooResponse": SOURCE_SERVER}, {}
        )
        is None
    )
    assert 9001 not in RECEIVE_CASES


def test_proxy_connection_handlers_also_need_the_proxy() -> None:
    """Proxy connection handlers also need USE_BLUETOOTH_PROXY."""
    name = "SubscribeBluetoothConnectionsFreeRequest"
    desc = _received(name, 9002)
    desc.options.Extensions[pb.ifdef] = "USE_BLUETOOTH_PROXY_CONNECTIONS"
    hout = build_service_message_type(desc, {name: SOURCE_CLIENT}, {})
    assert RECEIVE_CASES.pop(9002)[1] == (
        "USE_BLUETOOTH_PROXY && USE_BLUETOOTH_PROXY_CONNECTIONS"
    )
    assert hout == (
        "#if defined(USE_BLUETOOTH_PROXY) && defined(USE_BLUETOOTH_PROXY_CONNECTIONS)\n"
        f"void on_subscribe_bluetooth_connections_free_request(const {name} &msg);\n"
        "#endif\n"
    )
