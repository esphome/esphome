"""Over the air uploads through the esphome OTA platform: the app, a bootloader
or partition table, the complete factory image, and a prebuilt image sent
without a configuration. Imported by __main__ only for an upload."""

from __future__ import annotations

import hashlib
import logging
from pathlib import Path
import time
from typing import NamedTuple

from esphome import espota2
from esphome.__main__ import (
    ArgsProtocol,
    _add_network_device,
    _app_ota_image,
    _esphome_ota_conf,
    _is_network_device,
    _present_ota_key,
)
from esphome.build_helpers.native import native_backend
from esphome.const import (
    CONF_API,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_KEY,
    CONF_PASSWORD,
    CONF_PORT,
    CONF_WEB_SERVER,
)
from esphome.core import CORE, EsphomeError
from esphome.ota_image import (
    ESP_IMAGE_HEADER_MAGIC,
    ESP_PARTITION_MAGIC,
    ESP_PARTITION_MAGIC_MD5,
    detect_platform,
    is_factory_image,
    is_partition_table,
)
from esphome.signed_ota import SignedOtaSigning, signed_ota_signing
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

# Lets the device close the finished upload and reboot before the next --factory
# step connects; run_ota's connect retries cover the Wi-Fi rejoin after that.
OTA_REBOOT_WAIT_SECONDS = 5


def check_factory_args(args: ArgsProtocol) -> None:
    """Refuse --factory where it cannot apply, before any platform upload hook runs."""
    if not CORE.is_esp32:
        raise EsphomeError(
            "--factory is only supported on ESP32; other platforms update the "
            "app image only"
        )
    # argparse already refuses --bootloader and --partition-table with it
    if getattr(args, "file", None) is not None:
        raise EsphomeError(
            "--factory uploads the complete image itself and cannot be "
            "combined with --file"
        )


def _check_partition_access(ota_conf: ConfigType, option_string: str) -> None:
    if not ota_conf.get("allow_partition_access"):
        raise EsphomeError(
            f"The option {option_string} requires 'allow_partition_access: true' on the "
            "esphome OTA platform in the device's YAML configuration. Add it, recompile, "
            f"flash a build with the option enabled, and then retry {option_string}."
        )


def _raise_missing_bootloader_hint() -> None:
    """Raise the native toolchain's explanation of why it has no image to send."""
    if (native := native_backend()) and (
        hint := getattr(native, "missing_image_hint", lambda: None)()
    ):
        raise EsphomeError(hint)


class _NativeOtaSession(NamedTuple):
    """The esphome OTA platform's port and credentials, resolved once per upload."""

    port: int
    password: str | None
    noise_psk: str | None
    plaintext_fallback: bool
    allow_plaintext_upload: bool
    old_noise_psk: str | None

    def run_ota(
        self,
        network_devices: list[str],
        binary: Path,
        ota_type: int,
        flag_name: str | None = None,
    ) -> tuple[int, str | None]:
        return espota2.run_ota(
            network_devices,
            self.port,
            self.password,
            binary,
            ota_type,
            self.noise_psk,
            plaintext_fallback=self.plaintext_fallback,
            allow_plaintext_upload=self.allow_plaintext_upload,
            old_noise_psk=self.old_noise_psk,
            flag_name=flag_name,
        )


