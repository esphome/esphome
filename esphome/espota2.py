from __future__ import annotations

from collections.abc import Callable
import contextlib
import enum
import gzip
import hashlib
import io
import logging
from pathlib import Path
import secrets
import socket
import time
from typing import Any, Literal

from esphome.const import (
    CONF_ESPHOME,
    CONF_OTA,
    CONF_PLATFORM,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import EsphomeError
from esphome.helpers import ProgressBar, resolve_ip_address
from esphome.types import ConfigType

# The esphome OTA platform's default port on each target platform
DEFAULT_OTA_PORTS: dict[str, int] = {
    PLATFORM_ESP8266: 8266,
    PLATFORM_ESP32: 3232,
    PLATFORM_RP2: 2040,
    PLATFORM_BK72XX: 8892,
    PLATFORM_LN882X: 8820,
    PLATFORM_RTL87XX: 8892,
    PLATFORM_HOST: 8082,
}

OTA_TYPE_UPDATE_APP = 0x00
OTA_TYPE_UPDATE_PARTITION_TABLE = 0x01
OTA_TYPE_UPDATE_BOOTLOADER = 0x02
OTA_TYPE_UPDATE_APP_DELTA = 0x03

RESPONSE_OK = 0x00
RESPONSE_REQUEST_AUTH = 0x01
RESPONSE_REQUEST_SHA256_AUTH = 0x02

RESPONSE_HEADER_OK = 0x40
RESPONSE_AUTH_OK = 0x41
RESPONSE_UPDATE_PREPARE_OK = 0x42
RESPONSE_BIN_MD5_OK = 0x43
RESPONSE_RECEIVE_OK = 0x44
RESPONSE_UPDATE_END_OK = 0x45
RESPONSE_SUPPORTS_COMPRESSION = 0x46
RESPONSE_CHUNK_OK = 0x47
RESPONSE_FEATURE_FLAGS = 0x48

RESPONSE_ERROR_MAGIC = 0x80
RESPONSE_ERROR_UPDATE_PREPARE = 0x81
RESPONSE_ERROR_AUTH_INVALID = 0x82
RESPONSE_ERROR_WRITING_FLASH = 0x83
RESPONSE_ERROR_UPDATE_END = 0x84
RESPONSE_ERROR_INVALID_BOOTSTRAPPING = 0x85
RESPONSE_ERROR_WRONG_CURRENT_FLASH_CONFIG = 0x86
RESPONSE_ERROR_WRONG_NEW_FLASH_CONFIG = 0x87
RESPONSE_ERROR_ESP8266_NOT_ENOUGH_SPACE = 0x88
RESPONSE_ERROR_ESP32_NOT_ENOUGH_SPACE = 0x89
RESPONSE_ERROR_NO_UPDATE_PARTITION = 0x8A
RESPONSE_ERROR_MD5_MISMATCH = 0x8B
RESPONSE_ERROR_RP2040_NOT_ENOUGH_SPACE = 0x8C
RESPONSE_ERROR_SIGNATURE_INVALID = 0x8D
RESPONSE_ERROR_UNSUPPORTED_OTA_TYPE = 0x8E
RESPONSE_ERROR_PARTITION_TABLE_VERIFY = 0x8F
RESPONSE_ERROR_PARTITION_TABLE_UPDATE = 0x90
RESPONSE_ERROR_BOOTLOADER_VERIFY = 0x91
RESPONSE_ERROR_BOOTLOADER_UPDATE = 0x92
RESPONSE_ERROR_VERSION_DOWNGRADE = 0x93
RESPONSE_ERROR_ENCRYPTION_REQUIRED = 0x94
RESPONSE_ERROR_UPDATE_BUSY = 0x95
RESPONSE_ERROR_DELTA_BASE_MISMATCH = 0x96
RESPONSE_ERROR_DELTA_PATCH = 0x97
RESPONSE_ERROR_UNKNOWN = 0xFF

OTA_VERSION_1_0 = 1
OTA_VERSION_2_0 = 2

MAGIC_BYTES = [0x6C, 0x26, 0xF7, 0x5C, 0x45]

CLIENT_FEATURE_SUPPORTS_COMPRESSION = 0x01
CLIENT_FEATURE_SUPPORTS_SHA256_AUTH = 0x02
CLIENT_FEATURE_SUPPORTS_EXTENDED_PROTOCOL = 0x04
CLIENT_FEATURE_SUPPORTS_NOISE = 0x08
CLIENT_FEATURE_SUPPORTS_DEFLATE = 0x10
CLIENT_FEATURE_SUPPORTS_UDP = 0x20
SERVER_FEATURE_SUPPORTS_COMPRESSION = 0x01
SERVER_FEATURE_SUPPORTS_PARTITION_ACCESS = 0x02
SERVER_FEATURE_SUPPORTS_NOISE = 0x04
# Binding once offered: the device then expects the image size and a deflate stream
SERVER_FEATURE_SUPPORTS_DEFLATE = 0x08
SERVER_FEATURE_SUPPORTS_UDP = 0x10
SERVER_FEATURE_SUPPORTS_DELTA = 0x20

# Wire constant: the deflate bit promises a 4 KB window (OTA_INFLATE_WINDOW_SIZE)
DEFLATE_WINDOW_BITS = 12

# Asks for deflate in place of CLIENT_FEATURE_SUPPORTS_DEFLATE for an RTL8710B
# image. 2026.10 firmware does not know it: there an upstream issue corrupts a
# deflate upload into OTA2 and makes it the boot image (esphome#22012)
CLIENT_FEATURE_SUPPORTS_DEFLATE_RTL8710B = 0x40
_UF2_MAGIC_HEAD = (0x0A324655).to_bytes(4, "little") + (0x9E5D5157).to_bytes(
    4, "little"
)
_UF2_FAMILY_RTL8710B = 0x22E0D6FC
RTL8710B_DEFLATE_NOTICE = (
    "Uploading uncompressed, so this OTA takes longer: the device did not accept "
    "a compressed upload. On RTL8710B this is expected while it runs ESPHome "
    "2026.10, because of an upstream issue "
    "(https://github.com/esphome/esphome/issues/22012); once this update is "
    "installed, later OTAs are compressed again."
)


def _is_rtl8710b_image(image: bytes) -> bool:
    """Whether the image is a LibreTiny UF2 for the RTL8710B (AmebaZ)."""
    return (
        len(image) >= 32
        and image[:8] == _UF2_MAGIC_HEAD
        and int.from_bytes(image[8:12], "little") & 0x2000 != 0
        and int.from_bytes(image[28:32], "little") == _UF2_FAMILY_RTL8710B
    )


NOISE_FRAME_INDICATOR = 0x01
NOISE_HANDSHAKE_OK = 0x00
# The device decrypts frames in its transfer buffer (OTA_BUFFER_SIZE, sized
# as this plus the 16-byte ChaCha20-Poly1305 MAC). 1024 divides the 8192-byte
# upload block exactly, so blocks tile into full frames with no runt.
NOISE_MAX_PLAINTEXT = 1024
# Wire contract: the device sends exactly this reject reason for a bad MAC
NOISE_MAC_FAILURE_REASON = "Handshake MAC failure"
NOISE_PROLOGUE_INIT = b"NoiseOTAInit"

# OTA types this client knows how to send. Future PRs that add bootloader/partition
# updates extend this set. Anything outside the set is rejected up front so callers
# of perform_ota/run_ota get a clear error instead of a post-auth 0x8E from the device.
_SUPPORTED_OTA_TYPES: frozenset[int] = frozenset(
    {
        OTA_TYPE_UPDATE_APP,
        OTA_TYPE_UPDATE_PARTITION_TABLE,
        OTA_TYPE_UPDATE_BOOTLOADER,
        OTA_TYPE_UPDATE_APP_DELTA,
    }
)

UPLOAD_BLOCK_SIZE = 8192
# Sizes on the wire are 4 bytes MSB first
SIZE_FIELD_BYTES = 4
COMPRESS_LEVEL = 9
UPLOAD_BUFFER_SIZE = UPLOAD_BLOCK_SIZE * 8

# Flaky Wi-Fi links often drop the first OTA attempt, and the device may need time
# to clean up a half-open connection (its handshake watchdog runs at 60s) before it
# accepts a new one, so wait between attempts instead of failing the upload outright.
# Every resolved address is tried once, and this many extra attempts are shared
# across the addresses on top of that.
EXTRA_UPLOAD_ATTEMPTS = 4
# Once a connection has reached the device, a lossy link (not a dead device) is
# the likely cause, so keep trying like an API reconnect would
EXTRA_UPLOAD_ATTEMPTS_REACHED = 8
UPLOAD_RETRY_DELAY = 5.0
# A SYN getting through is the cheap step; an unreachable address still fails fast
CONNECT_TIMEOUT = 20.0
# Handshake waits; as patient as an API connect on a lossy link, and matching the
# device's OTA_SOCKET_TIMEOUT_HANDSHAKE
SETUP_TIMEOUT = 60.0
# Data phase timeout; must stay longer than the device's OTA_SOCKET_TIMEOUT_DATA
# (105 s) so a stalled session is gone before a retry, and long enough for lwIP
# to get a lost chunk ack through after the retransmit run seen in practice
DATA_PHASE_TIMEOUT = 160.0

# UDP data phase; wire format in ota_esphome_udp.cpp
UDP_MSG_DATA = 0x01
UDP_MSG_PING = 0x02
UDP_MSG_PROBE = 0x03
UDP_FLAG_COMMITTED = 0x80
UDP_MSG_ACK = 0x40
UDP_HEADER_SIZE = 9
UDP_ACK_HEADER_SIZE = 12
# A 1280-byte Thread IPv6 packet minus the IPv6, UDP, and OTA headers
UDP_MAX_PAYLOAD = 1280 - 40 - 8 - UDP_HEADER_SIZE
# Messages the device queues unconsumed (UDP_WINDOW in ota_esphome.h); as many
# as TCP's window holds, so UDP costs the device no more memory than TCP
UDP_WINDOW = 4
# Probe this long before falling back to TCP, enough to ride out a radio busy
# with BLE; the device waits 80 s
UDP_PROBE_TIMEOUT = 15.0
UDP_PROBE_INTERVAL = 0.1
# Resend timeout bounds around srtt + 4 * rttvar; random loss never grows it
UDP_RESEND_INITIAL = 0.5
UDP_RESEND_MIN = 0.2
UDP_RESEND_MAX = 2.0
# Acks still asking for the head after later messages arrived; resend it once
UDP_DUP_ACKS = 2
# Progress acks in a row with no round trip to time: the link is slower than
# the resend timer, so back it off (random loss still yields samples)
UDP_UNTIMED_ACKS = 8
# Refusals in a row with no ACK between: the device's UDP port is closed
UDP_REFUSALS = 3
UDP_FALLBACK = b"\x00"
# The UDP format this client speaks; devices decline values they do not know
UDP_REQUEST = b"\x01"
# A plain handshake exchange slower than this hid a retransmit (the device's
# lwIP waits about a second before resending); UDP is used from then on
UDP_SLOW_EXCHANGE = 0.75
# getsockopt(IPPROTO_TCP) option, size, offset and format of the retransmit
# count: tcp_info.tcpi_total_retrans (Linux), tcp_connection_info.
# tcpi_txretransmitbytes (macOS)
_TCP_RETRANS_OPTION = {"linux": (11, 104, 100, "I"), "darwin": (0x106, 80, 72, "Q")}

_LOGGER = logging.getLogger(__name__)

# Authentication method lookup table: response -> (hash_func, nonce_size, name)
_AUTH_METHODS: dict[int, tuple[Callable[..., Any], int, str]] = {
    RESPONSE_REQUEST_SHA256_AUTH: (hashlib.sha256, 64, "SHA256"),
    RESPONSE_REQUEST_AUTH: (hashlib.md5, 32, "MD5"),
}
_AUTH_ANSWERS = (*_AUTH_METHODS, RESPONSE_AUTH_OK)

# Error response code -> human-readable message (without the "Error: " prefix; check_error()
# prepends it uniformly). Looked up by check_error() to translate a single byte from the device
# into an OTAError. Add new error codes here rather than extending the if-chain in check_error().
_ERROR_MESSAGES: dict[int, str] = {
    RESPONSE_ERROR_MAGIC: "Invalid magic byte",
    RESPONSE_ERROR_UPDATE_PREPARE: (
        "Couldn't prepare flash memory for update. Is the binary too big? "
        "Please try restarting the ESP."
    ),
    RESPONSE_ERROR_AUTH_INVALID: "Authentication invalid. Is the password correct?",
    RESPONSE_ERROR_WRITING_FLASH: (
        "Writing OTA data to flash memory failed. See USB logs for more information."
    ),
    RESPONSE_ERROR_UPDATE_END: (
        "Finishing update failed. See the MQTT/USB logs for more information."
    ),
    RESPONSE_ERROR_INVALID_BOOTSTRAPPING: (
        "Please press the reset button on the ESP. A manual reset is "
        "required on the first OTA-Update after flashing via USB."
    ),
    RESPONSE_ERROR_WRONG_CURRENT_FLASH_CONFIG: (
        "ESP has been flashed with wrong flash size. Please choose the "
        "correct 'board' option (esp01_1m always works) and then flash over USB."
    ),
    RESPONSE_ERROR_WRONG_NEW_FLASH_CONFIG: (
        "ESP does not have the requested flash size (wrong board). Please "
        "choose the correct 'board' option (esp01_1m always works) and try "
        "uploading again."
    ),
    RESPONSE_ERROR_ESP8266_NOT_ENOUGH_SPACE: (
        "ESP does not have enough space to store OTA file. Please try "
        "flashing a minimal firmware (remove everything except ota)"
    ),
    RESPONSE_ERROR_ESP32_NOT_ENOUGH_SPACE: (
        "The OTA partition on the ESP is too small. ESPHome needs to resize "
        "this partition. Please flash over USB or update the partition table "
        "over the air."
    ),
    RESPONSE_ERROR_NO_UPDATE_PARTITION: (
        "The device could not find a partition to update. If a partition "
        "table update failed since the device last started, do not restart "
        "it: retry that update first. Otherwise restart the device and try "
        "again; if that does not help, flash it over USB."
    ),
    RESPONSE_ERROR_MD5_MISMATCH: (
        "Application MD5 code mismatch. Please try again "
        "or flash over USB with a good quality cable."
    ),
    RESPONSE_ERROR_SIGNATURE_INVALID: (
        "Firmware signature verification failed. The firmware was not signed "
        "with the correct key. Ensure the signing key matches the one used to build "
        "the firmware currently running on the device."
    ),
    RESPONSE_ERROR_UNSUPPORTED_OTA_TYPE: (
        "The requested OTA type is not supported by the device."
    ),
    RESPONSE_ERROR_PARTITION_TABLE_VERIFY: (
        "The partition table update could not be verified. No changes were "
        "made to the flash content. Check the logs for more information and retry."
    ),
    RESPONSE_ERROR_PARTITION_TABLE_UPDATE: (
        "An error occurred while updating the partition table. The device is now "
        "in a degraded state and may not be able to boot. Open the logs and retry "
        "the partition table update without rebooting the device. If the device "
        "fails to boot, recover it via a serial flash."
    ),
    RESPONSE_ERROR_BOOTLOADER_VERIFY: (
        "The bootloader update could not be verified. No changes were "
        "made to the bootloader. Check the logs for more information and retry."
    ),
    RESPONSE_ERROR_BOOTLOADER_UPDATE: (
        "An error occurred while updating the bootloader. The device is now "
        "in a degraded state and may not be able to boot. Open the logs and retry "
        "the bootloader update without rebooting the device. If the device "
        "fails to boot, recover it via a serial flash."
    ),
    RESPONSE_ERROR_VERSION_DOWNGRADE: (
        "The device rejected the update because it has OTA downgrade protection "
        "enabled: the new firmware's version must be newer than the version the "
        "device is currently running."
    ),
    RESPONSE_ERROR_ENCRYPTION_REQUIRED: (
        "The device requires an encrypted OTA connection but this upload has no "
        "encryption key. Add 'encryption:' to the 'ota: platform: esphome' section "
        "of the YAML, give the key with --prompt-ota-key or ESPHOME_OTA_KEY when "
        "uploading without one, or update your esphome installation if it "
        "predates OTA encryption."
    ),
    RESPONSE_ERROR_DELTA_BASE_MISMATCH: (
        "The delta patch was made for another firmware than the one the device runs. "
        "Upload the full image, or make the patch from the firmware the device runs."
    ),
    RESPONSE_ERROR_DELTA_PATCH: (
        "The device could not apply the delta patch. Nothing was switched; upload the full image."
    ),
    RESPONSE_ERROR_UPDATE_BUSY: (
        "The device is busy with another update that writes to its flash. "
        "Wait for it to finish, then retry."
    ),
    RESPONSE_ERROR_UNKNOWN: "Unknown error from ESP",
}


class OTAError(EsphomeError):
    pass


class OTADeltaRefused(OTAError):
    """The device cannot take this delta patch; the full image can still be sent."""


class OTANetworkError(OTAError):
    """Network-level OTA failure (timeout, reset, closed connection); retrying may succeed."""


class OTAKeyRejected(OTAError):
    """The Noise handshake failed on the key; another key may succeed."""


class OTAEncryptionNotOffered(OTAError):
    """A key is configured but the device cannot encrypt."""


class ProbeResult(enum.Enum):
    """What probe_ota_key found; only ACCEPTED means the device runs the key."""

    ACCEPTED = "accepted"
    REJECTED = "rejected"  # the device runs another key
    NOT_OFFERED = "not offered"  # the device cannot encrypt
    DEVICE_ERROR = "device error"  # answered, but not about the key
    UNREACHABLE = "unreachable"  # no answer at all

    def __bool__(self) -> bool:
        return self is ProbeResult.ACCEPTED


_PROBE_ANSWERS = (
    (OTAKeyRejected, ProbeResult.REJECTED),
    (OTAEncryptionNotOffered, ProbeResult.NOT_OFFERED),
)


def esphome_ota_items(config: ConfigType) -> list[ConfigType]:
    """The esphome ota entries; a raw ``ota:`` may be a mapping, not a list."""
    ota = config.get(CONF_OTA) or []
    items = [ota] if isinstance(ota, dict) else ota
    return [
        item
        for item in items
        if isinstance(item, dict) and item.get(CONF_PLATFORM) == CONF_ESPHOME
    ]


# Uploader side options under `ota: encryption:`; the ota component imports
# the names so the upload path never loads the component module
CONF_ALLOW_PLAINTEXT_UPLOAD = "allow_plaintext_upload"
CONF_OLD_KEY = "old_key"
# Uploader side options of the esphome OTA platform, read by the delta upload
CONF_ALLOW_DELTA = "allow_delta"
CONF_DELTA_BASE = "delta_base"
ENCRYPTION_NOT_OFFERED_ADVICE = (
    "Refusing to send the image in plaintext. The running firmware predates "
    "ESPHome 2026.9.0 or has no 'api: encryption: key'. With an api key, install "
    "once without the 'ota: encryption:' block (that build offers encryption), "
    f"then restore it; otherwise set '{CONF_ALLOW_PLAINTEXT_UPLOAD}: true' under "
    "'ota: encryption:' for this one install, or flash by serial or the "
    "web_server OTA platform."
)
ALLOW_PLAINTEXT_UPLOAD_NOTICE = (
    f"'{CONF_ALLOW_PLAINTEXT_UPLOAD}' is set; expected once, on the install that "
    "migrates a device which never encrypted. If this device encrypted before, "
    "something on the network stripped the offer: remove the option and check "
    "the network."
)
# Logged only once the device is seen encrypting, so the migration install
# itself is never nagged and the user learns exactly when removal is safe
ALLOW_PLAINTEXT_UPLOAD_REMOVE_WARNING = f"""
******************************************************************
*  This device offers OTA encryption and accepted the key, so
*  '{CONF_ALLOW_PLAINTEXT_UPLOAD}' under 'ota: encryption:' has done
*  its job. Remove it from the configuration now, together with
*  any 'password:' on that block: leaving the option in place lets
*  an attacker on the network strip the encryption offer and
*  downgrade a future upload to plaintext.
******************************************************************"""

# Remove before 2027.3.0
PLAINTEXT_FALLBACK_NOTICE = (
    "A device with an api encryption key offers encryption after this "
    "install; add 'encryption:' under 'ota: platform: esphome' to require it. "
    "This plaintext fallback is removed in 2027.3.0."
)


OLD_KEY_REMOVE_NOTICE = (
    "Once the device has booted this firmware it runs the current key; remove "
    f"'{CONF_OLD_KEY}' from 'ota: encryption:'"
)


class _EncryptionAttempt:
    """The key an upload tries, the previous key to retry with once, and
    (until 2027.3.0) whether it may fall back to plaintext."""

    def __init__(
        self, noise_psk: str | None, plaintext_fallback: bool, old_noise_psk: str | None
    ) -> None:
        self.noise_psk = noise_psk
        self.old_noise_psk = old_noise_psk
        self.tried_old_key = False
        self.plaintext_fallback = plaintext_fallback
        self.handshake_faults = 0

    def retry_with_old_key(self) -> bool:
        """Swap in the previous key once; the device may not run the new one yet."""
        if not self.old_noise_psk:
            return False
        _LOGGER.warning(
            "Device rejected the OTA encryption key; retrying with '%s'", CONF_OLD_KEY
        )
        self.noise_psk = self.old_noise_psk
        self.old_noise_psk = None
        self.tried_old_key = True
        return True

    # Remove before 2027.3.0
    def handshake_fault_falls_back(self) -> bool:
        self.handshake_faults += 1
        return self.plaintext_fallback and self.handshake_faults >= 2

    # Remove before 2027.3.0
    def downgrade(self, reason: str) -> None:
        _LOGGER.warning(
            "%s. Retrying in plaintext; a device that requires encryption "
            "refuses it. %s",
            reason,
            PLAINTEXT_FALLBACK_NOTICE,
        )
        self.noise_psk = None
        self.plaintext_fallback = False


class OTAUnknownDeviceError(OTAError):
    """The device's generic error; during a UDP upload it most likely got no data."""


class OTADataNetworkError(OTANetworkError):
    """A network failure in the data phase; the next attempt switches transport."""

    def __init__(self, message: str, transport: Literal["tcp", "udp"]) -> None:
        super().__init__(message)
        self.transport = transport


# Remove before 2027.3.0: only the fallback decision needs this distinction
class OTAHandshakeNetworkError(OTANetworkError):
    """A transport failure inside the noise handshake; retrying encrypted may succeed."""


def _committed_error(err: OTANetworkError) -> OTAError:
    """Wrap a network failure that happened once the device had the full image.

    Past that point the device commits and reboots on its own, so the failure
    must not be retried; a re-upload could flash a device that already updated.
    """
    return OTAError(
        f"{err} (the device may have already committed the update and "
        f"be rebooting; check whether it comes back with the new "
        f"firmware before uploading again)"
    )


def recv_decode(
    sock: socket.socket, amount: int, decode: bool = True
) -> bytes | list[int]:
    """Receive data from socket and optionally decode to list of integers.

    :param sock: Socket to receive data from.
    :param amount: Number of bytes to receive.
    :param decode: If True, convert bytes to list of integers, otherwise return raw bytes.
    :return: List of integers if decode=True, otherwise raw bytes.
    """
    data = sock.recv(amount)
    if not decode:
        return data
    return list(data)


def receive_exactly(
    sock: socket.socket,
    amount: int,
    msg: str,
    expect: int | list[int] | None,
    decode: bool = True,
) -> list[int] | bytes:
    """Receive exactly the specified amount of data from socket with error checking.

    :param sock: Socket to receive data from.
    :param amount: Exact number of bytes to receive.
    :param msg: Description of what is being received for error messages.
    :param expect: Expected response code(s) for validation, None to skip validation.
    :param decode: If True, return list of integers, otherwise return raw bytes.
    :return: List of integers if decode=True, otherwise raw bytes.
    :raises OTAError: If receiving fails or response doesn't match expected.
    """
    data: list[int] | bytes = [] if decode else b""

    try:
        data += recv_decode(sock, 1, decode=decode)  # type: ignore[operator]
    except OSError as err:
        raise OTANetworkError(f"receiving {msg} response: {err}") from err

    try:
        check_error(data, expect)
    except OTAError as err:
        sock.close()
        # type(err) preserves OTANetworkError vs OTAError so callers can tell
        # retryable network failures from device-reported errors; subclasses
        # must accept a single message argument
        raise type(err)(f"receiving {msg}: {err}") from err

    while len(data) < amount:
        try:
            chunk = recv_decode(sock, amount - len(data), decode=decode)
        except OSError as err:
            raise OTANetworkError(f"receiving {msg}: {err}") from err
        if not chunk:
            raise OTANetworkError(
                f"receiving {msg}: device closed connection after "
                f"{len(data)} of {amount} bytes"
            )
        data += chunk  # type: ignore[operator]
    return data


def check_error(data: list[int] | bytes, expect: int | list[int] | None) -> None:
    """Check response data for error codes and validate against expected response.

    :param data: Response data from device (first byte is the response code).
    :param expect: Expected response code(s), None to skip validation.
    :raises OTAError: If an error code is detected or response doesn't match expected.
    """
    # Detect device errors and connection-closed cases regardless of `expect`. If we
    # only ran these checks when expect was set, error bytes returned during
    # accept-any-response reads (e.g. feature negotiation, auth nonces) would be
    # silently passed through and surface later as cryptic decode/timeout failures.
    if not data:
        raise OTANetworkError(
            "Device closed connection without responding. "
            "This may indicate the device ran out of memory, "
            "a network issue, or the connection was interrupted."
        )
    dat = data[0]
    error_msg = _ERROR_MESSAGES.get(dat)
    if dat in (RESPONSE_ERROR_DELTA_BASE_MISMATCH, RESPONSE_ERROR_DELTA_PATCH):
        raise OTADeltaRefused(error_msg)
    if dat == RESPONSE_ERROR_UNKNOWN:
        raise OTAUnknownDeviceError(error_msg)
    if error_msg is not None:
        raise OTAError(error_msg)
    if expect is None:
        return
    if not isinstance(expect, (list, tuple)):
        expect = [expect]
    if dat not in expect:
        raise OTAError(f"Unexpected response from ESP: 0x{data[0]:02X}")


def send_check(
    sock: socket.socket, data: list[int] | tuple[int, ...] | int | str | bytes, msg: str
) -> None:
    """Send data to socket with error handling.

    :param sock: Socket to send data to.
    :param data: Data to send (can be list/tuple of ints, single int, string, or bytes).
    :param msg: Description of what is being sent for error messages.
    :raises OTAError: If sending fails.
    """
    try:
        if isinstance(data, (list, tuple)):
            data = bytes(data)
        elif isinstance(data, int):
            data = bytes([data])
        elif isinstance(data, str):
            data = data.encode("utf8")

        sock.sendall(data)
    except OSError as err:
        raise OTANetworkError(f"sending {msg}: {err}") from err


def noise_handshake(psk: str, prologue: bytes) -> Any:
    """A fresh NNpsk0 initiator; a bad key or a missing noise stack raises here."""
    # Lazy: the noise stack is only imported for an encrypted upload
    try:
        from aioesphomeapi.noise import NoiseHandshake
    except ImportError as err:
        raise OTAError(
            "OTA encryption requires a newer aioesphomeapi; update your "
            "esphome installation (pip install -U esphome) and retry"
        ) from err
    try:
        return NoiseHandshake(psk, prologue)
    except ValueError as err:
        raise OTAError(f"Invalid OTA encryption key: {err}") from err


class NoiseSocketWrapper:
    """Runs the OTA session inside a Noise (ChaCha20-Poly1305) transport.

    Exposes the socket subset perform_ota uses. Frames are indicator 0x01,
    16-bit big-endian length, ciphertext; recv() drains one decrypted frame
    at a time, sendall() keeps control units in one frame and splits data
    at NOISE_MAX_PLAINTEXT.
    """

    def __init__(self, sock: socket.socket, psk: str, prologue: bytes) -> None:
        self._handshake = noise_handshake(psk, prologue)
        # Bound once; recv() must not import per frame
        from cryptography.exceptions import InvalidTag

        self._invalid_tag = InvalidTag
        self._sock = sock
        self._encrypt = None
        self._decrypt = None
        self._buffer = b""

    def use_transport(self, transport: UdpChannel) -> None:
        """Continue the session over another byte stream."""
        self._sock = transport

    # Only harmless socket controls pass through; byte-moving methods are
    # deliberately absent so plaintext cannot leak past the transport.
    def settimeout(self, timeout: float | None) -> None:
        self._sock.settimeout(timeout)

    def setsockopt(self, level: int, optname: int, value: int) -> None:
        self._sock.setsockopt(level, optname, value)

    def close(self) -> None:
        self._sock.close()

    def do_handshake(self) -> None:
        """Run the two-message NNpsk0 handshake and set up the transport ciphers."""
        try:
            self._send_frame(
                bytes([NOISE_HANDSHAKE_OK]) + self._handshake.write_message()
            )
            payload = self._recv_frame()
        except OSError as err:
            raise OTANetworkError(f"noise handshake: {err}") from err
        if not payload:
            raise OTANetworkError("Device closed connection during the noise handshake")
        if payload[0] != NOISE_HANDSHAKE_OK:
            reason = payload[1:].decode("utf-8", "replace")
            if reason == NOISE_MAC_FAILURE_REASON:
                raise OTAKeyRejected(
                    "Device rejected the handshake; is the OTA encryption key correct?"
                )
            raise OTAError(f"Device rejected the noise handshake: {reason}")
        try:
            self._handshake.read_message(payload[1:])
        except self._invalid_tag as err:
            raise OTAKeyRejected(
                "Noise handshake failed; is the OTA encryption key correct?"
            ) from err
        except ValueError as err:
            # An invalid curve point, rejected by cryptography during the DH;
            # the device is broken, not the key
            raise OTAError(f"Noise handshake failed: {err}") from err
        self._encrypt, self._decrypt = self._handshake.get_ciphers()

    def sendall(self, data: bytes) -> None:
        frames: list[bytes] = []
        for offset in range(0, len(data), NOISE_MAX_PLAINTEXT):
            ciphertext = self._encrypt.encrypt(
                data[offset : offset + NOISE_MAX_PLAINTEXT]
            )
            frames.append(self._frame_header(len(ciphertext)))
            frames.append(ciphertext)
        self._sock.sendall(b"".join(frames))

    def recv(self, amount: int) -> bytes:
        if not self._buffer:
            ciphertext = self._recv_frame()
            if not ciphertext:
                return b""  # connection closed at a frame boundary
            try:
                self._buffer = self._decrypt.decrypt(ciphertext)
            except self._invalid_tag as err:
                # Retryable: a fresh connection renegotiates the session
                raise OTANetworkError(
                    "Noise decryption failed (MAC mismatch); frame corrupted or tampered"
                ) from err
            if not self._buffer:
                # Reject MAC-only frames so b"" always means the peer closed
                raise OTANetworkError("Device sent an empty noise frame")
        data = self._buffer[:amount]
        self._buffer = self._buffer[amount:]
        return data

    @staticmethod
    def _frame_header(length: int) -> bytes:
        return bytes([NOISE_FRAME_INDICATOR, (length >> 8) & 0xFF, length & 0xFF])

    def _send_frame(self, payload: bytes) -> None:
        self._sock.sendall(self._frame_header(len(payload)) + payload)

    def _recv_frame(self) -> bytes:
        header = self._recv_exact(3, closed_ok=True)
        if not header:
            return b""  # connection closed at a frame boundary
        # A malformed frame is a broken transport, not a device error;
        # retryable so a fresh session is tried
        if header[0] != NOISE_FRAME_INDICATOR:
            raise OTANetworkError(f"Bad noise frame indicator 0x{header[0]:02X}")
        length = (header[1] << 8) | header[2]
        if length == 0:
            raise OTANetworkError("Device sent an empty noise frame")
        return self._recv_exact(length)

    def _recv_exact(self, amount: int, closed_ok: bool = False) -> bytes:
        data = b""
        while len(data) < amount:
            chunk = self._sock.recv(amount - len(data))
            if not chunk:
                if closed_ok and not data:
                    return b""
                raise OSError("connection closed inside a noise frame")
            data += chunk
        return data


class _UdpMessage:
    """One datagram of the UDP stream and its send history."""

    __slots__ = ("held", "last_send", "payload", "resend", "sends", "seq")

    def __init__(self, seq: int, payload: bytes) -> None:
        self.seq = seq
        self.payload = payload
        self.last_send = 0.0
        self.sends = 0
        self.resend = False  # duplicate acks asked for it
        self.held = False  # the device keeps it, waiting for an earlier one


class UdpChannel:
    """Byte stream over numbered UDP datagrams, standing in for the socket.

    The device acks every datagram on arrival and says how many it has room
    for; each is resent after TCP's srtt + 4 * rttvar, so loss slows the
    transfer instead of ending it. It backs off only while acks come back
    untimed, i.e. the link is slower than the timer, never on random loss.
    """

    def __init__(self, sock: socket.socket, token: bytes) -> None:
        self._sock = sock
        self._token = token
        self._timeout = DATA_PHASE_TIMEOUT
        self._next_seq = 0
        self._queue: list[_UdpMessage] = []  # not yet received, oldest first
        self._rx = bytearray()
        self._device_bytes = 0
        self._committed = False
        self._srtt: float | None = None
        self._rttvar = 0.0
        # Doubles while acks come back untimed, so a link slower than the
        # timer still yields messages sent once to time (Karn, RFC 6298)
        self._backoff = 1
        self._untimed = 0
        self._dup_acks = 0
        self._free = UDP_WINDOW  # the device's empty slots, as of its last ACK
        self._last_ping = 0.0
        self._last_progress = time.monotonic()
        self._sends = 0
        # Last socket error, e.g. refused once the device's socket is gone
        self._last_error: OSError | None = None
        self._refusals = 0

    def settimeout(self, timeout: float) -> None:
        self._timeout = timeout

    def setsockopt(self, level: int, optname: int, value: int) -> None:
        """TCP tuning does not apply."""

    def close(self) -> None:
        _LOGGER.debug(
            "UDP: %d messages in %d datagrams, smoothed RTT %.0f ms",
            self._next_seq,
            self._sends,
            (self._srtt or 0) * 1000,
        )
        self._sock.close()

    def probe(self) -> bool:
        """True once the device answers over UDP within UDP_PROBE_TIMEOUT."""
        deadline = time.monotonic() + UDP_PROBE_TIMEOUT
        try:
            while (now := time.monotonic()) < deadline:
                self._send(UDP_MSG_PROBE, 0, b"")
                self._receive(min(UDP_PROBE_INTERVAL, deadline - now))
                if self._committed:
                    return True
        except OTANetworkError:
            pass  # rejected, e.g. by a firewall
        return False

    def sendall(self, data: bytes) -> None:
        for offset in range(0, len(data), UDP_MAX_PAYLOAD):
            self._queue.append(
                _UdpMessage(self._next_seq, data[offset : offset + UDP_MAX_PAYLOAD])
            )
            self._next_seq = (self._next_seq + 1) & 0xFFFF
        # Return once everything is at least in flight, or the device spoke (an error)
        while len(self._queue) > UDP_WINDOW and not self._rx:
            self._pump()

    def pending(self) -> bool:
        """Whether the device sent bytes nobody has read yet."""
        return bool(self._rx)

    def recv(self, amount: int) -> bytes:
        while not self._rx:
            self._pump()
        data = bytes(self._rx[:amount])
        del self._rx[:amount]
        return data

    def flush(self, timeout: float) -> None:
        """Best effort: wait until the device has every message."""
        deadline = time.monotonic() + timeout
        with contextlib.suppress(OTANetworkError):
            while self._queue and time.monotonic() < deadline:
                self._pump()

    def _rto(self) -> float:
        if self._srtt is None:
            rto = UDP_RESEND_INITIAL
        else:
            rto = max(self._srtt + 4 * self._rttvar, UDP_RESEND_MIN)
        return min(rto * self._backoff, UDP_RESEND_MAX)

    def _send(self, msg_type: int, seq: int, payload: bytes) -> None:
        flags = UDP_FLAG_COMMITTED if self._committed else 0
        header = (
            bytes([msg_type | flags])
            + self._token
            + seq.to_bytes(2, "big")
            + (self._device_bytes & 0xFFFF).to_bytes(2, "big")
        )
        self._sends += 1
        try:
            self._sock.send(header + payload)
        except OSError as err:
            # A full buffer or ICMP error is just more loss, but worth reporting
            self._socket_error(err)

    def _pump(self) -> None:
        now = time.monotonic()
        if now - self._last_progress > self._timeout:
            reason = f" (last error: {self._last_error})" if self._last_error else ""
            raise OTANetworkError(
                f"no progress over UDP for {self._timeout:.0f}s{reason}"
            )
        rto = self._rto()
        wake = now + rto
        # At least the head, which doubles as the probe while the device is busy
        in_flight = self._queue[: max(self._free, 1)]
        for message in in_flight:
            if message.held:
                continue
            if message.sends == 0 or message.resend or now - message.last_send >= rto:
                message.last_send = now
                message.sends += 1
                message.resend = False
                self._send(UDP_MSG_DATA, message.seq, message.payload)
            wake = min(wake, message.last_send + rto)
        if all(message.held for message in in_flight):
            # Nothing to send: ask for the device's responses
            if now - self._last_ping >= rto:
                self._last_ping = now
                self._send(UDP_MSG_PING, 0, b"")
            wake = self._last_ping + rto
        self._receive(wake - now)

    def _receive(self, wait: float) -> None:
        import select

        # Wait for the first datagram, then drain whatever else arrived
        while select.select([self._sock], [], [], max(wait, 0))[0]:
            wait = 0
            try:
                data = self._sock.recv(2048)
            except OSError as err:
                self._socket_error(err)
                continue
            self._handle_ack(data)

    def _socket_error(self, err: OSError) -> None:
        if self._last_error is None or err.errno != self._last_error.errno:
            _LOGGER.debug("UDP socket error: %s", err)
        self._last_error = err
        # Windows reports the ICMP port unreachable as a reset
        if isinstance(err, (ConnectionRefusedError, ConnectionResetError)):
            self._refusals += 1
            if self._refusals >= UDP_REFUSALS:
                raise OTANetworkError(f"device closed its UDP port: {err}")

    def _sample_rtt(self, sample: float) -> None:
        # RFC 6298 smoothing
        self._backoff = 1
        self._untimed = 0
        if self._srtt is None:
            self._srtt, self._rttvar = sample, sample / 2
        else:
            self._rttvar = 0.75 * self._rttvar + 0.25 * abs(self._srtt - sample)
            self._srtt = 0.875 * self._srtt + 0.125 * sample

    def _handle_ack(self, data: bytes) -> None:
        if (
            len(data) < UDP_ACK_HEADER_SIZE
            or data[0] != UDP_MSG_ACK
            or data[1:5] != self._token
        ):
            return
        now = time.monotonic()
        self._committed = True
        self._refusals = 0
        received = int.from_bytes(data[5:7], "big")
        prompted = int.from_bytes(data[7:9], "big")
        self._free = data[11] >> 4
        if self._queue:
            head = self._queue[0].seq
            index = (prompted - head) & 0xFFFF
            # This datagram's own round trip; only from messages sent once (Karn)
            timed = index < len(self._queue) and self._queue[index].sends == 1
            if timed:
                self._sample_rtt(now - self._queue[index].last_send)
            done = (received - head) & 0xFFFF
            if 0 < done <= len(self._queue):
                del self._queue[:done]
                self._last_progress = now
                self._dup_acks = 0
                if not timed:
                    self._untimed += 1
                    if self._untimed >= UDP_UNTIMED_ACKS:
                        self._untimed = 0
                        if self._rto() < UDP_RESEND_MAX:
                            self._backoff *= 2
            elif done == 0 and self._queue[0].sends:
                # A later message arrived while the head is missing; resend it once
                self._dup_acks += 1
                if self._dup_acks == UDP_DUP_ACKS:
                    self._queue[0].resend = True
            # Rebuilt from every ACK, so a reordered one cannot leave a stale mark
            for k, message in enumerate(self._queue[:UDP_WINDOW]):
                message.held = (received + k - message.seq) & 0xFFFF == 0 and bool(
                    data[11] & (1 << k)
                )
        skip = (self._device_bytes - int.from_bytes(data[9:11], "big")) & 0xFFFF
        fresh = data[UDP_ACK_HEADER_SIZE + skip :]
        if skip <= len(data) - UDP_ACK_HEADER_SIZE and fresh:
            self._rx += fresh
            self._device_bytes += len(fresh)
            self._last_progress = now


def _tcp_retransmits(sock: socket.socket) -> int | None:
    """Segments this side retransmitted, where the OS reports it."""
    import struct
    import sys

    if (option := _TCP_RETRANS_OPTION.get(sys.platform)) is None:
        return None
    optname, size, offset, fmt = option
    try:
        info = sock.getsockopt(socket.IPPROTO_TCP, optname, size)
    except (OSError, TypeError):
        return None
    if len(info) < offset + struct.calcsize(fmt):
        return None
    return struct.unpack_from(fmt, info, offset)[0]


def _record_network_failure(
    last_failed: dict[Any, Literal["tcp", "udp"]], sa: Any, err: OTANetworkError
) -> None:
    """Note the transport that failed, so the next attempt to sa uses the other."""
    if isinstance(err, OTADataNetworkError):
        last_failed[sa] = err.transport
    else:
        # Before the data phase only the link looks lossy; a UDP failure
        # already recorded still means TCP comes next
        last_failed.setdefault(sa, "tcp")


def _loss_reason(
    tcp_sock: socket.socket,
    slowest_exchange: float,
    last_failed: Literal["tcp", "udp"] | None,
) -> str | None:
    """Why the data phase should use UDP; None keeps it on TCP.

    After a failed attempt the next one switches transport; the first attempt
    (last_failed None) measures the link instead.
    """
    if last_failed == "udp":
        # The probe can pass on a link that drops full size datagrams
        _LOGGER.info("UDP failed on the last attempt, trying TCP")
        return None
    if last_failed == "tcp":
        return "an earlier attempt failed"
    if slowest_exchange > UDP_SLOW_EXCHANGE:
        return f"a handshake reply took {slowest_exchange:.1f}s"
    if _tcp_retransmits(tcp_sock):
        return "TCP resent data during the handshake"
    return None


def _start_udp(
    sock: socket.socket | NoiseSocketWrapper,
    tcp_sock: socket.socket,
    loss_reason: str | None,
) -> UdpChannel | None:
    """Move the data phase to UDP; None keeps it on TCP."""
    # A clean link asks to stay on TCP
    send_check(
        sock, UDP_FALLBACK if loss_reason is None else UDP_REQUEST, "UDP request"
    )
    token = receive_exactly(sock, 4, "UDP token", None, decode=False)
    if loss_reason is None:
        _LOGGER.debug("Staying on TCP")
        return None
    _LOGGER.info("Link is lossy (%s), trying UDP", loss_reason)
    if token == bytes(4):
        _LOGGER.info("Device declined UDP, using TCP")
        return None
    udp_sock = socket.socket(tcp_sock.family, socket.SOCK_DGRAM)
    try:
        udp_sock.connect(tcp_sock.getpeername())
    except OSError as err:
        udp_sock.close()
        _LOGGER.info("UDP unavailable (%s), using TCP", err)
    else:
        channel = UdpChannel(udp_sock, token)
        if channel.probe():
            _LOGGER.info("Using UDP")
            return channel
        channel.close()
        _LOGGER.info("UDP blocked, using TCP")
    # Raw, outside any Noise frame: forging it only forces the TCP path
    send_check(tcp_sock, UDP_FALLBACK, "UDP fallback")
    return None


def _negotiate_session(
    sock: socket.socket,
    noise_psk: str | None,
    plaintext_fallback: bool = False,
    allow_plaintext_upload: bool = False,
    rtl8710b: bool = False,
) -> tuple[socket.socket | NoiseSocketWrapper, int, int, bool, float]:
    """Negotiate through the Noise handshake; returns the socket to go on with
    (wrapped once encrypted), version, features, extended and the slowest
    plaintext exchange in seconds."""
    # Enable nodelay, we need it for phase 1
    sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    exchange_start = time.monotonic()
    send_check(sock, MAGIC_BYTES, "magic bytes")

    _, version = receive_exactly(sock, 2, "version", RESPONSE_OK)
    slowest_exchange = time.monotonic() - exchange_start
    _LOGGER.debug("Device supports OTA version %s", version)
    supported_versions = (OTA_VERSION_1_0, OTA_VERSION_2_0)
    if version not in supported_versions:
        raise OTAError(
            f"Device uses unsupported OTA version {version}, this ESPHome supports {supported_versions}"
        )

    # Features - send both compression and SHA256 auth support
    features_to_send = (
        CLIENT_FEATURE_SUPPORTS_COMPRESSION
        | CLIENT_FEATURE_SUPPORTS_SHA256_AUTH
        | CLIENT_FEATURE_SUPPORTS_EXTENDED_PROTOCOL
        | CLIENT_FEATURE_SUPPORTS_DEFLATE
        | CLIENT_FEATURE_SUPPORTS_UDP
    )
    if rtl8710b:
        features_to_send &= ~CLIENT_FEATURE_SUPPORTS_DEFLATE
        features_to_send |= CLIENT_FEATURE_SUPPORTS_DEFLATE_RTL8710B
    if noise_psk:
        features_to_send |= CLIENT_FEATURE_SUPPORTS_NOISE
    exchange_start = time.monotonic()
    send_check(sock, features_to_send, "features")
    features = receive_exactly(
        sock,
        1,
        "features",
        None,  # Accept any response
    )[0]
    slowest_exchange = max(slowest_exchange, time.monotonic() - exchange_start)

    extended_proto = False
    if features == RESPONSE_FEATURE_FLAGS:
        extended_proto = True
        features = receive_exactly(
            sock,
            1,
            "feature flags",
            None,  # Accept any response
        )[0]
    elif features == RESPONSE_SUPPORTS_COMPRESSION:
        features = SERVER_FEATURE_SUPPORTS_COMPRESSION
    else:
        features = 0

    if noise_psk and not (extended_proto and features & SERVER_FEATURE_SUPPORTS_NOISE):
        # Remove before 2027.3.0: drop `or plaintext_fallback` and
        # PLAINTEXT_FALLBACK_NOTICE here; allow_plaintext_upload stays
        if allow_plaintext_upload or plaintext_fallback:
            # The running firmware cannot encrypt; it still gets this update,
            # and the build being sent offers encryption for the next one
            _LOGGER.warning(
                "The device did not offer OTA encryption; continuing in plaintext. %s",
                ALLOW_PLAINTEXT_UPLOAD_NOTICE
                if allow_plaintext_upload
                else PLAINTEXT_FALLBACK_NOTICE,
            )
            noise_psk = None
        else:
            # Fail closed: an attacker could otherwise strip the offer and
            # capture the image (wifi credentials, api key)
            # Remove before 2027.3.0: installing without the block no longer
            # falls back then; advise 'allow_plaintext_upload: true' instead
            raise OTAEncryptionNotOffered(
                "An OTA encryption key is configured but the device did not "
                "offer encryption"
            )
    if noise_psk:
        # The prologue binds every negotiation byte both sides saw, so any
        # tampering with the plaintext preamble breaks the handshake.
        prologue = (
            NOISE_PROLOGUE_INIT
            + bytes(MAGIC_BYTES)
            + bytes([RESPONSE_OK, version, features_to_send])
            + bytes([RESPONSE_FEATURE_FLAGS, features])
        )
        # Built outside the try: a local failure must never downgrade the upload
        sock = NoiseSocketWrapper(sock, noise_psk, prologue)
        try:
            sock.do_handshake()
        except OTANetworkError as err:
            # A transport fault: retry encrypted before considering plaintext
            raise OTAHandshakeNetworkError(str(err)) from err
        _LOGGER.debug("Encrypted connection established")
        if allow_plaintext_upload:
            _LOGGER.warning(ALLOW_PLAINTEXT_UPLOAD_REMOVE_WARNING)
    return sock, version, features, extended_proto, slowest_exchange


def perform_ota(
    sock: socket.socket,
    password: str | None,
    file_handle: io.IOBase,
    filename: Path,
    ota_type: int = OTA_TYPE_UPDATE_APP,
    noise_psk: str | None = None,
    plaintext_fallback: bool = False,
    allow_plaintext_upload: bool = False,
    on_upload_start: Callable[[], None] | None = None,
    last_failed: Literal["tcp", "udp"] | None = None,
    flag_name: str | None = None,
) -> None:
    """``flag_name`` is the command line flag a capability error names; by
    default the one that sends ``ota_type`` alone."""
    # Validate up front; an out-of-range value would only surface as a
    # ValueError deep inside send_check, bypassing OTAError handling
    if not isinstance(ota_type, int) or not 0 <= ota_type <= 0xFF:
        raise OTAError(
            f"Invalid ota_type {ota_type!r}; expected an integer in range 0-255"
        )
    if ota_type not in _SUPPORTED_OTA_TYPES:
        supported = ", ".join(f"0x{t:02X}" for t in sorted(_SUPPORTED_OTA_TYPES))
        raise OTAError(
            f"Unsupported OTA type 0x{ota_type:02X}; this ESPHome supports: {supported}"
        )

    if noise_psk is not None and not noise_psk:
        raise OTAError(
            "An empty OTA encryption key was provided; refusing to upload in plaintext"
        )

    file_contents = file_handle.read()
    file_size = len(file_contents)
    _LOGGER.info("Uploading %s (%s bytes)", filename, file_size)
    rtl8710b = _is_rtl8710b_image(file_contents)

    # sock may become a Noise wrapper or a UDP channel; UDP needs the peer
    tcp_sock = sock
    sock, version, features, extended_proto, slowest_exchange = _negotiate_session(
        sock, noise_psk, plaintext_fallback, allow_plaintext_upload, rtl8710b
    )
    _LOGGER.info("Connection established; device supports OTA version %s", version)
    if isinstance(sock, NoiseSocketWrapper):
        _LOGGER.info("Encrypted connection established")

    if ota_type == OTA_TYPE_UPDATE_APP_DELTA:
        if not (extended_proto and features & SERVER_FEATURE_SUPPORTS_DELTA):
            raise OTADeltaRefused(
                "The running firmware was built without 'allow_delta: true', so it "
                "cannot take a delta patch."
            )
    elif ota_type != OTA_TYPE_UPDATE_APP:
        # Any non-app OTA type requires the extended protocol and the
        # partition-access server feature. Reject up front so the user gets
        # a clear capability error instead of a post-auth 0x8E from the device.
        if flag_name is None:
            flag_name = {
                OTA_TYPE_UPDATE_PARTITION_TABLE: "--partition-table",
                OTA_TYPE_UPDATE_BOOTLOADER: "--bootloader",
            }.get(ota_type, f"OTA type 0x{ota_type:02X}")
        if not extended_proto:
            raise OTAError(
                f"Device does not support the extended OTA protocol that "
                f"{flag_name} requires. The running firmware is too old; "
                f"recompile and upload a current ESPHome firmware via a "
                f"regular OTA (without {flag_name}), then retry."
            )
        if not (features & SERVER_FEATURE_SUPPORTS_PARTITION_ACCESS):
            raise OTAError(
                f"The running firmware was built without "
                f"'allow_partition_access: true', so {flag_name} cannot be "
                f"used. Add the option to the esphome OTA platform in your "
                f"YAML, recompile and upload (without {flag_name}), then "
                f"retry {flag_name}."
            )

    deflate = bool(extended_proto and features & SERVER_FEATURE_SUPPORTS_DEFLATE)
    if rtl8710b and not deflate:
        _LOGGER.warning(RTL8710B_DEFLATE_NOTICE)
    if deflate:
        import zlib

        # The device inflates while receiving through a small ring window
        upload_contents = zlib.compress(
            file_contents, COMPRESS_LEVEL, wbits=-DEFLATE_WINDOW_BITS
        )
        _LOGGER.info("Compressed to %s bytes (deflate)", len(upload_contents))
    elif features & SERVER_FEATURE_SUPPORTS_COMPRESSION:
        # The device stores the gzip file and inflates it when it reboots
        upload_contents = gzip.compress(file_contents, compresslevel=COMPRESS_LEVEL)
        _LOGGER.info("Compressed to %s bytes", len(upload_contents))
    else:
        upload_contents = file_contents

    def perform_auth(
        sock: socket.socket,
        password: str | None,
        hash_func: Callable[..., Any],
        nonce_size: int,
        hash_name: str,
    ) -> None:
        """Perform challenge-response authentication using specified hash algorithm."""
        if password is None:
            raise OTAError("ESP requests password, but no password given!")

        nonce_bytes = receive_exactly(
            sock, nonce_size, f"{hash_name} auth nonce", None, decode=False
        )
        assert isinstance(nonce_bytes, bytes)
        nonce = nonce_bytes.decode()
        _LOGGER.debug("Auth: %s Nonce is %s", hash_name, nonce)

        # Generate cnonce matching the hash algorithm's digest size
        cnonce = secrets.token_hex(nonce_size // 2)
        _LOGGER.debug("Auth: %s CNonce is %s", hash_name, cnonce)

        send_check(sock, cnonce, "auth cnonce")

        # Calculate challenge response
        hasher = hash_func()
        hasher.update(password.encode("utf-8"))
        hasher.update(nonce.encode())
        hasher.update(cnonce.encode())
        result = hasher.hexdigest()
        _LOGGER.debug("Auth: %s Result is %s", hash_name, result)

        send_check(sock, result, "auth result")
        receive_exactly(sock, 1, "auth result", RESPONSE_AUTH_OK)

    (auth,) = receive_exactly(sock, 1, "auth", list(_AUTH_ANSWERS))

    if auth != RESPONSE_AUTH_OK:
        hash_func, nonce_size, hash_name = _AUTH_METHODS[auth]
        perform_auth(sock, password, hash_func, nonce_size, hash_name)

    _LOGGER.info("Handshake complete")
    if on_upload_start is not None:
        on_upload_start()  # the device may commit anything sent from here

    udp: UdpChannel | None = None
    # Still under SETUP_TIMEOUT, which the device's commit wait is sized for
    if extended_proto and features & SERVER_FEATURE_SUPPORTS_UDP:
        udp = _start_udp(
            sock, tcp_sock, _loss_reason(tcp_sock, slowest_exchange, last_failed)
        )
        if udp is not None:
            # The device drops TCP once it hears the committed channel
            if isinstance(sock, NoiseSocketWrapper):
                sock.use_transport(udp)
            else:
                sock = udp

    sock.settimeout(DATA_PHASE_TIMEOUT)
    try:
        if extended_proto:
            send_check(sock, ota_type, "ota type")

        upload_size = len(upload_contents)
        # The device erases flash between receiving the size and acking the
        # prepare, so this window shows the erase cost (near zero when the
        # device erases lazily during the upload)
        prepare_start = time.perf_counter()
        send_check(sock, upload_size.to_bytes(SIZE_FIELD_BYTES, "big"), "binary size")
        if deflate:
            # Own frame: an encrypted session carries one field per frame
            send_check(sock, file_size.to_bytes(SIZE_FIELD_BYTES, "big"), "image size")
        receive_exactly(sock, 1, "update prepare result", RESPONSE_UPDATE_PREPARE_OK)
        prepare_duration = time.perf_counter() - prepare_start
        _LOGGER.info("Preparing for upload took %.2f seconds", prepare_duration)

        # The device hashes what it writes: the rebuilt image of a patch, the
        # inflated image, else the received bytes
        if ota_type == OTA_TYPE_UPDATE_APP_DELTA:
            from esphome.delta_patch import new_image_md5

            upload_md5 = new_image_md5(file_contents)
        else:
            upload_md5 = hashlib.md5(
                file_contents if deflate else upload_contents
            ).hexdigest()
        _LOGGER.debug("MD5 of upload is %s", upload_md5)

        send_check(sock, upload_md5, "file checksum")
        receive_exactly(sock, 1, "file checksum result", RESPONSE_BIN_MD5_OK)

        # Disable nodelay for transfer
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 0)
        # Limit send buffer (usually around 100kB) in order to have progress bar
        # show the actual progress

        sock.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, UPLOAD_BUFFER_SIZE)
        start_time = time.perf_counter()

        offset = 0
        progress = ProgressBar("Uploading")
        try:
            while True:
                chunk = upload_contents[offset : offset + UPLOAD_BLOCK_SIZE]
                if not chunk:
                    break
                offset += len(chunk)

                try:
                    sock.sendall(chunk)
                except OSError as err:
                    # A send failure can hide an error byte the device reported
                    # just before dropping the connection; surface that as the
                    # real, non-retryable cause when it is available
                    try:
                        sock.settimeout(1.0)
                        check_error(recv_decode(sock, 1), None)
                    except (OSError, OTANetworkError) as probe_err:
                        _LOGGER.debug(
                            "No device error behind the send failure: %s", probe_err
                        )
                    raise OTANetworkError(f"sending data: {err}") from err
                except OTANetworkError as err:
                    if udp is None:
                        raise
                    # Over UDP: surface a device error code if one arrived, and
                    # treat a failure on the last chunk like a lost final ack
                    if udp.pending():
                        receive_exactly(sock, 1, "data", [])
                    if offset < upload_size:
                        raise
                    raise _committed_error(err) from err

                # The UDP channel acks every message itself, so anything the device
                # sends mid upload is an error code
                if udp is not None and udp.pending() and offset < upload_size:
                    receive_exactly(sock, 1, "data", [])
                if version >= OTA_VERSION_2_0 and udp is None:
                    try:
                        receive_exactly(sock, 1, "chunk result", RESPONSE_CHUNK_OK)
                    except OTANetworkError as err:
                        if offset < upload_size:
                            raise
                        # The device already had the complete image when this ack
                        # was lost, so it may be committing; do not retry
                        raise _committed_error(err) from err

                progress.update(offset / upload_size)
        except OTAError:
            # Terminate the progress bar line before the error is logged
            progress.done()
            raise
        progress.done()

        # Enable nodelay for last checks
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        duration = time.perf_counter() - start_time

        _LOGGER.info("Upload took %.2f seconds, waiting for result...", duration)

        # Once the device has the complete image it commits the update and
        # reboots on its own; the exact commit point is not observable from
        # here, so treat everything past the data phase as non-retryable. A
        # re-upload could flash a device that already updated successfully.
        commit_start = time.perf_counter()
        try:
            receive_exactly(sock, 1, "update receive result", RESPONSE_RECEIVE_OK)
            try:
                receive_exactly(sock, 1, "update end result", RESPONSE_UPDATE_END_OK)
            except OTAUnknownDeviceError as err:
                # All data arrived, so this is the device failing, not the link
                raise OTAError(str(err)) from err
        except OTANetworkError as err:
            raise _committed_error(err) from err
        commit_duration = time.perf_counter() - commit_start

        # Sum of the named windows so the breakdown is self consistent; connect,
        # handshake, auth, and the one MD5 round trip are not included
        _LOGGER.info(
            "Update took %.2f seconds (prepare %.2f, upload %.2f, commit %.2f)",
            prepare_duration + duration + commit_duration,
            prepare_duration,
            duration,
            commit_duration,
        )

        try:
            send_check(sock, RESPONSE_OK, "end acknowledgement")
        except OTANetworkError as err:
            # The device treats a missing end acknowledgement as non-fatal and is
            # already rebooting into the new firmware, so the update succeeded
            _LOGGER.warning("Failed sending end acknowledgement: %s", err)
            _LOGGER.info("OTA successful (end acknowledgement not delivered)")
        else:
            _LOGGER.info("OTA successful")
        if udp is not None:
            # Our end acknowledgement also tells the device we have its
            # responses, ending its wait before it reboots
            udp.flush(2.0)
    except OTANetworkError as err:
        raise OTADataNetworkError(str(err), "tcp" if udp is None else "udp") from err
    except OTAUnknownDeviceError as err:
        if udp is None:
            raise
        # The device answers a read that failed or timed out, or a broken
        # compressed stream, with this error; over UDP most likely no data arrived
        raise OTADataNetworkError(
            f"{err} during a UDP upload (most likely the data did not arrive)", "udp"
        ) from err
    finally:
        if udp is not None:
            udp.close()

    # Do not connect logs until it is fully on
    time.sleep(1)


