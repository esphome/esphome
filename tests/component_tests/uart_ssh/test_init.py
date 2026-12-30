"""Tests for uart_ssh: authorized key parsing, final validation and code generation."""

import base64
from collections.abc import Callable
from pathlib import Path
from unittest.mock import MagicMock

import pytest

from esphome import config_validation as cv
from esphome.components import uart_ssh
from esphome.components.esp32 import (
    KEY_BOARD,
    KEY_COMPONENTS,
    KEY_ESP32,
    KEY_PATH,
    KEY_SDKCONFIG_OPTIONS,
    KEY_SRC_CMAKE,
    KEY_VARIANT,
    VARIANT_ESP32C2,
    VARIANT_ESP32S3,
)
from esphome.config import Config
from esphome.const import CONF_PORT, CONF_UART_ID, PlatformFramework, Toolchain
from esphome.core import CORE, ID
from esphome.types import ConfigType
from tests.component_tests.helpers import uart_full_config
from tests.component_tests.types import SetCoreConfigCallable

ED25519_KEY = "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIJiU+1WzgdSZIHTn7Le72gp39XeS8Csx7WcObqAYpDkn test-ed25519"
NISTP256_KEY = "ecdsa-sha2-nistp256 AAAAE2VjZHNhLXNoYTItbmlzdHAyNTYAAAAIbmlzdHAyNTYAAABBBI2ZRE8O+N79FH2pYYsJ64Wi8y2BvnIwGuehPnsADF4h0pdamdqOKqMj5nGnPcvgfC+ouWInvcLpUG92tgJc+6k= test-ecdsa256"
NISTP384_KEY = (
    "ecdsa-sha2-nistp384 AAAAE2VjZHNhLXNoYTItbmlzdHAzODQAAAAIbmlz"
    "dHAzODQAAABhBGQXJZaE+2cofEwNNc9GpJ02yQNfG5n+tHn0Lk3K98EwbCrj31Srya694BvH0llDVfIfTjV3nfl3c37yt5dPAsRZcw3x7HyHWnsWSC3yki6mer6tirwDZ8yykFn7qknxrQ== test-ecdsa384"
)
NISTP521_KEY = (
    "ecdsa-sha2-nistp521 AAAAE2VjZHNhLXNoYTItbmlzdHA1MjEAAAAIbmlz"
    "dHA1MjEAAACFBABYHY1WRCAQGJZ0QsFwyrP6mnP/xhUiMn06CKDLnohA26dvK8O8iaA69MgzP6iiU1dR"
    "sYL0X0PVBJ8UowevB49/SQEXPv9fRAa7EwELqnvAzYQOXkXDEK2XdkJhAEKYnSkk2ET/6K9ECnaNR8D3VG28YLkF0YFhBS7EMjn5liRwMRWIyw== test-ecdsa521"
)

FIXTURE = Path(__file__).parent / "test_uart_ssh.yaml"


