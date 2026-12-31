import binascii
from dataclasses import dataclass

from cryptography.hazmat.primitives.asymmetric import ec, ed25519

import esphome.codegen as cg
from esphome.components import network, socket, uart
from esphome.components.esp32 import (
    VARIANT_ESP32C2,
    add_idf_component,
    add_idf_sdkconfig_option,
    only_on_variant,
    request_tls,
    set_idf_sdkconfig_default,
)
from esphome.components.socket import SocketType
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PORT, CONF_UART_ID
from esphome.core import CORE, core_data_accessor
import esphome.final_validate as fv
from esphome.helpers import fnv1_hash
from esphome.types import ConfigType

CODEOWNERS = ["@candrews"]
DEPENDENCIES = ["network", "uart"]
DOMAIN = "uart_ssh"
AUTO_LOAD = ["socket"]
MULTI_CONF = True

CONF_AUTHORIZED_KEYS = "authorized_keys"
CONF_HOST_KEY_TYPE = "host_key_type"
CONF_UART_SSH_ID = "uart_ssh_id"

# Keep in sync with esphome/idf_component.yml. wolfSSL's registry release is 5.9.6 with two ESP32 fixes.
WOLFSSL_VERSION = "5.9.6~1"
WOLFSSH_VERSION = "1.6.0"

uart_ssh_ns = cg.esphome_ns.namespace("uart_ssh")
UartSsh = uart_ssh_ns.class_("UartSsh", cg.Component, uart.UARTDevice)
HostKeyType = uart_ssh_ns.enum("HostKeyType", is_class=True)
# Each supported key type's curve, by its name in the key data (ECDSA only).
KEY_TYPES: dict[str, tuple[str, ec.EllipticCurve] | None] = {
    "ssh-ed25519": None,
    "ecdsa-sha2-nistp384": ("nistp384", ec.SECP384R1()),
    "ecdsa-sha2-nistp521": ("nistp521", ec.SECP521R1()),
}
HOST_KEY_TYPES = {
    "ssh-ed25519": HostKeyType.HOST_KEY_TYPE_ED25519,
    "ecdsa-sha2-nistp384": HostKeyType.HOST_KEY_TYPE_ECDSA_NISTP384,
    "ecdsa-sha2-nistp521": HostKeyType.HOST_KEY_TYPE_ECDSA_NISTP521,
}


def _is_ecdsa(key_type: str) -> bool:
    return KEY_TYPES[key_type] is not None


@dataclass
class UartSshData:
    # The library setup covers the keys of every entry, so it runs once.
    wolfssh_added: bool = False


_get_data = core_data_accessor(DOMAIN, UartSshData)


def _read_ssh_string(blob: bytes, offset: int) -> tuple[bytes, int]:
    """Read an SSH string: a big endian uint32 length, then the bytes."""
    if offset + 4 > len(blob):
        raise cv.Invalid("The key data is truncated")
    length = int.from_bytes(blob[offset : offset + 4], "big")
    end = offset + 4 + length
    if end > len(blob):
        raise cv.Invalid("The key data is truncated")
    return blob[offset + 4 : end], end


def decode_authorized_key(line: str) -> bytes:
    """Check an OpenSSH .pub line, "type base64 [comment]", and return the key blob."""
    parts = line.split(None, 2)
    if len(parts) < 2:
        raise cv.Invalid(
            "An authorized key is a line of the form 'ssh-ed25519 AAAA... comment'"
        )
    key_type, data = parts[0], parts[1]
    if key_type not in KEY_TYPES:
        raise cv.Invalid(
            f"Unsupported key type '{key_type}'. Supported: {', '.join(KEY_TYPES)}"
        )
    try:
        blob = binascii.a2b_base64(data, strict_mode=True)
    except binascii.Error as err:
        raise cv.Invalid(f"The key data is not valid base64: {err}") from err
    name, offset = _read_ssh_string(blob, 0)
    if name != key_type.encode():
        found = name.decode(errors="replace")
        raise cv.Invalid(f"The key data is a '{found}' key, not '{key_type}'")
    if curve := KEY_TYPES[key_type]:
        name, offset = _read_ssh_string(blob, offset)
        if name != curve[0].encode():
            raise cv.Invalid(f"The key data is not on curve {curve[0]}")
    key, offset = _read_ssh_string(blob, offset)
    try:
        if curve is None:
            ed25519.Ed25519PublicKey.from_public_bytes(key)
        elif key[:1] != b"\x04":
            # SSH keys hold uncompressed points.
            raise ValueError
        else:
            ec.EllipticCurvePublicKey.from_encoded_point(curve[1], key)
    except ValueError as err:
        raise cv.Invalid(f"The key data is not a valid {key_type} public key") from err
    if offset != len(blob):
        raise cv.Invalid("The key data has trailing bytes")
    return blob