PROBE_TIMEOUT = 120.0
PROBE_RETRY_DELAY = 3.0
PROBE_CONNECT_TIMEOUT = 3.0
PROBE_HANDSHAKE_TIMEOUT = 10.0


def _resolve_targets(remote_host: str | list[str], remote_port: int) -> list[Any]:
    """Every address to try for the host, through the cache; OTAError when
    there is none."""
    from esphome.core import CORE

    try:
        res = resolve_ip_address(
            remote_host, remote_port, address_cache=CORE.address_cache
        )
    except EsphomeError as err:
        raise OTAError(err) from err
    if not res:
        raise OTAError(f"No addresses to connect to for {remote_host}")
    return res


class _DeadlineSocket:
    """Re-arms the timeout before every operation so the whole negotiation,
    not each read, ends by the deadline."""

    def __init__(self, sock: socket.socket, deadline: float) -> None:
        self._sock = sock
        self._deadline = deadline

    def _arm(self) -> None:
        remaining = self._deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError("probe deadline reached")
        self._sock.settimeout(min(PROBE_HANDSHAKE_TIMEOUT, remaining))

    def recv(self, amount: int) -> bytes:
        self._arm()
        return self._sock.recv(amount)

    def sendall(self, data: bytes) -> None:
        self._arm()
        self._sock.sendall(data)

    def setsockopt(self, level: int, optname: int, value: int) -> None:
        self._sock.setsockopt(level, optname, value)

    def close(self) -> None:
        self._sock.close()