@pytest.fixture(autouse=True)
def _native_toolchain(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(CORE, "toolchain", Toolchain.ESP_IDF)


def _ssh_string(data: bytes) -> bytes:
    return len(data).to_bytes(4, "big") + data


def _key_line(key_type: str, blob: bytes) -> str:
    return f"{key_type} {base64.b64encode(blob).decode()} comment"


def _blob(line: str) -> bytes:
    return base64.b64decode(line.split()[1])


@pytest.mark.parametrize(
    "line",
    [ED25519_KEY, NISTP384_KEY, NISTP521_KEY],
    ids=["ed25519", "nistp384", "nistp521"],
)
def test_accepts_supported_key_types(line: str) -> None:
    # Kept as text, so the validated config can be printed and read back.
    assert uart_ssh.validate_authorized_key(line) == line
    assert uart_ssh.decode_authorized_key(line) == _blob(line)


@pytest.mark.parametrize(
    "line",
    [
        " ".join(ED25519_KEY.split()[:2]),
        f"  {ED25519_KEY}  ",
        ED25519_KEY.replace(" test-", " a comment with spaces test-"),
    ],
    ids=["no-comment", "surrounding-space", "comment-with-spaces"],
)
def test_accepts_line_variants(line: str) -> None:
    assert uart_ssh.decode_authorized_key(line) == _blob(ED25519_KEY)


@pytest.mark.parametrize(
    ("line", "message"),
    [
        ("ssh-ed25519", "An authorized key is a line of the form"),
        ("ssh-rsa AAAAB3NzaC1yc2E= rsa", "Unsupported key type 'ssh-rsa'"),
        ("ssh-mldsa44-ed25519 AAAA mldsa", "Unsupported key type"),
        (NISTP256_KEY, "Unsupported key type 'ecdsa-sha2-nistp256'"),
        (f'from="10.0.0.1" {ED25519_KEY}', "Unsupported key type"),
        ("ssh-ed25519 not*base64 x", "not valid base64"),
        (
            "ecdsa-sha2-nistp384 " + ED25519_KEY.split()[1],
            "is a 'ssh-ed25519' key, not 'ecdsa-sha2-nistp384'",
        ),
        (_key_line("ssh-ed25519", _ssh_string(b"ssh-ed25519")[:6]), "truncated"),
        (
            _key_line("ssh-ed25519", _ssh_string(b"ssh-ed25519")[:4] + b"ssh"),
            "truncated",
        ),
    ],
    ids=[
        "no-data",
        "rsa",
        "mldsa",
        "nistp256",
        "options",
        "bad-base64",
        "type-mismatch",
        "truncated-length",
        "truncated-name",
    ],
)
def test_rejects_bad_lines(line: str, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        uart_ssh.validate_authorized_key(line)


@pytest.mark.parametrize(
    ("key_type", "blob", "message"),
    [
        (
            "ssh-ed25519",
            _ssh_string(b"ssh-ed25519") + _ssh_string(bytes(31)),
            "not a valid ssh-ed25519 public key",
        ),
        (
            "ssh-ed25519",
            _ssh_string(b"ssh-ed25519") + _ssh_string(bytes(32)) + b"x",
            "trailing bytes",
        ),
        (
            "ecdsa-sha2-nistp384",
            _ssh_string(b"ecdsa-sha2-nistp384")
            + _ssh_string(b"nistp521")
            + _ssh_string(b"\x04" + bytes(96)),
            "not on curve nistp384",
        ),
        (
            "ecdsa-sha2-nistp384",
            _ssh_string(b"ecdsa-sha2-nistp384")
            + _ssh_string(b"nistp384")
            + _ssh_string(b"\x02" + bytes(96)),
            "not a valid ecdsa-sha2-nistp384 public key",
        ),
        (
            "ecdsa-sha2-nistp384",
            _ssh_string(b"ecdsa-sha2-nistp384")
            + _ssh_string(b"nistp384")
            + _ssh_string(b"\x04" + bytes(96)),
            "not a valid ecdsa-sha2-nistp384 public key",
        ),
    ],
    ids=["short-key", "trailing", "wrong-curve", "compressed-point", "off-curve"],
)
def test_rejects_malformed_keys(key_type: str, blob: bytes, message: str) -> None:
    with pytest.raises(cv.Invalid, match=message):
        uart_ssh.validate_authorized_key(_key_line(key_type, blob))


def test_host_key_types_match_authorized_key_types() -> None:
    # crypto_build_flags() covers both by the same names.
    assert set(uart_ssh.HOST_KEY_TYPES) == set(uart_ssh.KEY_TYPES)


def test_encodes_keys_as_ssh_strings() -> None:
    encoded = uart_ssh._encode_authorized_keys([ED25519_KEY, NISTP384_KEY])
    assert bytes(encoded) == (
        _ssh_string(_blob(ED25519_KEY)) + _ssh_string(_blob(NISTP384_KEY))
    )


def _entry(uart_id: str, port: int = 22) -> ConfigType:
    return {CONF_UART_ID: ID(uart_id), CONF_PORT: port}


def _set(set_core_config: SetCoreConfigCallable, full: Config) -> None:
    set_core_config(PlatformFramework.ESP32_IDF, full_config=full)


def test_accepts_entries_on_distinct_uarts(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set(set_core_config, uart_full_config())
    uart_ssh._final_validate(_entry("uart_0", 22))
    uart_ssh._final_validate(_entry("uart_1", 2222))


def test_rejects_two_entries_on_one_uart(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set(set_core_config, uart_full_config())
    uart_ssh._final_validate(_entry("uart_0", 22))
    with pytest.raises(cv.Invalid, match="already used by another 'uart_ssh' entry"):
        uart_ssh._final_validate(_entry("uart_0", 2222))


def test_rejects_two_entries_on_one_port(
    set_core_config: SetCoreConfigCallable,
) -> None:
    _set(set_core_config, uart_full_config())
    uart_ssh._final_validate(_entry("uart_0", 22))
    with pytest.raises(cv.Invalid, match="Port 22 is already the port of another"):
        uart_ssh._final_validate(_entry("uart_1", 22))


def _fake_checkout(root: Path, stub: str) -> Path:
    """A library checkout holding only its ESP-IDF component."""
    component = root / stub
    (component / "include").mkdir(parents=True)
    (component / "CMakeLists.txt").write_text("idf_component_register()\n")
    (component / "include" / "user_settings.h").write_text("/* settings */\n")
    return root


@pytest.fixture
def wolf_checkouts(tmp_path: Path, mock_clone_or_update: MagicMock) -> MagicMock:
    checkouts = {
        uart_ssh.WOLFSSL_URL: _fake_checkout(
            tmp_path / "wolfssl", uart_ssh.WOLFSSL_STUB
        ),
        uart_ssh.WOLFSSH_URL: _fake_checkout(
            tmp_path / "wolfssh", uart_ssh.WOLFSSH_STUB
        ),
    }
    mock_clone_or_update.side_effect = lambda **kwargs: (checkouts[kwargs["url"]], None)
    return mock_clone_or_update


def test_generates_setup_code(
    generate_main: Callable[[str | Path], str], wolf_checkouts: MagicMock
) -> None:
    main_cpp = generate_main(FIXTURE)
    keys = uart_ssh._encode_authorized_keys([ED25519_KEY, NISTP384_KEY])
    assert "uart_ssh::UartSsh" in main_cpp
    array = ", ".join(str(byte) for byte in keys)
    assert (
        f"static constexpr uint8_t console_ssh_authorized_keys[] PROGMEM = {{{array}}};"
        in main_cpp
    )
    assert (
        f"console_ssh->set_authorized_keys(console_ssh_authorized_keys, {len(keys)});"
        in main_cpp
    )
    assert "console_ssh->set_port(2222);" in main_cpp
    assert "second_ssh->set_port(2223);" in main_cpp
    assert "console_ssh->set_host_key_hash(" in main_cpp
    # The default type, and the one second_ssh sets; code for both is built.
    host_key_type = "set_host_key_type(uart_ssh::HostKeyType::HOST_KEY_TYPE_"
    assert f"console_ssh->{host_key_type}ECDSA_NISTP384);" in main_cpp
    assert f"second_ssh->{host_key_type}ED25519);" in main_cpp
    assert {
        "USE_UART_SSH_HOST_KEY_ECDSA",
        "USE_UART_SSH_HOST_KEY_ED25519",
    } <= {define.name for define in CORE.defines}
    assert "console_ssh->set_host_key_text_sensor(ssh_host_key);" in main_cpp
    # The library is set up once, for both entries.
    assert len(CORE.data[KEY_ESP32][KEY_SRC_CMAKE]) == 1
    # Each library builds from its release tag, through its own component set to that checkout.
    refs = {
        call.kwargs["url"]: call.kwargs["ref"] for call in wolf_checkouts.call_args_list
    }
    assert refs == {
        uart_ssh.WOLFSSL_URL: uart_ssh.WOLFSSL_REF,
        uart_ssh.WOLFSSH_URL: uart_ssh.WOLFSSH_REF,
    }
    components = CORE.data[KEY_ESP32][KEY_COMPONENTS]
    for name in ("wolfssl", "wolfssh"):
        component = Path(components[name][KEY_PATH])
        root = wolf_checkouts.side_effect(url=getattr(uart_ssh, f"{name.upper()}_URL"))[
            0
        ]
        cmake = (component / "CMakeLists.txt").read_text(encoding="utf-8")
        assert (
            cmake
            == f'set({name.upper()}_ROOT "{root.as_posix()}")\nidf_component_register()\n'
        )
        assert (component / "include" / "user_settings.h").is_file()
    # Post-quantum key exchange, without ML-KEM-512 or the NIST-curve hybrids, which OpenSSH does not use.
    assert CORE.data[KEY_ESP32][KEY_SDKCONFIG_OPTIONS][
        "CONFIG_ESP_WOLFSSL_ENABLE_MLKEM"
    ]
    assert {
        "-DWOLFSSL_NO_ML_KEM_512",
        "-DWOLFSSH_NO_NISTP256_MLKEM768_SHA256",
        "-DWOLFSSH_NO_NISTP384_MLKEM1024_SHA384",
    } <= CORE.build_flags


def _variant_config(set_core_config: SetCoreConfigCallable, variant: str) -> ConfigType:
    set_core_config(
        PlatformFramework.ESP32_IDF,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: variant},
    )
    return {CONF_UART_ID: "uart_0", uart_ssh.CONF_AUTHORIZED_KEYS: [ED25519_KEY]}


def test_rejects_unsupported_host_key_type(
    set_core_config: SetCoreConfigCallable,
) -> None:
    config = _variant_config(set_core_config, VARIANT_ESP32S3)
    config[uart_ssh.CONF_HOST_KEY_TYPE] = "ecdsa-sha2-nistp256"
    with pytest.raises(cv.Invalid, match="Unknown value 'ecdsa-sha2-nistp256'"):
        uart_ssh.CONFIG_SCHEMA(config)


def test_accepts_esp32s3(set_core_config: SetCoreConfigCallable) -> None:
    uart_ssh.CONFIG_SCHEMA(_variant_config(set_core_config, VARIANT_ESP32S3))


def test_rejects_esp32c2(set_core_config: SetCoreConfigCallable) -> None:
    config = _variant_config(set_core_config, VARIANT_ESP32C2)
    with pytest.raises(cv.Invalid, match="not available on ESP32C2"):
        uart_ssh.CONFIG_SCHEMA(config)


_ALWAYS = {
    "-DWOLFSSL_SP_MATH_ALL",
    "-DWOLFSSL_HAVE_SP_ECC",
    "-DECC_USER_CURVES",
    "-DWOLFSSL_SP_NO_256",
    "-DNO_MD5",
    "-DNO_SHA",
}
_NO_P521 = {"-DSP_INT_BITS=384"}
_NO_ECDSA = {"-DWOLFSSH_NO_ECDSA", "-DWOLFSSH_NO_ECDH"}
_P384 = {"-DNO_ECC256", "-DHAVE_ECC384", "-DWOLFSSL_SP_384"}
_P521 = {"-DNO_ECC256", "-DHAVE_ECC521", "-DWOLFSSL_SP_521"}
_ED25519 = {"-DWOLFSSL_ED25519_STREAMING_VERIFY"}


@pytest.mark.parametrize(
    ("key_types", "extra"),
    [
        ({"ecdsa-sha2-nistp384"}, _P384 | _NO_P521),
        ({"ecdsa-sha2-nistp521"}, _P521),
        ({"ssh-ed25519"}, _ED25519 | _NO_P521 | _NO_ECDSA),
        (set(uart_ssh.KEY_TYPES), _P384 | _P521 | _ED25519),
    ],
    ids=["p384", "p521", "ed25519", "all"],
)
def test_builds_only_the_crypto_the_keys_need(
    key_types: set[str], extra: set[str]
) -> None:
    flags = uart_ssh.crypto_build_flags(key_types)
    assert len(flags) == len(set(flags))
    assert set(flags) == _ALWAYS | extra


def test_rejects_platformio(
    set_core_config: SetCoreConfigCallable, monkeypatch: pytest.MonkeyPatch
) -> None:
    _set(set_core_config, uart_full_config())
    monkeypatch.setattr(CORE, "toolchain", Toolchain.PLATFORMIO)
    with pytest.raises(cv.Invalid, match="requires the native ESP-IDF build"):
        uart_ssh._final_validate(_entry("uart_0"))


@pytest.mark.parametrize(
    ("implementation", "error"),
    [
        ("bsd_sockets", None),
        ("lwip_sockets", None),
        ("lwip_tcp", "requires the bsd_sockets or lwip_sockets socket implementation"),
    ],
)
def test_socket_implementation(
    set_core_config: SetCoreConfigCallable, implementation: str, error: str | None
) -> None:
    full = uart_full_config()
    full["socket"] = {"implementation": implementation}
    _set(set_core_config, full)
    if error is None:
        uart_ssh._final_validate(_entry("uart_0"))
    else:
        with pytest.raises(cv.Invalid, match=error):
            uart_ssh._final_validate(_entry("uart_0"))


def test_rejects_arduino(set_core_config: SetCoreConfigCallable) -> None:
    set_core_config(
        PlatformFramework.ESP32_ARDUINO,
        platform_data={KEY_BOARD: "esp32dev", KEY_VARIANT: VARIANT_ESP32S3},
    )
    config = {CONF_UART_ID: "uart_0", uart_ssh.CONF_AUTHORIZED_KEYS: [ED25519_KEY]}
    with pytest.raises(cv.Invalid, match="only available with framework"):
        uart_ssh.CONFIG_SCHEMA(config)