def _native_ota_session(
    config: ConfigType, ota_conf: ConfigType, args: ArgsProtocol
) -> _NativeOtaSession:
    from esphome.components.noise import static_encryption_key

    remote_port = int(ota_conf[CONF_PORT])
    password = ota_conf.get(CONF_PASSWORD)
    # Fail closed: an encryption block whose key did not resolve must never
    # fall back to a plaintext upload
    noise_psk = None
    old_noise_psk = None
    plaintext_fallback = False
    allow_plaintext_upload = False
    if ota_key := getattr(args, "ota_key", None):
        # The user presents a key the device still runs instead of the
        # configured one (a key change in progress); an explicit key never
        # downgrades to plaintext
        noise_psk = ota_key
    elif (encryption_conf := ota_conf.get(CONF_ENCRYPTION)) is not None:
        noise_psk = encryption_conf.get(CONF_KEY)
        allow_plaintext_upload = bool(
            encryption_conf.get(espota2.CONF_ALLOW_PLAINTEXT_UPLOAD)
        )
        if not noise_psk:
            raise EsphomeError(
                "OTA encryption is configured but no key was resolved; "
                "set the key under 'ota: encryption:' or 'api: encryption:'"
            )
        # Ensure the key is a string, as required by the underlying OTA implementation.
        # It arrives here as a SensitiveStr which aioesphomeapi rejects.
        noise_psk = str(noise_psk)
        if old_key := encryption_conf.get(espota2.CONF_OLD_KEY):
            old_noise_psk = str(old_key)
    elif api_key := static_encryption_key(config.get(CONF_API) or {}):
        # Remove before 2027.3.0: the api key is tried, falling back to plaintext
        noise_psk = str(api_key)
        plaintext_fallback = True
    return _NativeOtaSession(
        remote_port,
        password,
        noise_psk,
        plaintext_fallback,
        allow_plaintext_upload,
        old_noise_psk,
    )


def upload_via_native_api(
    config: ConfigType, network_devices: list[str], args: ArgsProtocol
) -> tuple[int, str | None]:
    ota_conf = _esphome_ota_conf(config) or {}
    session = _native_ota_session(config, ota_conf, args)

    file = getattr(args, "file", None)
    if getattr(args, "partition_table", False):
        # Fail fast if the resolved ESPHome OTA config does not enable allow_partition_access.
        # The device-side handshake also rejects this with "Device only supports app updates",
        # but checking here surfaces the misconfiguration before opening a network connection.
        _check_partition_access(ota_conf, "--partition-table")
        binary = Path(file) if file is not None else CORE.partition_table_bin
    elif getattr(args, "bootloader", False):
        _check_partition_access(ota_conf, "--bootloader")
        if file is not None:
            binary = Path(file)
        else:
            _raise_missing_bootloader_hint()
            binary = CORE.bootloader_bin
    else:
        binary = _app_ota_image(args)

    ota_type = _esphome_ota_type(args, binary)

    def upload(image: Path, image_type: int) -> tuple[int, str | None]:
        return session.run_ota(network_devices, image, image_type)

    if ota_type == espota2.OTA_TYPE_UPDATE_APP and ota_conf.get(
        espota2.CONF_ALLOW_DELTA
    ):
        from esphome.cli.delta_upload import upload_app

        return upload_app(upload, binary, ota_conf, getattr(args, "delta_from", None))
    return upload(binary, ota_type)


# Layout of esp_partition_info_t on flash: 32 byte entries, each leading with a
# 16-bit little-endian magic (see esphome/ota_image.py). Padding past the last
# entry is 0xFF. The full table is exactly ESP_PARTITION_TABLE_MAX_LEN bytes.
PARTITION_TABLE_MAX_LEN = 0xC00


def _esphome_ota_type(args: ArgsProtocol, binary: Path) -> int:
    """The esphome OTA type --partition-table or --bootloader asks for, once
    ``binary`` is checked to be that kind of image."""
    if getattr(args, "partition_table", False):
        validate_partition_table_binary(binary)
        return espota2.OTA_TYPE_UPDATE_PARTITION_TABLE
    if getattr(args, "bootloader", False):
        validate_esp_image(binary, "bootloader")
        return espota2.OTA_TYPE_UPDATE_BOOTLOADER
    return espota2.OTA_TYPE_UPDATE_APP