def validate_authorized_key(value: object) -> str:
    # Kept as text, so the validated config can be printed and read back.
    line = cv.string_strict(value).strip()
    decode_authorized_key(line)
    return line


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(UartSsh),
            cv.Required(CONF_UART_ID): cv.use_id(uart.UARTComponent),
            cv.Optional(CONF_PORT, default=22): cv.port,
            cv.Required(CONF_AUTHORIZED_KEYS): cv.All(
                cv.ensure_list(validate_authorized_key),
                cv.Length(min=1),
            ),
            cv.Optional(CONF_HOST_KEY_TYPE, default="ecdsa-sha2-nistp384"): cv.enum(
                HOST_KEY_TYPES
            ),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    cv.only_on_esp32,
    # wolfSSL's settings.h stops an Arduino build: "Found both ESPIDF and ARDUINO".
    cv.only_with_framework("esp-idf"),
    # wolfSSL's ESP-IDF settings leave ECC out on the ESP32-C2.
    only_on_variant(unsupported=[VARIANT_ESP32C2]),
    network.require_ipv4(DOMAIN),
    socket.consume_sockets(1, DOMAIN, SocketType.TCP_LISTEN),
    socket.consume_sockets(1, DOMAIN),
)


def _final_validate(config: ConfigType) -> None:
    # Only built and tested with the native ESP-IDF build.
    if not CORE.using_toolchain_esp_idf:
        raise cv.Invalid(f"{DOMAIN} requires the native ESP-IDF build")
    # The session task waits on its socket, which the raw lwIP implementation cannot do.
    full_config = fv.full_config.get()
    if (
        full_config.get(socket.DOMAIN, {}).get(socket.CONF_IMPLEMENTATION)
        == socket.IMPLEMENTATION_LWIP_TCP
    ):
        raise cv.Invalid(
            f"{DOMAIN} requires the bsd_sockets or lwip_sockets socket implementation"
        )
    uart.claim_exclusive(config, DOMAIN)
    # Two entries on one port cannot both serve it.
    data = full_config.data.setdefault(DOMAIN, {})
    ports = data.setdefault(CONF_PORT, set())
    if (port := config[CONF_PORT]) in ports:
        raise cv.Invalid(
            f"Port {port} is already the port of another {DOMAIN} entry", [CONF_PORT]
        )
    ports.add(port)


FINAL_VALIDATE_SCHEMA = _final_validate


def _encode_authorized_keys(keys: list[str]) -> list[int]:
    """Concatenate the key blobs, each as an SSH string."""
    out = bytearray()
    for blob in map(decode_authorized_key, keys):
        out += len(blob).to_bytes(4, "big")
        out += blob
    return list(out)


def crypto_build_flags(key_types: set[str]) -> list[str]:
    """WolfSSL and wolfSSH flags that build only the key types in use.

    X25519, alone and with ML-KEM, is the key exchange of every build; ECDH comes only with an ECDSA key's curve.
    SP math: 2.5 to 4 times faster on an ESP32-S3, about 7 KB per curve, constant time.
    """
    flags = [
        "-DWOLFSSL_SP_MATH_ALL",
        "-DWOLFSSL_HAVE_SP_ECC",
        # Not every curve wolfCrypt has.
        "-DECC_USER_CURVES",
        "-DWOLFSSL_SP_NO_256",
        # Nothing uses these.
        "-DNO_MD5",
        "-DNO_SHA",
    ]
    if any(map(_is_ecdsa, key_types)):
        flags.append("-DNO_ECC256")
    else:
        # wolfCrypt does not build without a curve, so P-256 stays; nothing refers to it and the linker drops it.
        flags += ["-DWOLFSSH_NO_ECDSA", "-DWOLFSSH_NO_ECDH"]
    if "ecdsa-sha2-nistp384" in key_types:
        # The bundled settings only enable P-256.
        flags += ["-DHAVE_ECC384", "-DWOLFSSL_SP_384"]
    if "ecdsa-sha2-nistp521" in key_types:
        flags += ["-DHAVE_ECC521", "-DWOLFSSL_SP_521"]
    else:
        # The size of every big number, in RAM; the default leaves room for P-521.
        flags.append("-DSP_INT_BITS=384")
    if "ssh-ed25519" in key_types:
        # wolfSSH only uses ed25519 keys with the streaming verify API.
        flags.append("-DWOLFSSL_ED25519_STREAMING_VERIFY")
    return flags


