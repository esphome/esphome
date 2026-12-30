"""Uploads of a configured device: by serial (esptool, platformio, picotool),
through a platform's own upload hook, or over the air. Imported by __main__
only for an upload."""

from __future__ import annotations

from collections.abc import Callable
from contextlib import suppress
import logging
import os
from pathlib import Path
import re
import sys

from esphome import platform_hooks
from esphome.__main__ import (
    _RP2040_UDEV_HINT,
    ENV_OTA_KEY,
    ArgsProtocol,
    _app_ota_image,
    _esphome_ota_conf,
    _resolve_network_devices,
    check_permissions,
)
from esphome.build_helpers.native import native_backend
from esphome.const import (
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_OTA,
    CONF_PLATFORM,
    CONF_PLATFORMIO_OPTIONS,
    CONF_WEB_SERVER,
    KEY_ESP32,
    KEY_VARIANT,
)
from esphome.core import CORE, EsphomeError
from esphome.types import ConfigType
from esphome.upload_targets import PortType, get_port_type
from esphome.util import (
    PICOTOOL_PACKAGE,
    FlashImage,
    get_picotool_path,
    is_picotool_usb_permission_error,
    run_external_command,
    run_external_process,
    safe_print,
)

_LOGGER = logging.getLogger(__name__)

OTA_KEY_PLATFORM_ERROR = (
    f"--prompt-ota-key and {ENV_OTA_KEY} only apply to the {CONF_ESPHOME} OTA "
    "platform; to flash by serial instead, name the port with --device"
)
DELTA_FROM_ROUTE_ERROR = (
    "--delta-from works only for network uploads of an esp32 app over the "
    f"{CONF_ESPHOME} OTA platform"
)


def _delta_ota_conf(config: ConfigType) -> ConfigType | None:
    """The esphome OTA platform block, if it has allow_delta on."""
    from esphome.espota2 import CONF_ALLOW_DELTA

    ota_conf = _esphome_ota_conf(config)
    return ota_conf if ota_conf and ota_conf.get(CONF_ALLOW_DELTA) else None


def _check_delta_from(
    config: ConfigType, args: ArgsProtocol, port_type: PortType
) -> None:
    """Refuse --delta-from where no patch can be sent, before anything is uploaded."""
    from esphome.espota2 import CONF_ALLOW_DELTA

    if port_type in (PortType.SERIAL, PortType.BOOTSEL):
        raise EsphomeError(DELTA_FROM_ROUTE_ERROR)
    # Final validation allows allow_delta only on the esp32
    if _delta_ota_conf(config) is None:
        raise EsphomeError(
            f"--delta-from needs '{CONF_ALLOW_DELTA}: true' on the esphome OTA platform"
        )
    if any(
        getattr(args, option, False)
        for option in ("partition_table", "bootloader", "factory")
    ):
        raise EsphomeError("--delta-from is for app updates only")


def _get_configured_xtal_freq() -> int | None:
    """Read the configured crystal frequency from the sdkconfig file."""
    sdkconfig_path = CORE.relative_build_path(f"sdkconfig.{CORE.name}")
    if not sdkconfig_path.is_file():
        return None
    with suppress(OSError, ValueError):
        content = sdkconfig_path.read_text()
        for line in content.splitlines():
            if line.startswith("CONFIG_XTAL_FREQ="):
                return int(line.split("=", 1)[1])
    return None


def _make_crystal_freq_callback(
    configured_freq: int,
) -> Callable[[str], str | None]:
    """Create a callback that checks esptool crystal frequency output."""
    crystal_re = re.compile(r"Crystal frequency:\s+(\d+)\s*MHz")

    def check_crystal_line(line: str) -> str | None:
        if not (match := crystal_re.search(line)):
            return None
        detected = int(match.group(1))
        if detected == configured_freq:
            return None
        return (
            f"\n\033[33mWARNING: Crystal frequency mismatch! "
            f"Device reports {detected}MHz but firmware is configured "
            f"for {configured_freq}MHz.\n"
            f"UART logging and other clock-dependent features will not "
            f"work correctly.\n"
            f"Set the correct crystal frequency with sdkconfig_options:\n"
            f"  esp32:\n"
            f"    framework:\n"
            f"      sdkconfig_options:\n"
            f"        CONFIG_XTAL_FREQ_{detected}: 'y'\033[0m\n\n"
        )

    return check_crystal_line