def probe_ota_key(
    remote_host: str | list[str],
    remote_port: int,
    noise_psk: str,
    *,
    timeout: float = PROBE_TIMEOUT,
    retry_rejected: bool = True,
) -> ProbeResult:
    """Whether the device completes a Noise handshake with the key, no image
    sent. Retries until the deadline, a rejection too with ``retry_rejected``
    (the old firmware may answer once more after an upload)."""

    noise_handshake(noise_psk, b"")  # a local fault must not read as the device's no
    deadline = time.monotonic() + timeout

    def pause(delay: float) -> None:
        time.sleep(max(0.0, min(delay, deadline - time.monotonic())))

    res: list[Any] = []
    answered: set[Any] = set()  # addresses whose answer no retry changes
    last_error = "no time left"
    outcome = ProbeResult.UNREACHABLE  # a device answer outranks a network error
    while time.monotonic() < deadline:
        if not res:
            # A rebooting device may drop off mDNS for a while; keep asking.
            # Addresses the caller pre-resolved (the address cache, or a
            # literal IP) are its to keep; only a hostname is looked up again
            try:
                res = _resolve_targets(remote_host, remote_port)
            except OTAError as err:
                if outcome is ProbeResult.UNREACHABLE:
                    last_error = str(err)
                _LOGGER.debug("Host not resolved yet (%s); retrying", err)
                pause(PROBE_RETRY_DELAY)
                continue
        # One round: every address that has not answered, back to back
        started = time.monotonic()
        unreached = 0
        for af, socktype, _, _, sa in res:
            if sa in answered:
                continue
            if (remaining := deadline - time.monotonic()) <= 0:
                break
            sock = socket.socket(af, socktype)
            # A dead host must not eat the budget
            sock.settimeout(min(PROBE_CONNECT_TIMEOUT, remaining))
            with contextlib.closing(sock):
                try:
                    sock.connect(sa)
                    session = _negotiate_session(
                        _DeadlineSocket(sock, deadline), noise_psk
                    )[0]
                    # A password challenge also proves the key: it comes encrypted
                    receive_exactly(session, 1, "auth", list(_AUTH_ANSWERS))
                except (OSError, OTANetworkError) as err:
                    if outcome is ProbeResult.UNREACHABLE:
                        last_error = f"{sa[0]}: {err}"
                    unreached += 1
                except OTAError as err:
                    # Final in the precheck; a rebooting device may answer
                    # differently once it is back
                    found = next(
                        (r for t, r in _PROBE_ANSWERS if isinstance(err, t)),
                        ProbeResult.DEVICE_ERROR,
                    )
                    # A stale address answering with some other error must
                    # not hide what the device said about the key
                    if found is not ProbeResult.DEVICE_ERROR or not any(
                        outcome is r for _, r in _PROBE_ANSWERS
                    ):
                        outcome, last_error = found, f"{sa[0]}: {err}"
                    if not retry_rejected:
                        answered.add(sa)
                else:
                    _LOGGER.info("Device %s accepted the key", sa[0])
                    return ProbeResult.ACCEPTED
            _LOGGER.debug("Key not accepted yet (%s); retrying", last_error)
        # Every address gets its own final say; a stale one cannot answer
        # for the device
        pending = sum(1 for *_, sa in res if sa not in answered)
        if pending == 0 or time.monotonic() >= deadline:
            break
        if unreached == pending:
            res = []  # no answer this round: the device may have a new address
        pause(PROBE_RETRY_DELAY - (time.monotonic() - started))
    _LOGGER.warning("Checking the key failed, %s: %s", outcome.value, last_error)
    return outcome