def validate_partition_table_binary(binary: Path) -> None:
    """Validate that ``binary`` looks like an ESP32 partition table image.

    Catches common mistakes (wrong file, truncated build output, swapped --file path)
    before opening a network connection so the failure mode is a clear local error
    instead of a post-handshake device rejection.
    """
    try:
        data = binary.read_bytes()
    except OSError as err:
        raise EsphomeError(
            f"Cannot read partition table file '{binary}': {err}"
        ) from err

    if len(data) != PARTITION_TABLE_MAX_LEN:
        raise EsphomeError(
            f"Partition table file '{binary}' has wrong size: expected "
            f"{PARTITION_TABLE_MAX_LEN} bytes, got {len(data)}. "
            "Pass the partition table image (e.g. partitions.bin / partition-table.bin), "
            "not the firmware image."
        )

    first_magic = data[0] | (data[1] << 8)
    if first_magic != ESP_PARTITION_MAGIC:
        raise EsphomeError(
            f"Partition table file '{binary}' does not start with the expected "
            f"partition magic 0x{ESP_PARTITION_MAGIC:04X} (got 0x{first_magic:04X}). "
            "This file does not look like an ESP32 partition table."
        )

    # The MD5 checksum entry is required: without it the device-side
    # esp_partition_table_verify will accept the table but the bootloader will
    # refuse to boot from it. Scan the 32-byte entries for the MD5 magic.
    md5_offset = next(
        (
            off
            for off in range(0, PARTITION_TABLE_MAX_LEN, 32)
            if (data[off] | (data[off + 1] << 8)) == ESP_PARTITION_MAGIC_MD5
        ),
        None,
    )
    if md5_offset is None:
        raise EsphomeError(
            f"Partition table file '{binary}' is missing the MD5 checksum entry. "
            "Regenerate the partition table with gen_esp32part.py or rebuild the project."
        )
    # The entry's last 16 bytes are the MD5 of every entry before it; the device checks it too, but only
    # after it has received the table
    if (
        hashlib.md5(data[:md5_offset]).digest()
        != data[md5_offset + 16 : md5_offset + 32]
    ):
        raise EsphomeError(
            f"Partition table file '{binary}' MD5 checksum does not match; the file is corrupt "
            "or was edited. Rebuild the project."
        )


def validate_esp_image(binary: Path, kind: str) -> None:
    """Validate that ``binary`` looks like an ESP32 ``kind`` image (bootloader or
    app image), which both start with the image header magic."""
    try:
        with binary.open("rb") as file:
            magic = file.read(1)
    except OSError as err:
        raise EsphomeError(f"Cannot read {kind} file '{binary}': {err}") from err

    if not magic:
        raise EsphomeError(
            f"{kind.capitalize()} file '{binary}' is empty. "
            f"This file does not look like an ESP32 {kind}."
        )

    if magic[0] != ESP_IMAGE_HEADER_MAGIC:
        raise EsphomeError(
            f"{kind.capitalize()} file '{binary}' does not start with the expected "
            f"image header magic 0x{ESP_IMAGE_HEADER_MAGIC:02X} (got 0x{magic[0]:02X}). "
            f"This file does not look like an ESP32 {kind}."
        )


def check_build_signs_the_app(config: ConfigType) -> None:
    """--factory sends the build output, which is unsigned when the app is signed
    outside the build; the device would reject it after the first two steps."""
    remedy = {
        SignedOtaSigning.EXTERNAL: (
            "Send the bootloader and the partition table with --bootloader and "
            "--partition-table, then the signed app with --file."
        ),
        SignedOtaSigning.EXTERNAL_MULTI_KEY: (
            "The device also requires a signed bootloader: sign and 4 KiB-pad the "
            "bootloader and the app, then send the bootloader with --bootloader --file, "
            "the partition table with --partition-table, and the app with --file."
        ),
    }.get(signed_ota_signing(config))
    if remedy:
        raise EsphomeError(
            "--factory sends the build's unsigned app image, but this config verifies "
            f"externally signed OTA images. {remedy}"
        )