def upload_using_esptool(
    config: ConfigType, port: str, file: str, speed: int
) -> str | int:
    first_baudrate = speed or config[CONF_ESPHOME][CONF_PLATFORMIO_OPTIONS].get(
        "upload_speed", os.getenv("ESPHOME_UPLOAD_SPEED", "460800")
    )

    if file is not None:
        flash_images = [FlashImage(path=file, offset="0x0")]
    elif (native := native_backend()) is not None:
        # Every native backend supplies its own 0x0 flash image (bootloader
        # and partitions included where the target needs them)
        image = native.get_factory_firmware_path()
        if not image.is_file():
            hint = getattr(native, "missing_image_hint", lambda: None)()
            raise EsphomeError(
                hint or f"{image} does not exist; compile the configuration first"
            )
        flash_images = [FlashImage(path=image, offset="0x0")]
    else:
        from esphome.platformio import toolchain

        idedata = toolchain.get_idedata(config)

        firmware_offset = "0x10000" if CORE.is_esp32 else "0x0"
        flash_images = [
            FlashImage(path=idedata.firmware_bin_path, offset=firmware_offset),
        ]
        for image in idedata.extra_flash_images:
            if not image.path.is_file():
                _LOGGER.warning(
                    "Skipping missing flash image declared by platform: %s",
                    image.path,
                )
                continue
            flash_images.append(image)

    mcu = "esp8266"
    if CORE.is_esp32:
        # Same lookup as esp32.get_esp32_variant(), read directly so the
        # serial upload path does not import the esp32 package; both the
        # validator and the warm-cache apply_to_core populate this key.
        mcu = CORE.data[KEY_ESP32][KEY_VARIANT].lower()

    line_callbacks: list[Callable[[str], str | None]] = []
    if (
        CORE.is_esp32
        and file is None
        and (configured_freq := _get_configured_xtal_freq()) is not None
    ):
        line_callbacks.append(_make_crystal_freq_callback(configured_freq))

    def run_esptool(baud_rate):
        cmd = [
            "esptool",
            "--before",
            "default-reset",
            "--after",
            "hard-reset",
            "--baud",
            str(baud_rate),
            "--port",
            port,
            "--chip",
            mcu,
            "write-flash",
            "-z",
            "--flash-size",
            "detect",
        ]
        for img in flash_images:
            cmd += [img.offset, str(img.path)]

        if os.environ.get("ESPHOME_USE_SUBPROCESS") is None:
            import esptool

            return run_external_command(
                esptool.main,  # pylint: disable=no-member
                *cmd,
                line_callbacks=line_callbacks,
            )

        return run_external_process(*cmd, line_callbacks=line_callbacks)

    rc = run_esptool(first_baudrate)
    if rc == 0 or first_baudrate == 115200:
        return rc
    # Try with 115200 baud rate, with some serial chips the faster baud rates do not work well
    _LOGGER.info(
        "Upload with baud rate %s failed. Trying again with baud rate 115200.",
        first_baudrate,
    )
    return run_esptool(115200)


def upload_using_platformio(config: ConfigType, port: str) -> int:
    import shutil

    from esphome.platformio import toolchain

    # RP2040 platform-raspberrypi build recipe expects firmware.bin.signed for
    # the upload target, but 'nobuild' skips the build phase that creates it.
    # Create it here so the upload doesn't fail.
    if CORE.is_rp2:
        idedata = toolchain.get_idedata(config)
        build_dir = Path(idedata.firmware_elf_path).parent
        firmware_bin = build_dir / "firmware.bin"
        signed_bin = build_dir / "firmware.bin.signed"
        if firmware_bin.is_file() and not signed_bin.is_file():
            shutil.copy2(firmware_bin, signed_bin)

    upload_args = ["-t", "upload", "-t", "nobuild"]
    if port is not None:
        upload_args += ["--upload-port", port]
    return toolchain.run_platformio_cli_run(config, CORE.verbose, *upload_args)