def run_ota_impl_(
    remote_host: str | list[str],
    remote_port: int,
    password: str | None,
    filename: Path,
    ota_type: int = OTA_TYPE_UPDATE_APP,
    noise_psk: str | None = None,
    plaintext_fallback: bool = False,
    allow_plaintext_upload: bool = False,
    old_noise_psk: str | None = None,
    on_upload_start: Callable[[], None] | None = None,
    flag_name: str | None = None,
) -> tuple[int, str | None]:
    from esphome.core import CORE

    try:
        res = _resolve_targets(remote_host, remote_port)
    except OTAError:
        _LOGGER.error(
            "Error resolving IP address of %s. Is it connected to WiFi?",
            remote_host,
        )
        if not CORE.dashboard:
            _LOGGER.error("(If you know the IP, try --device <IP>)")
        _LOGGER.error(
            "(If this error persists, please set a static IP address: "
            "https://esphome.io/components/wifi/#manual-ips)"
        )
        raise

    # Every address is tried at least once and EXTRA_UPLOAD_ATTEMPTS retries
    # are shared across the addresses, cycling through them. Wait before an
    # attempt when the previous one actually reached the device, or when
    # revisiting an address, so a flaky link can recover and the device can
    # clean up a half-open connection (its handshake watchdog runs at 60s);
    # moving on to the next address family stays immediate. Known limitation:
    # a silent mid-transfer drop with no reset can wedge the device until its
    # 105s data timeout, which outlasts this budget; the retries target the
    # common failures where the device resets or closes the link promptly.
    total_attempts = len(res) + EXTRA_UPLOAD_ATTEMPTS
    last_error = ""
    reached_device = False
    reconnect = False  # the device closed on purpose; nothing to wait for
    attempt = 0
    encryption = _EncryptionAttempt(noise_psk, plaintext_fallback, old_noise_psk)

    def upload_started() -> None:
        nonlocal on_upload_start
        if on_upload_start is not None:
            on_upload_start()
            on_upload_start = None  # once per upload, whatever the retries do

    # A network failure means a lossy link, so the next attempt to that address
    # sends data over UDP; after a failure over UDP it tries TCP, alternating while
    # either may work. Kept per address, since attempts also cycle through them
    last_failed: dict[Any, Literal["tcp", "udp"]] = {}
    while attempt < total_attempts:
        af, socktype, _, _, sa = res[attempt % len(res)]
        if not reconnect and (reached_device or attempt >= len(res)):
            _LOGGER.info(
                "Retrying in %.0f seconds (attempt %d of %d)...",
                UPLOAD_RETRY_DELAY,
                attempt + 1,
                total_attempts,
            )
            time.sleep(UPLOAD_RETRY_DELAY)
        reached_device = False
        reconnect = False
        _LOGGER.info("Connecting to %s port %s...", sa[0], sa[1])
        sock = socket.socket(af, socktype)
        sock.settimeout(CONNECT_TIMEOUT)
        try:
            sock.connect(sa)
        except OSError as err:
            sock.close()
            _LOGGER.warning("Connecting to %s port %s failed: %s", sa[0], sa[1], err)
            last_error = f"connecting to {sa[0]} failed: {err}"
            attempt += 1
            continue

        _LOGGER.info("Connected to %s", sa[0])
        sock.settimeout(SETUP_TIMEOUT)
        reached_device = True
        total_attempts = max(total_attempts, len(res) + EXTRA_UPLOAD_ATTEMPTS_REACHED)
        with contextlib.closing(sock), Path(filename).open("rb") as file_handle:
            try:
                perform_ota(
                    sock,
                    password,
                    file_handle,
                    filename,
                    ota_type,
                    encryption.noise_psk,
                    encryption.plaintext_fallback,
                    allow_plaintext_upload=allow_plaintext_upload,
                    on_upload_start=upload_started,
                    last_failed=last_failed.get(sa),
                    flag_name=flag_name,
                )
            except OTAKeyRejected as err:
                # The device sent a reject and closed on its own, so reconnect
                # at once, on the same address and attempt budget
                last_error = str(err)
                reconnect = True
                if encryption.retry_with_old_key():
                    continue
                # Remove before 2027.3.0
                if encryption.plaintext_fallback:
                    encryption.downgrade(last_error)
                    continue
                if encryption.tried_old_key:
                    raise OTAKeyRejected(
                        f"The device rejected both 'key' and '{CONF_OLD_KEY}'"
                    ) from err
                raise
            except OTADeltaRefused:
                raise
            except OTAHandshakeNetworkError as err:
                last_error = str(err)
                _record_network_failure(last_failed, sa, err)
                if encryption.handshake_fault_falls_back():
                    encryption.downgrade(last_error)
                    continue
                _LOGGER.warning("%s", last_error)
                attempt += 1
                continue
            except OTANetworkError as err:
                # Transient network failure; retry
                last_error = str(err)
                _record_network_failure(last_failed, sa, err)
                _LOGGER.warning("%s", last_error)
                attempt += 1
                continue
            except OTAError as err:
                # Device-reported error (wrong password, wrong flash size, ...);
                # retrying cannot succeed, so fail immediately
                _LOGGER.error(str(err))
                if isinstance(err, OTAEncryptionNotOffered):
                    _LOGGER.error(ENCRYPTION_NOT_OFFERED_ADVICE)
                return 1, None

        if encryption.tried_old_key:
            # Kept next to the result: a device that should already run the
            # current key but answered to the previous one is worth a look
            _LOGGER.warning(
                "The device accepted '%s'; it was still running the previous key",
                CONF_OLD_KEY,
            )
        return 0, sa[0]

    _LOGGER.error("Upload failed after %d attempts: %s", total_attempts, last_error)
    return 1, None


def run_ota(
    remote_host: str | list[str],
    remote_port: int,
    password: str | None,
    filename: Path,
    ota_type: int = OTA_TYPE_UPDATE_APP,
    noise_psk: str | None = None,
    plaintext_fallback: bool = False,
    allow_plaintext_upload: bool = False,
    old_noise_psk: str | None = None,
    on_upload_start: Callable[[], None] | None = None,
    flag_name: str | None = None,
) -> tuple[int, str | None]:
    """``on_upload_start`` runs once, when the device first accepted the
    session and the image is about to go out: the point from which it may
    commit, which a later retry or failure does not undo. ``flag_name`` is the
    command line flag that errors about the device's capabilities name."""
    try:
        return run_ota_impl_(
            remote_host,
            remote_port,
            password,
            filename,
            ota_type,
            noise_psk,
            plaintext_fallback,
            allow_plaintext_upload,
            old_noise_psk,
            on_upload_start,
            flag_name,
        )
    except OTADeltaRefused:
        raise
    except OTAError as err:
        _LOGGER.error(err)
        return 1, None