def _add_wolfssh() -> None:
    add_idf_component(name="wolfssl/wolfssl", ref=WOLFSSL_VERSION)
    add_idf_component(name="wolfssl/wolfssh", ref=WOLFSSH_VERSION)
    # Its default, ~/workspace/wolfssl, would replace the component's sources with any checkout found there.
    set_idf_sdkconfig_default("CONFIG_CUSTOM_SETTING_WOLFSSL_ROOT", "")
    # The wolfSSL component requires esp-tls, which turns mbedTLS TLS on; keep the trim consistent.
    request_tls()
    add_idf_sdkconfig_option("CONFIG_ESP_ENABLE_WOLFSSH", True)
    # The flags reach every source, so they cover the keys of every uart_ssh entry.
    host_key_types = {conf[CONF_HOST_KEY_TYPE] for conf in CORE.config[DOMAIN]}
    if "ssh-ed25519" in host_key_types:
        cg.add_define("USE_UART_SSH_HOST_KEY_ED25519")
    if any(map(_is_ecdsa, host_key_types)):
        cg.add_define("USE_UART_SSH_HOST_KEY_ECDSA")
    key_types = host_key_types | {
        line.split(None, 1)[0]
        for conf in CORE.config[DOMAIN]
        for line in conf[CONF_AUTHORIZED_KEYS]
    }
    for flag in crypto_build_flags(key_types):
        cg.add_build_flag(flag)
    cg.add_build_flag("-DWOLFCRYPT_ONLY")
    # The bundled settings turn on wolfSSH's terminal code, which reads the device's own termios; a server bridging a
    # UART has none to read.
    cg.add_build_flag("-DNO_TERMIOS")
    cg.add_build_flag("-DNO_RSA")
    # Post-quantum key exchange: mlkem768x25519-sha256, OpenSSH's default. The NIST-curve hybrids are left out: OpenSSH
    # offers neither, and the P-256 one would run the slower generic code. ML-KEM-1024 stays in, unused: the bundled
    # settings define WOLFSSL_KYBER1024, and wolfSSL then fails to build with ML-KEM-1024 left out.
    add_idf_sdkconfig_option("CONFIG_ESP_WOLFSSL_ENABLE_MLKEM", True)
    for flag in (
        "WOLFSSL_NO_ML_KEM_512",
        "WOLFSSH_NO_NISTP256_MLKEM768_SHA256",
        "WOLFSSH_NO_NISTP384_MLKEM1024_SHA384",
    ):
        cg.add_build_flag(f"-D{flag}")
    add_idf_sdkconfig_option("CONFIG_WOLFSSL_ALLOW_TLS13", False)
    add_idf_sdkconfig_option("CONFIG_WOLFSSL_HAVE_ALPN", False)
    add_idf_sdkconfig_option("CONFIG_WOLFSSL_HAVE_TLS_EXTENSIONS", False)
    # Its stack size check only matters for RSA.
    add_idf_sdkconfig_option("CONFIG_ESP_WOLFSSL_NO_STACK_SIZE_BUILD_WARNING", True)
    # wolfCrypt's hardware code skips ESP-IDF's crypto locks and does not build on ESP-IDF 6.
    for flag in (
        "NO_ESP32_CRYPT",
        "NO_WOLFSSL_ESP32_CRYPT_HASH",
        "NO_WOLFSSL_ESP32_CRYPT_AES",
        "NO_WOLFSSL_ESP32_CRYPT_RSA_PRI",
    ):
        cg.add_build_flag(f"-D{flag}")


async def to_code(config: ConfigType) -> None:
    var = await uart.new_uart_component(config)
    socket.require_tcp_listener()
    cg.add(var.set_port(config[CONF_PORT]))

    keys = _encode_authorized_keys(config[CONF_AUTHORIZED_KEYS])
    keys_id = cg.unique_global_id(f"{config[CONF_ID]}_authorized_keys", cg.uint8)
    keys_arr = cg.progmem_array(keys_id, cg.ArrayInitializer(*keys))
    cg.add(var.set_authorized_keys(keys_arr, len(keys)))
    cg.add(var.set_host_key_type(config[CONF_HOST_KEY_TYPE]))
    # Named by the UART id, which the user always writes, so entries never swap keys.
    cg.add(
        var.set_host_key_hash(fnv1_hash(f"{DOMAIN}_host_key_{config[CONF_UART_ID]}"))
    )

    if not (data := _get_data()).wolfssh_added:
        data.wolfssh_added = True
        _add_wolfssh()