def upload_using_picotool(config: ConfigType) -> int:
    """Upload firmware to RP2040 in BOOTSEL mode using picotool.

    Uses picotool to load the ELF firmware directly via USB, avoiding
    the mass storage copy approach that causes "disk not ejected properly"
    warnings on macOS.
    """
    import subprocess

    from esphome.platformio import toolchain

    idedata = toolchain.get_idedata(config)
    firmware_elf = Path(idedata.firmware_elf_path)

    if not firmware_elf.is_file():
        _LOGGER.error(
            "Firmware ELF file not found at %s. "
            "Make sure the project has been compiled first.",
            firmware_elf,
        )
        return 1

    picotool = get_picotool_path(idedata.cc_path)
    if picotool is None:
        _LOGGER.error(
            "picotool not found. Ensure the RP2040 PlatformIO platform "
            "is installed (%s).",
            PICOTOOL_PACKAGE,
        )
        return 1

    _LOGGER.info("Uploading firmware to RP2040 via picotool...")
    try:
        # Don't capture stdout — let picotool write directly to the terminal
        # so progress bars display in real-time with \r updates.
        # Capture stderr only so we can detect permission errors.
        result = subprocess.run(
            [str(picotool), "load", "-v", "-x", str(firmware_elf)],
            stderr=subprocess.PIPE,
            timeout=60,
            check=False,
        )
    except subprocess.TimeoutExpired:
        _LOGGER.error("picotool upload timed out after 60 seconds.")
        return 1
    except OSError as err:
        _LOGGER.error("Failed to run picotool: %s", err)
        return 1

    if result.returncode != 0:
        stderr = result.stderr.decode("utf-8", errors="replace").strip()
        if stderr:
            for line in stderr.splitlines():
                safe_print(line)
        if is_picotool_usb_permission_error(stderr):
            msg = "Permission denied accessing USB device."
            if sys.platform.startswith("linux"):
                msg += f" {_RP2040_UDEV_HINT}"
            _LOGGER.error(msg)
        else:
            _LOGGER.error("picotool upload failed (exit code %d).", result.returncode)
        return 1

    return 0


def upload_program(
    config: ConfigType, args: ArgsProtocol, devices: list[str]
) -> tuple[int, str | None]:
    host = devices[0]
    port_type = get_port_type(host)
    ota_key = getattr(args, "ota_key", None)
    if factory := getattr(args, "factory", False):
        from esphome.cli.ota_upload import check_factory_args

        check_factory_args(args)
    if ota_key and port_type in (PortType.SERIAL, PortType.BOOTSEL):
        _LOGGER.warning(
            "The presented OTA key only applies to network uploads; ignored for %s",
            host,
        )

    if delta_from := getattr(args, "delta_from", None):
        _check_delta_from(config, args, port_type)

    platform_upload = platform_hooks.get_platform_hook(
        CORE.target_platform, "upload_program"
    )
    if platform_upload is not None and platform_upload(config, args, host):
        if ota_key and port_type not in (PortType.SERIAL, PortType.BOOTSEL):
            # A platform's own network path (nrf52 mcumgr) has no key handshake
            _LOGGER.warning(
                "The presented OTA key only applies to the %s OTA platform; "
                "ignored for %s",
                CONF_ESPHOME,
                host,
            )
        return 0, host

    # MQTT and MQTTIP are also OTA paths; MQTTIP gets resolved to a real IP later by
    # _resolve_network_devices(). Only SERIAL and BOOTSEL are non-OTA upload paths.
    is_partition_table = getattr(args, "partition_table", False)
    is_bootloader = getattr(args, "bootloader", False)
    option_string = "--partition-table" if is_partition_table else "--bootloader"
    if port_type in (PortType.SERIAL, PortType.BOOTSEL) and (
        is_partition_table or is_bootloader
    ):
        raise EsphomeError(
            f"The option {option_string} can only be used for Over The Air updates."
        )

    if port_type == PortType.BOOTSEL:
        exit_code = upload_using_picotool(config)
        # Return None for device - BOOTSEL can't be used for logging,
        # so command_run will show the interactive chooser for log source
        return exit_code, None

    if port_type == PortType.SERIAL:
        check_permissions(host)
        if factory:
            _LOGGER.info("A serial upload already flashes the complete factory image")

        exit_code = 1
        if CORE.is_esp32 or CORE.is_esp8266:
            file = getattr(args, "file", None)
            exit_code = upload_using_esptool(config, host, file, args.upload_speed)
        elif CORE.is_rp2 or CORE.is_libretiny:
            exit_code = upload_using_platformio(config, host)
        # else: Unknown target platform, exit_code remains 1

        return exit_code, host if exit_code == 0 else None

    requested_platform = getattr(args, "ota_platform", None)
    chosen_platform = _choose_ota_platform(config, requested_platform)

    # Resolve MQTT magic strings to actual IP addresses
    network_devices = _resolve_network_devices(devices, config, args)

    if chosen_platform == CONF_WEB_SERVER:
        if ota_key:
            raise EsphomeError(OTA_KEY_PLATFORM_ERROR)
        if delta_from:
            raise EsphomeError(DELTA_FROM_ROUTE_ERROR)
        if factory:
            option_string = "--factory"
        if is_partition_table or is_bootloader or factory:
            raise EsphomeError(
                f"{option_string} is only supported with the esphome OTA platform; "
                "the web_server OTA path can only update the firmware image."
            )
        binary = _app_ota_image(args)
        result = _upload_via_web_server(config, network_devices, binary)
        # The device now runs this image, so the next native upload patches from it
        if result[0] == 0 and (ota_conf := _delta_ota_conf(config)) is not None:
            from esphome.cli.delta_upload import keep_base

            keep_base(binary, ota_conf)
        return result

    from esphome.cli import ota_upload

    if factory:
        return ota_upload.upload_factory_image(config, network_devices, args)
    return ota_upload.upload_via_native_api(config, network_devices, args)