def upload_factory_image(
    config: ConfigType, network_devices: list[str], args: ArgsProtocol
) -> tuple[int, str | None]:
    """Upload the bootloader, the partition table and the app image over OTA, in that
    order, waiting for each reboot; later steps stay on the device the first one reached.
    This order keeps the device bootable after every step."""
    ota_conf = _esphome_ota_conf(config) or {}
    _check_partition_access(ota_conf, "--factory")
    check_build_signs_the_app(config)
    _raise_missing_bootloader_hint()
    app = _app_ota_image(args)
    if not app.is_file():
        raise EsphomeError(
            f"--factory needs the app image; compile the firmware first (missing: {app})"
        )
    # Every image is checked before the first write
    validate_esp_image(CORE.bootloader_bin, "bootloader")
    validate_partition_table_binary(CORE.partition_table_bin)
    validate_esp_image(app, "app image")
    session = _native_ota_session(config, ota_conf, args)

    steps = (
        ("bootloader", CORE.bootloader_bin, espota2.OTA_TYPE_UPDATE_BOOTLOADER),
        (
            "partition table",
            CORE.partition_table_bin,
            espota2.OTA_TYPE_UPDATE_PARTITION_TABLE,
        ),
        ("app image", app, espota2.OTA_TYPE_UPDATE_APP),
    )

    completed: list[str] = []
    try:
        for name, binary, ota_type in steps:
            if completed:
                _LOGGER.info(
                    "Waiting %d seconds for the device to reboot...",
                    OTA_REBOOT_WAIT_SECONDS,
                )
                time.sleep(OTA_REBOOT_WAIT_SECONDS)
            exit_code, resolved = session.run_ota(
                network_devices, binary, ota_type, flag_name="--factory"
            )
            if exit_code != 0:
                return exit_code, None
            completed.append(name)
            # run_ota returns the address it reached whenever it succeeds
            network_devices = [resolved]
    finally:
        if len(completed) < len(steps):
            _LOGGER.warning(
                "--factory stopped at the %s step, which may have changed flash; "
                "completed before it: %s",
                steps[len(completed)][0],
                ", ".join(completed) or "nothing",
            )
    return 0, network_devices[0]


def command_upload_without_config(args: ArgsProtocol) -> int:
    """Send a prebuilt image to a device over the esphome OTA platform."""
    if args.factory:
        raise EsphomeError(
            "--factory builds the complete image from the device's YAML; "
            "without a configuration there is nothing to compose"
        )
    if args.file is None or not args.device:
        raise EsphomeError(
            "Give a YAML configuration, or --file and --device to upload a "
            "prebuilt image without one"
        )
    if unsupported := [
        device for device in args.device if not _is_network_device(device)
    ]:
        raise EsphomeError(
            f"Without a configuration, --device must be an IP address or a "
            f"hostname; {', '.join(unsupported)} needs the device's YAML "
            "configuration"
        )
    if args.ota_platform == CONF_WEB_SERVER:
        raise EsphomeError(
            f"Without a configuration, only the {CONF_ESPHOME} OTA platform can be used"
        )
    if getattr(args, "delta_from", None):
        raise EsphomeError(
            "--delta-from needs the device's YAML configuration (allow_delta: true)"
        )
    noise_psk = None
    if args.prompt_ota_key or args.env_ota_key is not None:
        noise_psk = _present_ota_key(args.prompt_ota_key, args.env_ota_key)

    binary = Path(args.file)
    try:
        image = binary.read_bytes()
    except OSError as err:
        raise EsphomeError(f"Cannot read firmware file '{binary}': {err}") from err
    if is_factory_image(image):
        raise EsphomeError(
            f"'{binary}' is a factory image for serial flashing; upload the app "
            "image (firmware.ota.bin) instead"
        )
    ota_type = _esphome_ota_type(args, binary)
    if ota_type == espota2.OTA_TYPE_UPDATE_APP and is_partition_table(image):
        raise EsphomeError(
            f"'{binary}' is a partition table; add --partition-table to upload it"
        )

    network_devices: list[str] = []
    for device in args.device:
        _add_network_device(device, network_devices)
    if (port := args.ota_port) is None:
        if (image_platform := detect_platform(image)) is None:
            raise EsphomeError(
                f"Cannot tell which platform '{binary}' was built for; give the "
                "device's OTA port with --ota-port"
            )
        port = espota2.DEFAULT_OTA_PORTS[image_platform]
        _LOGGER.info(
            "Using the %s OTA port %s for %s", image_platform, port, binary.name
        )
    password = (
        args.ota_password if args.ota_password is not None else args.env_ota_password
    )
    exit_code, _ = espota2.run_ota(
        network_devices,
        port,
        password,
        binary,
        ota_type,
        noise_psk,
    )
    if exit_code == 0:
        _LOGGER.info("Successfully uploaded program.")
    elif args.ota_port is not None:
        _LOGGER.warning("Failed to upload to %s port %s", network_devices, port)
    else:
        _LOGGER.warning(
            "Failed to upload to %s port %s; if the device listens on another "
            "port, set it with --ota-port",
            network_devices,
            port,
        )
    return exit_code