def _ota_upload_platforms(config: ConfigType) -> dict[str, None]:
    """The network OTA platforms the config provides, one entry each, in
    config order; the web_server final-validate hook merges duplicates."""
    return {
        ota_platform: None
        for ota_item in config.get(CONF_OTA, [])
        if (ota_platform := ota_item.get(CONF_PLATFORM))
        in (CONF_ESPHOME, CONF_WEB_SERVER)
    }


def _choose_ota_platform(config: ConfigType, requested: str | None) -> str:
    """Pick the OTA platform to use, optionally honoring ``--ota-platform``.

    Default behavior prefers ``esphome`` (native API) when it is configured.
    The native API uses challenge-response auth with MD5/SHA256 hashing of a
    server-issued nonce, so the password is never sent over the wire; the
    ``web_server`` path uses HTTP Basic auth which transmits credentials in
    cleartext over the LAN. (The native path also compresses the upload:
    gzip on ESP8266 and RP2040, which inflate it at reboot, and a deflate
    stream on ESP32/LibreTiny, which inflate it as it arrives.) Falls back to
    ``web_server`` only when that is the only available platform.
    """
    available = _ota_upload_platforms(config)
    if not available:
        raise EsphomeError(
            f"Cannot upload Over the Air as the {CONF_OTA} configuration is not "
            f"present or does not include {CONF_PLATFORM}: {CONF_ESPHOME} or "
            f"{CONF_PLATFORM}: {CONF_WEB_SERVER}"
        )

    if requested is not None:
        if requested not in available:
            raise EsphomeError(
                f"--ota-platform {requested} was requested but the configuration "
                f"only provides: {', '.join(available)}"
            )
        return requested

    if CONF_ESPHOME in available:
        return CONF_ESPHOME
    return CONF_WEB_SERVER


def _old_key_notice(config: ConfigType) -> None:
    """After `run`, whose image was just built from this config; a plain
    `upload` may send a stale image that still carries the previous key."""
    from esphome import espota2

    for item in espota2.esphome_ota_items(config):
        if (item.get(CONF_ENCRYPTION) or {}).get(espota2.CONF_OLD_KEY):
            _LOGGER.warning(espota2.OLD_KEY_REMOVE_NOTICE)


def _upload_via_web_server(
    config: ConfigType, network_devices: list[str], binary: Path
) -> tuple[int, str | None]:
    from esphome import web_server_ota
    from esphome.espota2 import esphome_ota_items
    from esphome.web_server_helpers import get_web_server_connection

    if any(
        ota_item.get(CONF_ENCRYPTION) is not None
        for ota_item in esphome_ota_items(config)
    ):
        _LOGGER.warning(
            "This config has OTA encryption, but the web_server OTA path sends "
            "the image over plaintext HTTP; use the esphome OTA platform to "
            "keep it confidential"
        )
    remote_port, username, password = get_web_server_connection(config)
    return web_server_ota.run_ota(
        network_devices, remote_port, username, password, binary
    )
