# PYTHON_ARGCOMPLETE_OK
import argparse
from collections.abc import Callable
from contextlib import suppress
import functools
import hashlib
import importlib
import logging
import os
from pathlib import Path
import platform
import re
import sys
import time
from typing import TYPE_CHECKING, NamedTuple, Protocol

# Note: Do not import modules from esphome.components here, as this would
# cause them to be loaded before external components are processed, resulting
# in the built-in version being used instead of the external component one.
from esphome import const, platform_hooks
from esphome.build_helpers.native import native_backend
from esphome.const import (
    ARGUMENT_HELP_DEVICE,
    BUNDLE_EXTENSION,
    CONF_API,
    CONF_BAUD_RATE,
    CONF_BROKER,
    CONF_DEASSERT_RTS_DTR,
    CONF_DISABLED,
    CONF_DISCOVER_IP,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_KEY,
    CONF_LEVEL,
    CONF_LOG,
    CONF_LOG_TOPIC,
    CONF_LOGGER,
    CONF_MDNS,
    CONF_MQTT,
    CONF_NAME_ADD_MAC_SUFFIX,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PLATFORM,
    CONF_PLATFORMIO_OPTIONS,
    CONF_PORT,
    CONF_SUBSTITUTIONS,
    CONF_TOPIC,
    CONF_WEB_SERVER,
    CONF_WIFI,
    ENV_NOGITIGNORE,
    KEY_CORE,
    KEY_ESP32,
    KEY_TARGET_PLATFORM,
    KEY_VARIANT,
    PLATFORM_HOST,
    SECRETS_FILES,
    ErrorFormat,
    Toolchain,
)
from esphome.core import CORE, EsphomeError, coroutine
from esphome.enum import StrEnum
from esphome.helpers import IS_MACOS, get_bool_env, indent, is_ip_address
from esphome.log import AnsiFore, color, setup_log
from esphome.ota_image import (
    ESP_IMAGE_HEADER_MAGIC,
    ESP_PARTITION_MAGIC,
    ESP_PARTITION_MAGIC_MD5,
    SignedOtaSigning,
    signed_ota_signing,
)
from esphome.stacktrace import LogLineProcessor
from esphome.types import ConfigType
from esphome.upload_targets import PortType, get_port_type
from esphome.util import (
    ESPHOME_COMMAND,
    PICOTOOL_PACKAGE,
    FlashImage,
    detect_rp2040_bootsel,
    get_picotool_path,
    get_serial_ports,
    is_picotool_usb_permission_error,
    list_yaml_files,
    read_secret_line,
    run_external_command,
    run_external_process,
    safe_print,
)

if TYPE_CHECKING:
    import threading

# Keep expensive imports (zeroconf, writer, yaml_util, etc.) out of this
# module's top level. Every `esphome` invocation — including fast paths
# like `esphome version` — pays the cost of what's imported here before
# any command runs. Import inside the function that needs it instead.
# `script/check_import_time.py` enforces a budget in CI.

_LOGGER = logging.getLogger(__name__)


# Maximum buffer size for serial log reading to prevent unbounded memory growth
SERIAL_BUFFER_MAX_SIZE = 65536

_RP2040_BOOTSEL_INSTRUCTIONS = (
    "To enter BOOTSEL mode:\n"
    "  1. Unplug the device\n"
    "  2. Hold the BOOT/BOOTSEL button\n"
    "  3. Plug in the USB cable while holding the button\n"
    "  4. Release the button - the device should appear as a USB drive (RPI-RP2)\n"
    "Then run the upload command again."
)

_RP2040_UDEV_HINT = (
    "You may need to add a udev rule for RP2040 devices. "
    "See: https://github.com/raspberrypi/picotool"
    "/blob/master/udev/60-picotool.rules"
)

# Special non-component keys that appear in configs
_NON_COMPONENT_KEYS = frozenset(
    {
        CONF_ESPHOME,
        "substitutions",
        "packages",
        "globals",
        "external_components",
        "<<",
    }
)


def detect_external_components(config: ConfigType) -> set[str]:
    """Detect external/custom components in the configuration.

    External components are those that appear in the config but are not
    part of ESPHome's built-in components and are not special config keys.

    Args:
        config: The ESPHome configuration dictionary

    Returns:
        A set of external component names
    """
    from esphome.analyze_memory.helpers import get_esphome_components

    builtin_components = get_esphome_components()
    return {
        key
        for key in config
        if key not in builtin_components and key not in _NON_COMPONENT_KEYS
    }


class ArgsProtocol(Protocol):
    device: list[str] | None
    reset: bool
    username: str | None
    password: str | None
    client_id: str | None
    topic: str | None
    file: str | None
    no_logs: bool
    only_generate: bool
    skip_bootloader: bool
    show_secrets: bool
    dashboard: bool
    configuration: str
    name: str
    upload_speed: str | None


def choose_prompt(options, purpose: str = None):
    if not options:
        raise EsphomeError(
            "Found no valid options for upload/logging, please make sure relevant "
            "sections (ota, api, mqtt, ...) are in your configuration and/or the "
            "device is plugged in."
        )

    if len(options) == 1:
        return options[0][1]

    safe_print(
        f"Found multiple options{f' for {purpose}' if purpose else ''}, please choose one:"
    )
    for i, (desc, _) in enumerate(options):
        safe_print(f"  [{i + 1}] {desc}")

    while True:
        opt = input("(number): ")
        if opt in options:
            opt = options.index(opt)
            break
        try:
            opt = int(opt)
            if opt < 1 or opt > len(options):
                raise ValueError
            break
        except ValueError:
            safe_print(color(AnsiFore.RED, f"Invalid option: '{opt}'"))
    return options[opt - 1][1]


class Purpose(StrEnum):
    UPLOADING = "uploading"
    LOGGING = "logging"


# Magic MQTT port types that require special handling
_MQTT_PORT_TYPES = frozenset({PortType.MQTT, PortType.MQTTIP})


def _resolve_with_cache(address: str, purpose: Purpose) -> list[str]:
    """Resolve an address using cache if available, otherwise return the address itself."""
    if CORE.address_cache and (cached := CORE.address_cache.get_addresses(address)):
        _LOGGER.debug("Using cached addresses for %s: %s", purpose.value, cached)
        return cached
    return [address]


def _populate_mdns_cache(hosts_to_addresses: dict[str, list[str]]) -> None:
    """Store discovered ``host -> [ips]`` entries in ``CORE.address_cache``.

    Ensures ``CORE.address_cache`` exists, then records each mDNS hostname so
    the downstream resolution path (``resolve_ip_address``) can skip opening a
    second Zeroconf client.
    """
    from esphome.address_cache import AddressCache

    if CORE.address_cache is None:
        CORE.address_cache = AddressCache()
    for host, addresses in hosts_to_addresses.items():
        if addresses:
            _LOGGER.debug("Caching mDNS result %s -> %s", host, addresses)
        CORE.address_cache.add_mdns_addresses(host, addresses)


def _discover_mac_suffix_devices() -> list[str] | None:
    """Discover ``<name>-<mac>.local`` devices and cache their IPs.

    Returns:
        - ``None`` when discovery isn't applicable (``name_add_mac_suffix`` off,
          mDNS disabled, or ``CORE.address`` isn't a ``.local`` mDNS address).
          Callers should then fall back to whatever default OTA address they
          normally use.
        - ``[]`` when discovery ran but found nothing. Callers should NOT fall
          back to the base name: with ``name_add_mac_suffix`` enabled, the base
          name by definition doesn't exist on the network.
        - A non-empty sorted list of ``.local`` hostnames on success.

    Populates ``CORE.address_cache`` so downstream resolution (``espota2`` or
    ``aioesphomeapi`` via :func:`_resolve_network_devices`) reuses the IPs we
    already have without opening a second Zeroconf client.
    """
    if not (has_name_add_mac_suffix() and has_mdns() and has_mdns_address()):
        return None
    from esphome.zeroconf import discover_mdns_devices

    _LOGGER.info("Discovering devices...")
    if not (discovered := discover_mdns_devices(CORE.name)):
        _LOGGER.warning(
            "No devices matching '%s-<mac>.local' were discovered.", CORE.name
        )
        return []
    _populate_mdns_cache(discovered)
    return list(discovered)


def _ota_hostnames_for_default(purpose: Purpose) -> list[str]:
    """Return OTA hostname(s) for the ``--device OTA`` / default-resolve path.

    When ``name_add_mac_suffix`` is enabled, returns discovered
    ``<name>-<mac>.local`` hostnames (possibly empty — in which case the
    caller should not fall back to the base name). Otherwise falls back to
    the cache-resolved ``CORE.address``.
    """
    if (discovered := _discover_mac_suffix_devices()) is not None:
        return discovered
    return _resolve_with_cache(CORE.address, purpose)


def _unresolved_default_error(purpose: Purpose, defaults: list[str]) -> str:
    """Build the error when a default device target produced no usable host.

    When the OTA default was requested and the address resolves but the config
    lacks the transport the purpose needs (``api:`` for logs, an ``ota:``
    platform for uploads), name that gap instead of the misleading
    "could not be resolved" / set-use_address hint.
    """
    if "OTA" in defaults and has_resolvable_address():
        if purpose == Purpose.LOGGING and not has_api():
            return (
                "Cannot view logs over the network: no 'api:' component is "
                "configured. Add an 'api:' component, enable MQTT logging, add a "
                "'web_server:' component, or view logs over USB."
            )
        if purpose == Purpose.UPLOADING and not has_ota():
            return (
                "Cannot upload over the network: no 'ota:' platform is "
                "configured. Add an 'ota:' platform, or upload over USB."
            )
    if CORE.dashboard:
        hint = "If you know the IP, set 'use_address' in your network config."
    else:
        hint = "If you know the IP, try --device <IP>"
    return (
        f"All specified devices {defaults} could not be resolved. "
        f"Is the device connected to the network? {hint}"
    )


def choose_upload_log_host(
    default: list[str] | str | None,
    check_default: str | None,
    purpose: Purpose,
) -> list[str]:
    # Convert to list for uniform handling
    defaults = [default] if isinstance(default, str) else default or []

    # If devices specified, resolve them
    if defaults:
        resolved: list[str] = []
        for device in defaults:
            if device == "SERIAL":
                serial_ports = get_serial_ports()
                if not serial_ports:
                    _LOGGER.warning("No serial ports found, skipping SERIAL device")
                    continue
                options = [
                    (f"{port.path} ({port.description})", port.path)
                    for port in serial_ports
                ]
                resolved.append(choose_prompt(options, purpose=purpose))
            elif device == "OTA":
                # Logs can stream over a network transport via the native API
                # or the web_server HTTP SSE feed.
                network_logging = has_api() or has_web_server_logging()
                # ensure IP addresses are used first
                if is_ip_address(CORE.address) and (
                    (purpose == Purpose.LOGGING and network_logging)
                    or (purpose == Purpose.UPLOADING and has_ota())
                ):
                    resolved.extend(_resolve_with_cache(CORE.address, purpose))

                if purpose == Purpose.LOGGING:
                    if has_api() and has_mqtt_ip_lookup():
                        resolved.append("MQTTIP")

                    if has_mqtt_logging():
                        resolved.append("MQTT")

                    if (
                        network_logging
                        and has_non_ip_address()
                        and has_resolvable_address()
                    ):
                        resolved.extend(_ota_hostnames_for_default(purpose))

                elif purpose == Purpose.UPLOADING:
                    if has_ota() and has_mqtt_ip_lookup():
                        resolved.append("MQTTIP")

                    if has_ota() and has_non_ip_address() and has_resolvable_address():
                        resolved.extend(_ota_hostnames_for_default(purpose))
            else:
                resolved.append(device)
        if not resolved:
            raise EsphomeError(_unresolved_default_error(purpose, defaults))
        return resolved

    # No devices specified, show interactive chooser
    options = [
        (f"{port.path} ({port.description})", port.path) for port in get_serial_ports()
    ]

    # Add RP2040 BOOTSEL device option when uploading
    bootsel_permission_error = False
    if (
        purpose == Purpose.UPLOADING
        and CORE.is_rp2
        and (picotool := _find_picotool()) is not None
    ):
        bootsel = detect_rp2040_bootsel(picotool)
        if bootsel.device_count > 0:
            options.append(("RP2040 BOOTSEL (via picotool)", "BOOTSEL"))
        elif bootsel.permission_error:
            bootsel_permission_error = True

    # Annotate the OTA chooser entry only in the non-default case: when the
    # config has web_server OTA but no native API OTA, the upload will fall
    # through to the HTTP path and the user benefits from seeing that
    # explicitly. The native-API path is the default and gets a plain label
    # to avoid noise on the most common scenario. For LOGGING the OTA
    # transport doesn't apply, so always leave the label plain.
    if purpose == Purpose.UPLOADING and not has_native_ota() and has_web_server_ota():
        ota_suffix = " via web_server"
    else:
        ota_suffix = ""

    def add_ota_options() -> None:
        """Add OTA options, using mDNS discovery if name_add_mac_suffix is enabled."""
        if (discovered := _discover_mac_suffix_devices()) is not None:
            # Discovery was applicable. Use whatever we found — on empty,
            # intentionally skip the base-name fallback since with
            # name_add_mac_suffix on, the base name doesn't exist on the net.
            for host in discovered:
                options.append((f"Over The Air{ota_suffix} ({host})", host))
        elif has_resolvable_address():
            options.append((f"Over The Air{ota_suffix} ({CORE.address})", CORE.address))
        if has_mqtt_ip_lookup():
            options.append((f"Over The Air{ota_suffix} (MQTT IP lookup)", "MQTTIP"))

    if purpose == Purpose.LOGGING:
        if has_mqtt_logging():
            mqtt_config = CORE.config[CONF_MQTT]
            options.append((f"MQTT ({mqtt_config[CONF_BROKER]})", "MQTT"))

        if has_api() or has_web_server_logging():
            add_ota_options()

    elif purpose == Purpose.UPLOADING and has_ota():
        add_ota_options()

    # Show helpful BOOTSEL instructions for RP2040 when no BOOTSEL device is found
    if (
        purpose == Purpose.UPLOADING
        and CORE.is_rp2
        and not any(get_port_type(opt[1]) == PortType.BOOTSEL for opt in options)
    ):
        if bootsel_permission_error:
            _LOGGER.warning(
                "An RP2040 device in BOOTSEL mode was detected but could "
                "not be accessed due to USB permissions."
            )
            if sys.platform.startswith("linux"):
                _LOGGER.warning(_RP2040_UDEV_HINT)
        if not options:
            raise EsphomeError(
                f"No RP2040 device found. {_RP2040_BOOTSEL_INSTRUCTIONS}"
            )
        _LOGGER.info("Tip: %s", _RP2040_BOOTSEL_INSTRUCTIONS)

    if check_default is not None and check_default in [opt[1] for opt in options]:
        return [check_default]
    return [choose_prompt(options, purpose=purpose)]


def has_mqtt_logging() -> bool:
    """Check if MQTT logging is available."""
    if CONF_MQTT not in CORE.config:
        return False

    mqtt_config = CORE.config[CONF_MQTT]

    # enabled by default
    if CONF_LOG_TOPIC not in mqtt_config:
        return True

    log_topic = mqtt_config[CONF_LOG_TOPIC]
    if log_topic is None:
        return False

    if CONF_TOPIC not in log_topic:
        return False

    return log_topic.get(CONF_LEVEL, None) != "NONE"


def has_mqtt() -> bool:
    """Check if MQTT is available."""
    return CONF_MQTT in CORE.config


def has_api() -> bool:
    """Check if API is available."""
    return CONF_API in CORE.config


def has_ota() -> bool:
    """Check if any network OTA upload is available.

    True if the config exposes ``platform: esphome`` (native API OTA),
    ``platform: web_server`` (HTTP OTA), or a network OTA that the target
    platform uploads to itself (nRF52 SMP over UDP). The OTA discovery path
    treats them interchangeably; ``upload_program`` picks the actual transport.
    """
    return has_native_ota() or has_web_server_ota() or has_platform_network_ota()


def has_platform_network_ota() -> bool:
    """Check if the target platform's ``has_network_ota`` hook reports a network OTA."""
    if (target := CORE.target_platform) is None:
        return False
    hook = platform_hooks.get_platform_hook(target, "has_network_ota")
    return hook is not None and hook(CORE.config)


def has_native_ota() -> bool:
    """Check if native API OTA upload is available (``platform: esphome``)."""
    from esphome.espota2 import esphome_ota_items

    return bool(esphome_ota_items(CORE.config))


def has_web_server_ota() -> bool:
    """Check if web_server OTA upload is available (``platform: web_server``)."""
    if CONF_OTA not in CORE.config:
        return False
    return any(
        ota_item.get(CONF_PLATFORM) == CONF_WEB_SERVER
        for ota_item in CORE.config[CONF_OTA]
    )


def has_web_server_logging() -> bool:
    """Check if logs can be streamed over the web_server HTTP SSE endpoint.

    The ``web_server`` component exposes a ``/events`` Server-Sent Events
    stream that carries ``event: log`` frames. This requires the ``log`` option
    enabled (default).
    """
    web_conf = CORE.config.get(CONF_WEB_SERVER)
    if web_conf is None:
        return False
    return web_conf.get(CONF_LOG, True)


def has_mqtt_ip_lookup() -> bool:
    """Check if MQTT is available and IP lookup is supported."""
    if CONF_MQTT not in CORE.config:
        return False
    # Default Enabled
    if CONF_DISCOVER_IP not in CORE.config[CONF_MQTT]:
        return True
    return CORE.config[CONF_MQTT][CONF_DISCOVER_IP]


def has_mdns() -> bool:
    """Check if MDNS is available."""
    return CONF_MDNS not in CORE.config or not CORE.config[CONF_MDNS][CONF_DISABLED]


def has_non_ip_address() -> bool:
    """Check if ``CORE.address`` is set and is not an IP address."""
    return CORE.address is not None and not is_ip_address(CORE.address)


def has_mdns_address() -> bool:
    """Check if ``CORE.address`` is a ``.local`` mDNS hostname."""
    return CORE.address is not None and CORE.address.endswith(".local")


def has_ip_address() -> bool:
    """Check if ``CORE.address`` is a valid IP address."""
    return CORE.address is not None and is_ip_address(CORE.address)


def has_resolvable_address() -> bool:
    """Check if ``CORE.address`` is resolvable (via mDNS, DNS, or is an IP address)."""
    # Any address (IP, mDNS hostname, or regular DNS hostname) is resolvable
    # The resolve_ip_address() function in helpers.py handles all types via AsyncResolver
    if CORE.address is None:
        return False

    if has_ip_address():
        return True

    # device-builder pre-resolves the device and passes the IPs via
    # --mdns-address-cache/--dns-address-cache; honor a cached address even when the
    # device has mDNS disabled (e.g. a .local host found via ping).
    if CORE.address_cache and CORE.address_cache.get_addresses(CORE.address):
        return True

    if has_mdns():
        return True

    # .local mDNS hostnames are only resolvable if mDNS is enabled
    return not has_mdns_address()


def has_name_add_mac_suffix() -> bool:
    """Check if name_add_mac_suffix is enabled in the config."""
    if CORE.config is None:
        return False
    esphome_config = CORE.config.get(CONF_ESPHOME, {})
    return esphome_config.get(CONF_NAME_ADD_MAC_SUFFIX, False)


def mqtt_get_ip(
    config: ConfigType,
    username: str,
    password: str,
    client_id: str,
    stop_event: "threading.Event | None" = None,
) -> list[str]:
    from esphome import mqtt

    return mqtt.get_esphome_device_ip(
        config, username, password, client_id, stop_event=stop_event
    )


def _add_network_device(device: str, network_devices: list[str]) -> None:
    """Append a device to the list, expanding it through ``CORE.address_cache``.

    If the hostname is already in the address cache (e.g. populated by mDNS
    discovery), substitute the cached IPs so aioesphomeapi doesn't open its
    own Zeroconf to re-resolve it. Duplicates are dropped.
    """
    if CORE.address_cache and (cached := CORE.address_cache.get_addresses(device)):
        network_devices.extend(addr for addr in cached if addr not in network_devices)
    elif device not in network_devices:
        network_devices.append(device)


def _split_network_devices(devices: list[str]) -> tuple[list[str], bool]:
    """Split the device list into direct addresses and an MQTT-lookup flag.

    Direct addresses are expanded through ``CORE.address_cache`` and deduped
    the same way ``_resolve_network_devices`` does; MQTT/MQTTIP magic strings
    are not resolved, only reported via the returned bool so the caller can
    defer the broker lookup.
    """
    network_devices: list[str] = []
    has_mqtt_lookup = False
    for device in devices:
        if get_port_type(device) in _MQTT_PORT_TYPES:
            has_mqtt_lookup = True
        else:
            _add_network_device(device, network_devices)
    return network_devices, has_mqtt_lookup


def _resolve_network_devices(
    devices: list[str], config: ConfigType, args: ArgsProtocol
) -> list[str]:
    """Resolve device list, converting MQTT magic strings to actual IP addresses.

    This function filters the devices list to:
    - Replace MQTT/MQTTIP magic strings with actual IP addresses via MQTT lookup
    - Expand hostnames that are already in ``CORE.address_cache`` to their
      cached IPs so downstream code (e.g. aioesphomeapi) doesn't open a second
      Zeroconf client to resolve them
    - Deduplicate addresses while preserving order
    - Only resolve MQTT once even if multiple MQTT strings are present
    - If MQTT resolution fails, log a warning and continue with other devices

    Args:
        devices: List of device identifiers (IPs, hostnames, or magic strings)
        config: ESPHome configuration
        args: Command-line arguments containing MQTT credentials

    Returns:
        List of network addresses suitable for connection attempts
    """
    network_devices: list[str] = []
    mqtt_resolved: bool = False

    for device in devices:
        port_type = get_port_type(device)
        if port_type in _MQTT_PORT_TYPES:
            # Only resolve MQTT once, even if multiple MQTT entries
            if not mqtt_resolved:
                mqtt_ips = _mqtt_get_ip_or_warn(
                    config, args.username, args.password, args.client_id
                )
                network_devices.extend(
                    addr for addr in mqtt_ips if addr not in network_devices
                )
                mqtt_resolved = True
            continue

        _add_network_device(device, network_devices)

    return network_devices


def _mqtt_get_ip_or_warn(
    config: ConfigType,
    username: str,
    password: str,
    client_id: str,
    stop_event: "threading.Event | None" = None,
) -> list[str]:
    """Look up the device IP via MQTT, returning [] with a warning on failure.

    This owns the failure policy for MQTT IP discovery on paths that have
    other addresses to fall back on: a broker problem must not abort the
    operation. Also used as the deferred resolver handed to ``run_logs``,
    where it runs in a worker thread.
    """
    try:
        return mqtt_get_ip(config, username, password, client_id, stop_event=stop_event)
    except EsphomeError as err:
        _LOGGER.warning(
            "MQTT IP discovery failed (%s), will try other devices if available",
            err,
        )
        return []


def run_miniterm(config: ConfigType, port: str, args) -> int:
    from datetime import datetime

    from aioesphomeapi import LogParser
    import serial

    if CONF_LOGGER not in config:
        _LOGGER.info("Logger is not enabled. Not starting UART logs.")
        return 1
    baud_rate = config["logger"][CONF_BAUD_RATE]
    if baud_rate == 0:
        _LOGGER.info("UART logging is disabled (baud_rate=0). Not starting UART logs.")
        return 1
    _LOGGER.info("Starting log output from %s with baud rate %s", port, baud_rate)

    # Decoder resolution, crash isolation, and disable-after-failure
    # all live in LogLineProcessor, shared with the API log path.
    processor = LogLineProcessor(config, CORE.target_platform)
    ser = serial.Serial()
    ser.baudrate = baud_rate
    ser.port = port

    # We can't set to False by default since it leads to toggling and hence
    # ESP32 resets on some platforms.
    if config["logger"][CONF_DEASSERT_RTS_DTR] or args.reset:
        ser.dtr = False
        ser.rts = False

    parser = LogParser()
    tries = 0
    while tries < 5:
        try:
            with ser:
                buffer = b""
                ser.timeout = 0.1  # 100ms timeout for non-blocking reads
                while True:
                    try:
                        # Read all available data and timestamp it
                        chunk = ser.read(ser.in_waiting or 1)
                        if not chunk:
                            continue
                        time_ = datetime.now().astimezone()
                        milliseconds = time_.microsecond // 1000
                        time_str = f"[{time_.hour:02}:{time_.minute:02}:{time_.second:02}.{milliseconds:03}]"

                        # Add to buffer and process complete lines
                        # Limit buffer size to prevent unbounded memory growth
                        # if device sends data without newlines
                        buffer += chunk
                        if len(buffer) > SERIAL_BUFFER_MAX_SIZE:
                            buffer = buffer[-SERIAL_BUFFER_MAX_SIZE:]
                        while b"\n" in buffer:
                            raw_line, buffer = buffer.split(b"\n", 1)
                            line = raw_line.replace(b"\r", b"").decode(
                                "utf8", "backslashreplace"
                            )
                            safe_print(parser.parse_line(line, time_str))
                            processor.process_line(line)
                    except serial.SerialException:
                        _LOGGER.error("Serial port closed!")
                        return 0
        except serial.SerialException:
            tries += 1
            time.sleep(1)
    if tries >= 5:
        _LOGGER.error("Could not connect to serial port %s", port)
        return 1

    return 0


def _wrap_to_code(name, comp, yaml_util):
    import esphome.codegen as cg

    coro = coroutine(comp.to_code)

    @functools.wraps(comp.to_code)
    async def wrapped(conf):
        cg.add(cg.LineComment(f"{name}:"))
        if comp.config_schema is not None:
            # sort_keys: voluptuous fills defaults in set order, so an
            # unsorted dump would churn main.cpp and relink every run
            conf_str = yaml_util.dump(conf, sort_keys=True)
            conf_str = conf_str.replace("//", "")
            # remove trailing \ to avoid multi-line comment warning
            conf_str = conf_str.replace("\\\n", "\n")
            cg.add(cg.LineComment(indent(conf_str)))
        await coro(conf)

    if hasattr(coro, "priority"):
        wrapped.priority = coro.priority
    return wrapped


def write_cpp(config: ConfigType) -> int:
    from esphome import writer

    # Refresh the storage sidecar and clean an incompatible previous build
    # before regenerating any sources. This may full-wipe the build dir, so it
    # has to run before write_cpp_file writes src/.
    writer.update_storage_json()

    if not get_bool_env(ENV_NOGITIGNORE):
        writer.write_gitignore()
    writer.check_build_tree_not_tracked()

    generate_cpp_contents(config)
    return write_cpp_file()


def generate_cpp_contents(config: ConfigType) -> None:
    from esphome import yaml_util
    from esphome.config import iter_component_configs
    from esphome.cpp_helpers import emit_empty_slot_lists

    _LOGGER.info("Generating C++ source...")

    for name, component, conf in iter_component_configs(CORE.config):
        if component.to_code is not None:
            coro = _wrap_to_code(name, component, yaml_util)
            CORE.add_job(coro, conf)
    # after every to_code, so it sees each slot request
    CORE.add_job(emit_empty_slot_lists)

    CORE.flush_tasks()


def write_cpp_file() -> int:
    from esphome import writer

    code_s = indent(CORE.cpp_main_section)
    writer.write_cpp(code_s)

    if CORE.using_toolchain_esp_idf:
        from esphome.build_gen import espidf

        espidf.write_project()
    elif not CORE.using_native_toolchain:
        # Other native builds generate their project at compile time;
        # never write a platformio.ini for them
        from esphome.build_gen import platformio

        platformio.write_project()

    return 0


def compile_program(args: ArgsProtocol, config: ConfigType) -> int:
    if CORE.skip_bootloader and not (CORE.is_esp32 and CORE.using_toolchain_esp_idf):
        # Debug only: an orchestrator cannot see YAML toolchain overrides,
        # so this is its expected no-op, and a full build is safe.
        _LOGGER.debug(
            "--skip-bootloader ignored: only supported on ESP32 with the "
            "esp-idf toolchain"
        )
        CORE.skip_bootloader = False
    # Keep this gate here, NOT in config validation: device-builder needs
    # `esphome config` to keep succeeding with placeholders so onboarding can run.
    if CONF_WIFI in config:
        from esphome.components.wifi import check_placeholder_credentials

        check_placeholder_credentials(config)

    # Keep this here, NOT in codegen: config-hash and --only-generate must keep
    # working on machines that cannot run the toolchain.
    if CORE.is_esp8266 and CORE.using_toolchain_platformio:
        from esphome.components.esp8266 import check_rosetta

        check_rosetta()

    # NOTE: "Build path:" format is parsed by script/ci_memory_impact_extract.py
    # If you change this format, update the regex in that script as well
    _LOGGER.info("Compiling app... Build path: %s", CORE.build_path)

    module = importlib.import_module("esphome.components." + CORE.target_platform)
    platform_run_compile = getattr(module, "run_compile", None)
    if platform_run_compile is not None and platform_run_compile(args, config):
        pass
    elif CORE.using_toolchain_esp_idf:
        from esphome.espidf import toolchain

        rc = toolchain.run_compile(config, CORE.verbose)
        if rc != 0:
            return rc

        # Create factory.bin and ota.bin
        if not toolchain.create_factory_bin():
            # A build whose factory image could not be produced must not
            # exit 0; downloads would serve an image from an older build.
            return 1
        toolchain.create_ota_bin()
        toolchain.check_elf()
        from esphome.build_helpers.idedata import warn_if_idedata_missing

        warn_if_idedata_missing(toolchain.get_idedata)
    elif CORE.using_native_toolchain:
        raise EsphomeError(
            f"Toolchain '{CORE.toolchain.value}' resolved but no platform "
            "backend claimed the build"
        )
    else:
        from esphome.platformio import toolchain

        rc = toolchain.run_compile(config, CORE.verbose)
        if rc != 0:
            return rc

        idedata = toolchain.get_idedata(config)
        if idedata is None:
            return 1

    # Check if firmware was rebuilt and emit build_info + create manifest
    _check_and_emit_build_info()

    return 0


def _check_and_emit_build_info() -> None:
    """Check if firmware was rebuilt and emit build_info."""
    import json

    firmware_path = CORE.firmware_bin
    build_info_json_path = CORE.relative_build_path("build_info.json")

    # Check if both files exist
    if not firmware_path.exists() or not build_info_json_path.exists():
        return

    # Check if firmware is newer than build_info (indicating a relink occurred)
    if firmware_path.stat().st_mtime <= build_info_json_path.stat().st_mtime:
        return

    # Read build_info from JSON
    try:
        with build_info_json_path.open(encoding="utf-8") as f:
            build_info = json.load(f)
    except (OSError, json.JSONDecodeError) as e:
        _LOGGER.debug("Failed to read build_info: %s", e)
        return

    config_hash = build_info.get("config_hash")
    build_time_str = build_info.get("build_time_str")

    if config_hash is None or build_time_str is None:
        return

    # Emit build_info with human-readable time
    _LOGGER.info(
        "Build Info: config_hash=0x%08x build_time_str=%s", config_hash, build_time_str
    )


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
            raise EsphomeError(
                _missing_image_hint()
                or f"{image} does not exist; compile the configuration first"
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


def _find_picotool() -> Path | None:
    """Find the picotool binary from PlatformIO packages."""
    from esphome.platformio import toolchain

    try:
        idedata = toolchain.get_idedata(CORE.config)
    except Exception:  # noqa: BLE001  # pylint: disable=broad-except
        return None
    return get_picotool_path(idedata.cc_path)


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


def _wait_for_serial_port(
    port: str | None = None,
    timeout: float = 30.0,
    known_ports: set[str] | None = None,
) -> None:
    """Wait for a serial port to appear, e.g. after a device reboot.

    USB-CDC devices disappear briefly after flashing while the device
    reboots and re-enumerates on the USB bus.

    If port is given, wait for that specific path. If known_ports is
    given, wait for a new port that wasn't in the set. Otherwise wait
    for any serial port to appear.
    """

    def _port_found() -> bool:
        if port is not None:
            if os.name == "posix":
                return Path(port).exists()
            return any(p.path == port for p in get_serial_ports())
        ports = get_serial_ports()
        if known_ports is not None:
            return any(p.path not in known_ports for p in ports)
        return bool(ports)

    if _port_found():
        return
    if port is not None:
        _LOGGER.info("Waiting for %s to come online...", port)
    else:
        _LOGGER.info("Waiting for device to reboot...")
    start = time.monotonic()
    while time.monotonic() - start < timeout:
        time.sleep(0.05)
        if _port_found():
            time.sleep(0.05)
            return


def check_permissions(port: str):
    if os.name == "posix" and get_port_type(port) == PortType.SERIAL:
        # Check if we can open selected serial port
        if not os.access(port, os.F_OK):
            raise EsphomeError(
                "The selected serial port does not exist. To resolve this issue, "
                "check that the device is connected to this computer with a USB cable and that "
                "the USB cable can be used for data and is not a power-only cable."
            )
        if not (os.access(port, os.R_OK | os.W_OK)):
            import getpass

            raise EsphomeError(
                "You do not have read or write permission on the selected serial port. "
                "To resolve this issue, you can add your user to the dialout group "
                f"by running the following command: sudo usermod -a -G dialout {getpass.getuser()}. "
                "You will need to log out & back in or reboot to activate the new group access."
            )


def upload_program(
    config: ConfigType, args: ArgsProtocol, devices: list[str]
) -> tuple[int, str | None]:
    host = devices[0]
    port_type = get_port_type(host)
    ota_key = getattr(args, "ota_key", None)
    if factory := getattr(args, "factory", False):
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
    if ota_key and port_type in (PortType.SERIAL, PortType.BOOTSEL):
        _LOGGER.warning(
            "The presented OTA key only applies to network uploads; ignored for %s",
            host,
        )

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
        if factory:
            option_string = "--factory"
        if is_partition_table or is_bootloader or factory:
            raise EsphomeError(
                f"{option_string} is only supported with the esphome OTA platform; "
                "the web_server OTA path can only update the firmware image."
            )
        return _upload_via_web_server(config, network_devices, _app_ota_image(args))

    if factory:
        return _upload_factory_image(config, network_devices, args)
    return _upload_via_native_api(config, network_devices, args)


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


def _esphome_ota_conf(config: ConfigType) -> ConfigType | None:
    """The validated esphome OTA platform block, if configured."""
    from esphome.espota2 import esphome_ota_items

    return next(iter(esphome_ota_items(config)), None)


def _app_ota_image(args: ArgsProtocol) -> Path:
    """The file an app update sends: ``--file`` or the build output, as the
    target platform's ota_image hook picks it."""
    binary = CORE.firmware_bin
    if (file := getattr(args, "file", None)) is not None:
        binary = Path(file)
    ota_image = platform_hooks.get_platform_hook(CORE.target_platform, "ota_image")
    return ota_image(binary) if ota_image is not None else binary


def _check_partition_access(ota_conf: ConfigType, option_string: str) -> None:
    if not ota_conf.get("allow_partition_access"):
        raise EsphomeError(
            f"The option {option_string} requires 'allow_partition_access: true' on the "
            "esphome OTA platform in the device's YAML configuration. Add it, recompile, "
            f"flash a build with the option enabled, and then retry {option_string}."
        )


def _missing_image_hint() -> str | None:
    """The native toolchain's explanation of why it has no image to send."""
    if native := native_backend():
        return getattr(native, "missing_image_hint", lambda: None)()
    return None


def _raise_missing_bootloader_hint() -> None:
    if hint := _missing_image_hint():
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
        from esphome import espota2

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
    from esphome import espota2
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


def _upload_via_native_api(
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

    return session.run_ota(network_devices, binary, _esphome_ota_type(args, binary))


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


def _show_logs_via_web_server(config: ConfigType, network_devices: list[str]) -> int:
    from esphome import web_server_logs
    from esphome.web_server_helpers import get_web_server_connection

    port, username, password = get_web_server_connection(config)
    return web_server_logs.run_logs(network_devices, port, username, password)


# Layout of esp_partition_info_t on flash: 32 byte entries, each leading with a
# 16-bit little-endian magic (see esphome/ota_image.py). Padding past the last
# entry is 0xFF. The full table is exactly ESP_PARTITION_TABLE_MAX_LEN bytes.
_PARTITION_TABLE_MAX_LEN = 0xC00


def _esphome_ota_type(args: ArgsProtocol, binary: Path) -> int:
    """The esphome OTA type --partition-table or --bootloader asks for, once
    ``binary`` is checked to be that kind of image."""
    from esphome import espota2

    if getattr(args, "partition_table", False):
        _validate_partition_table_binary(binary)
        return espota2.OTA_TYPE_UPDATE_PARTITION_TABLE
    if getattr(args, "bootloader", False):
        _validate_esp_image(binary, "bootloader")
        return espota2.OTA_TYPE_UPDATE_BOOTLOADER
    return espota2.OTA_TYPE_UPDATE_APP


def _validate_partition_table_binary(binary: Path) -> None:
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

    if len(data) != _PARTITION_TABLE_MAX_LEN:
        raise EsphomeError(
            f"Partition table file '{binary}' has wrong size: expected "
            f"{_PARTITION_TABLE_MAX_LEN} bytes, got {len(data)}. "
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
            for off in range(0, _PARTITION_TABLE_MAX_LEN, 32)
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


def _validate_esp_image(binary: Path, kind: str) -> None:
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


def _should_subscribe_states(args: ArgsProtocol) -> bool:
    """Determine whether entity state changes should be shown in log output.

    The ``--states``/``--no-states`` command line flags take precedence. When
    neither is given, the ``ESPHOME_LOG_STATES`` environment variable controls
    the behavior, defaulting to showing states.
    """
    states = getattr(args, "states", None)
    if states is not None:
        return states
    return get_bool_env("ESPHOME_LOG_STATES", True)


def show_logs(config: ConfigType, args: ArgsProtocol, devices: list[str]) -> int | None:
    platform_show_logs = platform_hooks.get_platform_hook(
        CORE.target_platform, "show_logs"
    )
    if platform_show_logs is not None and platform_show_logs(config, args, devices):
        return 0

    if "logger" not in config:
        raise EsphomeError("Logger is not configured!")

    port = devices[0]
    port_type = get_port_type(port)

    if port_type == PortType.SERIAL:
        _wait_for_serial_port(port)
        check_permissions(port)
        return run_miniterm(config, port, args)

    # Check if we should use API for logging
    if has_api():
        network_devices, has_mqtt_lookup = _split_network_devices(devices)
        mqtt_resolver = None
        if has_mqtt_lookup:
            if network_devices:
                # Addresses are already known, so don't block startup on the
                # MQTT broker lookup; hand it to run_logs as a deferred
                # resolver that runs in the background and feeds discovered
                # addresses into the running log client, keeping MQTT as a
                # fallback for when the known addresses are stale (e.g. DHCP
                # reassigned the IP).
                mqtt_resolver = functools.partial(
                    _mqtt_get_ip_or_warn,
                    config,
                    args.username,
                    args.password,
                    args.client_id,
                )
            else:
                # The MQTT lookup is the only way to find the device; resolve
                # it up front since the client needs an address to start with.
                network_devices = _resolve_network_devices(devices, config, args)
        if network_devices:
            from esphome.api_client import run_logs

            return run_logs(
                config,
                network_devices,
                subscribe_states=_should_subscribe_states(args),
                mqtt_resolver=mqtt_resolver,
            )

    if port_type in (PortType.NETWORK, PortType.MQTT) and has_mqtt_logging():
        from esphome import mqtt

        return mqtt.show_logs(
            config, args.topic, args.username, args.password, args.client_id
        )

    # Fall back to the web_server HTTP SSE log stream for devices that have
    # web_server: but no api: (the logging counterpart to web_server OTA).
    if has_web_server_logging() and (
        network_devices := _resolve_network_devices(devices, config, args)
    ):
        return _show_logs_via_web_server(config, network_devices)

    raise EsphomeError("No remote or local logging method configured (api/mqtt/logger)")


def clean_mqtt(config: ConfigType, args: ArgsProtocol) -> int | None:
    from esphome import mqtt

    return mqtt.clear_topic(
        config, args.topic, args.username, args.password, args.client_id
    )


def command_wizard(args: ArgsProtocol) -> int | None:
    from esphome import wizard

    return wizard.wizard(Path(args.configuration))


def command_config(args: ArgsProtocol, config: ConfigType) -> int | None:
    from esphome import yaml_util
    from esphome.config import mark_sensitive_user_values, strip_default_ids

    if getattr(args, "no_defaults", False):
        user_config = getattr(config, "user_config", None)
        if user_config is None:
            _LOGGER.warning(
                "--no-defaults requested but the user-only config snapshot is "
                "unavailable; falling back to the validated configuration."
            )
        else:
            if not args.show_secrets:
                # The snapshot predates validation, so it has no cv.sensitive marks.
                mark_sensitive_user_values(user_config, config)
            config = user_config
    elif not CORE.verbose:
        config = strip_default_ids(config)
    output = yaml_util.dump(config, args.show_secrets)
    if not args.show_secrets:
        output = _redact_substitutions(output)
    if not CORE.quiet:
        safe_print(output)
    _LOGGER.info("Configuration is valid!")
    return 0


# Substitution keys are user-named with no schema behind them, so values in
# the top-level ``substitutions:`` block cannot be marked with cv.sensitive.
# Redact the secret-shaped ones by name, including punctuated keys such as
# ``mqtt-password`` or ``wifi.password``; ``\b`` keeps ``monkey`` unmatched. The
# lookahead skips values that already render themselves: ``\033[8m``
# (SensitiveStr wrap), ``!secret`` and ``!lambda``.
_SUBSTITUTION_REDACTION_RE = re.compile(
    r"^(?P<prefix>[\s-]+[^\s:]*?\b(?:\w+_)?(?:password|key|psk|ssid)): "
    r"(?!\\033\[8m|!secret\b|!lambda\b)(?P<val>.+)",
    re.IGNORECASE,
)


def _redact_substitutions(output: str) -> str:
    in_substitutions = False
    lines = output.split("\n")
    for i, line in enumerate(lines):
        # A non-indented, non-blank line is a top-level key that opens or
        # closes the substitutions block.
        if line and not line[0].isspace():
            in_substitutions = line.startswith(f"{CONF_SUBSTITUTIONS}:")
            continue
        if in_substitutions and (m := _SUBSTITUTION_REDACTION_RE.match(line)):
            lines[i] = f"{m.group('prefix')}: \\033[8m{m.group('val')}\\033[28m"
    return "\n".join(lines)


def command_config_hash(args: ArgsProtocol, config: ConfigType) -> int | None:
    # generating code might modify config, so it must be done in order to generate
    # a hash that will match what was generated when compiling and then running
    # on the device
    generate_cpp_contents(config)
    safe_print(f"0x{CORE.config_hash:08x}")
    return 0


def command_vscode(args: ArgsProtocol) -> int | None:
    from esphome import vscode

    logging.disable(logging.INFO)
    logging.disable(logging.WARNING)
    vscode.read_config(args)


def command_compile(args: ArgsProtocol, config: ConfigType) -> int | None:
    exit_code = write_cpp(config)
    if exit_code != 0:
        return exit_code
    if args.only_generate:
        _LOGGER.info("Successfully generated source code.")
        return 0
    exit_code = compile_program(args, config)
    if exit_code != 0:
        return exit_code
    if CORE.is_host:
        _LOGGER.info("Successfully compiled program to path '%s'", CORE.firmware_bin)
    else:
        _LOGGER.info("Successfully compiled program.")
    return 0


# Lets the device close the finished upload and reboot before the next --factory
# step connects; run_ota's connect retries cover the Wi-Fi rejoin after that.
_OTA_REBOOT_WAIT_SECONDS = 5
ENV_OTA_KEY = "ESPHOME_OTA_KEY"
ENV_OTA_PASSWORD = "ESPHOME_OTA_PASSWORD"
ENV_API_KEY = "ESPHOME_API_KEY"
OTA_KEY_PLATFORM_ERROR = (
    f"--prompt-ota-key and {ENV_OTA_KEY} only apply to the {CONF_ESPHOME} OTA "
    "platform; to flash by serial instead, name the port with --device"
)


def _read_ota_key(args: ArgsProtocol, config: ConfigType) -> None:
    """Take the key to present to the device for this upload, from the
    prompt or from ESPHOME_OTA_KEY, before any compile so the prompt is
    not buried in build output."""
    prompt = getattr(args, "prompt_ota_key", False)
    env_key = getattr(args, "env_ota_key", None)
    if not prompt and env_key is None:
        return
    if CORE.data.get(KEY_CORE, {}).get(KEY_TARGET_PLATFORM) == PLATFORM_HOST:
        _LOGGER.warning("A host program runs locally; the presented OTA key is ignored")
        return
    # The HTTP path has no key handshake; decide before prompting or
    # compiling. A serial target is a serial flash: the key is not even
    # asked for, and --ota-platform means nothing to it. Every entry must
    # be serial: a missing port is skipped and the next entry may be a host
    devices = getattr(args, "device", None) or []
    serial_target = bool(devices) and all(
        device == "SERIAL"
        or get_port_type(device) in (PortType.SERIAL, PortType.BOOTSEL)
        for device in devices
    )
    chosen = (
        _choose_ota_platform(config, getattr(args, "ota_platform", None))
        if not serial_target and _ota_upload_platforms(config)
        else None
    )
    if chosen == CONF_WEB_SERVER:
        raise EsphomeError(OTA_KEY_PLATFORM_ERROR)
    if serial_target:
        _LOGGER.warning(
            "The presented OTA key only applies to network uploads; ignored for %s",
            ", ".join(devices),
        )
        return
    args.ota_key = _present_ota_key(prompt, env_key)


def _present_ota_key(prompt: bool, env_key: str | None) -> str:
    """The key from the prompt or from ESPHOME_OTA_KEY, refused when malformed
    so a bad key never turns into a plaintext upload."""
    from esphome.components.noise import validate_encryption_key
    from esphome.config_validation import Invalid

    key = read_secret_line("OTA encryption key: ") if prompt else env_key
    try:
        validate_encryption_key(key)
    except Invalid as err:
        raise EsphomeError(f"Invalid OTA encryption key: {err}") from err
    return key


def command_upload(args: ArgsProtocol, config: ConfigType) -> int | None:
    _read_ota_key(args, config)
    # Get devices, resolving special identifiers like OTA
    devices = choose_upload_log_host(
        default=args.device,
        check_default=None,
        purpose=Purpose.UPLOADING,
    )

    exit_code, _ = upload_program(config, args, devices)
    if exit_code == 0:
        _LOGGER.info("Successfully uploaded program.")
    else:
        _LOGGER.warning("Failed to upload to %s", devices)
    return exit_code


def _is_network_device(device: str) -> bool:
    return device not in ("OTA", "SERIAL") and get_port_type(device) == PortType.NETWORK


def command_upload_without_config(args: ArgsProtocol) -> int:
    """Send a prebuilt image to a device over the esphome OTA platform."""
    from esphome import espota2
    from esphome.ota_image import detect_platform, is_factory_image, is_partition_table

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


def _check_build_signs_the_app(config: ConfigType) -> None:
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


def _upload_factory_image(
    config: ConfigType, network_devices: list[str], args: ArgsProtocol
) -> tuple[int, str | None]:
    """Upload the bootloader, the partition table and the app image over OTA, in that
    order, waiting for each reboot; later steps stay on the device the first one reached.
    This order keeps the device bootable after every step."""
    from esphome import espota2

    ota_conf = _esphome_ota_conf(config) or {}
    _check_partition_access(ota_conf, "--factory")
    _check_build_signs_the_app(config)
    _raise_missing_bootloader_hint()
    app = _app_ota_image(args)
    # Every image is checked before the first write
    _validate_esp_image(CORE.bootloader_bin, "bootloader")
    _validate_partition_table_binary(CORE.partition_table_bin)
    _validate_esp_image(app, "app image")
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
                    _OTA_REBOOT_WAIT_SECONDS,
                )
                time.sleep(_OTA_REBOOT_WAIT_SECONDS)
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


def command_discover(args: ArgsProtocol, config: ConfigType) -> int | None:
    if "mqtt" in config:
        from esphome import mqtt

        return mqtt.show_discover(config, args.username, args.password, args.client_id)

    raise EsphomeError("No discover method configured (mqtt)")


def command_logs(args: ArgsProtocol, config: ConfigType) -> int | None:
    # Get devices, resolving special identifiers like OTA
    devices = choose_upload_log_host(
        default=args.device,
        check_default=None,
        purpose=Purpose.LOGGING,
    )
    return show_logs(config, args, devices)


def command_run(args: ArgsProtocol, config: ConfigType) -> int | None:
    if (
        CORE.skip_bootloader
        and CORE.is_esp32
        and CORE.using_toolchain_esp_idf
        and any(
            get_port_type(device) == PortType.SERIAL for device in (args.device or [])
        )
    ):
        # Fail before the compile: the result could never flash over serial.
        # Elsewhere the flag is ignored, so serial stays fine there.
        _LOGGER.error("--skip-bootloader builds cannot be flashed over serial")
        return 1
    _read_ota_key(args, config)
    exit_code = write_cpp(config)
    if exit_code != 0:
        return exit_code
    exit_code = compile_program(args, config)
    if exit_code != 0:
        return exit_code
    _LOGGER.info("Successfully compiled program.")
    if CORE.is_host:
        program_path = str(CORE.firmware_bin)
        _LOGGER.info("Running program from path '%s'", program_path)
        return run_external_process(program_path)

    # Get devices, resolving special identifiers like OTA
    devices = choose_upload_log_host(
        default=args.device,
        check_default=None,
        purpose=Purpose.UPLOADING,
    )

    # Snapshot current serial ports before upload so we can detect new ones
    pre_upload_ports = {p.path for p in get_serial_ports()}

    exit_code, successful_device = upload_program(config, args, devices)
    if exit_code == 0:
        _LOGGER.info("Successfully uploaded program.")
        _old_key_notice(config)
    else:
        _LOGGER.warning("Failed to upload to %s", devices)
        return exit_code

    if args.no_logs:
        return 0

    # After BOOTSEL upload, wait for a new serial port to appear
    # so it shows up in the log chooser
    if successful_device is None and CORE.is_rp2:
        _wait_for_serial_port(known_ports=pre_upload_ports)
        # If exactly one new serial port appeared, use it directly
        serial_ports = get_serial_ports()
        new_ports = [p for p in serial_ports if p.path not in pre_upload_ports]
        if len(new_ports) == 1:
            successful_device = new_ports[0].path

    # For logs, prefer the device we successfully uploaded to
    devices = choose_upload_log_host(
        default=successful_device,
        check_default=successful_device,
        purpose=Purpose.LOGGING,
    )
    return show_logs(config, args, devices)


def command_clean_mqtt(args: ArgsProtocol, config: ConfigType) -> int | None:
    return clean_mqtt(config, args)


def command_clean_all(args: ArgsProtocol) -> int | None:
    from esphome import writer

    try:
        writer.clean_all(args.configuration)
    except OSError as err:
        _LOGGER.error("Error cleaning all files: %s", err)
        return 1
    _LOGGER.info("Done!")
    return 0


def command_version(args: ArgsProtocol) -> int | None:
    safe_print(f"Version: {const.__version__}")
    return 0


def command_recover_yaml(args: ArgsProtocol) -> int:
    """Download the YAML that store_yaml put on a device into a new folder."""
    import asyncio

    from esphome.api_client import async_recover_yaml
    from esphome.components.store_yaml import (
        SECRETS_SKELETON_HEADER,
        UNCAPTURED_NOTE_PATH,
        decode_stored_yaml,
        write_recovered_files,
    )

    device = args.device
    if not _is_network_device(device):
        raise EsphomeError("--device must be an IP address or a hostname")
    out_dir = Path(args.output or f"{device}-recovered")
    if out_dir.exists() and (not out_dir.is_dir() or any(out_dir.iterdir())):
        raise EsphomeError(
            f"'{out_dir}' is not an empty folder; choose a new folder with --output"
        )
    key = args.env_api_key
    if key is None:
        key = read_secret_line("API encryption key (empty if the device has none): ")
    addresses: list[str] = []
    _add_network_device(device, addresses)
    blob = asyncio.run(async_recover_yaml(addresses, args.api_port, key or None))
    files = decode_stored_yaml(blob)
    written = write_recovered_files(files, out_dir)
    safe_print(f"Recovered {len(written)} files into {out_dir}:")
    for path in written:
        safe_print(f"  {path}")
    safe_print(f"The main configuration is {written[0]}.")
    for path, content in zip(written, files.values(), strict=True):
        if content.startswith(SECRETS_SKELETON_HEADER.encode()):
            safe_print(f"Fill in the values in {path} before you install it.")
    if UNCAPTURED_NOTE_PATH in files:
        safe_print(f"{UNCAPTURED_NOTE_PATH} lists files that were not stored.")
    return 0


def command_clean(args: ArgsProtocol, config: ConfigType) -> int | None:
    from esphome import writer

    try:
        writer.clean_build(full=True)
    except OSError as err:
        _LOGGER.error("Error deleting build files: %s", err)
        return 1
    _LOGGER.info("Done!")
    return 0


def command_bundle(args: ArgsProtocol, config: ConfigType) -> int | None:
    from esphome.bundle import ConfigBundleCreator

    creator = ConfigBundleCreator(config)

    if args.list_only:
        files = creator.discover_files()
        for bf in sorted(files, key=lambda f: f.path):
            safe_print(f"  {bf.path}")
        _LOGGER.info("Found %d files", len(files))
        return 0

    result = creator.create_bundle()

    if args.output:
        output_path = Path(args.output)
    else:
        stem = CORE.config_path.stem
        output_path = CORE.config_dir / f"{stem}{BUNDLE_EXTENSION}"

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(result.data)

    _LOGGER.info(
        "Bundle created: %s (%d files, %.1f KB)",
        output_path,
        len(result.files),
        len(result.data) / 1024,
    )
    return 0


def command_dashboard(args: ArgsProtocol) -> int | None:
    raise EsphomeError(
        "The built-in dashboard has been removed from ESPHome. "
        "Install and run ESPHome Device Builder instead:\n"
        "  pip install esphome-device-builder\n"
        "  esphome-device-builder\n"
        "See https://github.com/esphome/device-builder for more information."
    )


def run_multiple_configs(
    files: list, command_builder: Callable[[str], list[str]]
) -> int:
    """Run a command for each configuration file in a subprocess.

    Args:
        files: List of configuration files to process.
        command_builder: Callable that takes a file path and returns a command list.

    Returns:
        Number of failed files.
    """
    import click

    success = {}
    twidth = 60

    def print_bar(middle_text):
        middle_text = f" {middle_text} "
        width = len(click.unstyle(middle_text))
        half_line = "=" * ((twidth - width) // 2)
        safe_print(f"{half_line}{middle_text}{half_line}")

    for f in files:
        f_path = Path(f) if not isinstance(f, Path) else f

        if any(f_path.name == x for x in SECRETS_FILES):
            _LOGGER.warning("Skipping secrets file %s", f_path)
            continue

        safe_print(f"Processing {color(AnsiFore.CYAN, str(f))}")
        safe_print("-" * twidth)
        safe_print()

        cmd = command_builder(f)
        # The parent already logged the Intel macOS warning; children skip it.
        rc = run_external_process(
            *cmd, env={**os.environ, _INTEL_MACOS_WARNED_ENV: "1"}
        )

        if rc == 0:
            print_bar(f"[{color(AnsiFore.BOLD_GREEN, 'SUCCESS')}] {str(f)}")
            success[f] = True
        else:
            print_bar(f"[{color(AnsiFore.BOLD_RED, 'ERROR')}] {str(f)}")
            success[f] = False

        safe_print()
        safe_print()
        safe_print()

    print_bar(f"[{color(AnsiFore.BOLD_WHITE, 'SUMMARY')}]")
    failed = 0
    for f in files:
        if f not in success:
            continue  # Skipped file
        if success[f]:
            safe_print(f"  - {str(f)}: {color(AnsiFore.GREEN, 'SUCCESS')}")
        else:
            safe_print(f"  - {str(f)}: {color(AnsiFore.BOLD_RED, 'FAILED')}")
            failed += 1
    return failed


def command_update_all(args: ArgsProtocol) -> int | None:
    files = list_yaml_files(args.configuration)

    def build_command(f):
        dashboard = ["--dashboard"] if CORE.dashboard else []
        return [*ESPHOME_COMMAND, *dashboard, "run", f, "--no-logs", "--device", "OTA"]

    return run_multiple_configs(files, build_command)


def command_idedata(args: ArgsProtocol, config: ConfigType) -> int:
    import json

    native_toolchain = native_backend()

    if native_toolchain is not None:
        # Native toolchains derive idedata from the build's
        # compile_commands.json, so the configuration must already be compiled.
        idedata = native_toolchain.get_idedata()
        if idedata is None:
            _LOGGER.error(
                "No idedata available; compile the configuration first",
            )
            return 1

        print(json.dumps(idedata, indent=2) + "\n")
        return 0

    if not CORE.using_toolchain_platformio:
        _LOGGER.error(
            "The idedata command is not compatible with %s toolchain",
            CORE.toolchain.value,
        )
        return 1

    from esphome.platformio import toolchain

    logging.disable(logging.INFO)
    logging.disable(logging.WARNING)

    idedata = toolchain.get_idedata(config)
    if idedata is None:
        return 1

    print(json.dumps(idedata.raw, indent=2) + "\n")
    return 0


def command_analyze_memory(args: ArgsProtocol, config: ConfigType) -> int:
    """Analyze memory usage by component.

    This command compiles the configuration and performs memory analysis.
    Compilation is fast if sources haven't changed (just relinking).
    """
    from esphome.analyze_memory.cli import MemoryAnalyzerCLI
    from esphome.analyze_memory.helpers import describe_auto_ids
    from esphome.analyze_memory.ram_strings import RamStringsAnalyzer

    # Refuse an unsupported toolchain before paying for a full compile
    analysis_toolchain = native_backend()
    if analysis_toolchain is None and not CORE.using_toolchain_platformio:
        _LOGGER.error(
            "analyze-memory is not supported with the '%s' toolchain on %s; "
            "re-run with --toolchain platformio",
            CORE.toolchain.value if CORE.toolchain else "unresolved",
            CORE.target_platform,
        )
        return 1
    if hasattr(analysis_toolchain, "check_analysis_supported"):
        # Raises with the reason; before the compile, not after it
        analysis_toolchain.check_analysis_supported()

    # Always compile to ensure fresh data (fast if no changes - just relinks)
    exit_code = write_cpp(config)
    if exit_code != 0:
        return exit_code
    exit_code = compile_program(args, config)
    if exit_code != 0:
        return exit_code
    _LOGGER.info("Successfully compiled program.")

    # Get idedata for analysis
    idedata = None
    if analysis_toolchain is not None:
        objdump = analysis_toolchain.get_objdump_path()
        readelf = analysis_toolchain.get_readelf_path()
        for tool in (objdump, readelf):
            if not tool.is_file():
                # The analyzer would silently fall back to host
                # binutils, which cannot read the target ELF
                _LOGGER.error(
                    "%s is missing; the toolchain install may be incomplete "
                    "(recompile, or run 'esphome clean-all' if it persists)",
                    tool,
                )
                return 1
        objdump_path = str(objdump)
        readelf_path = str(readelf)

        firmware_elf = analysis_toolchain.get_elf_path()
        if not firmware_elf.is_file():
            # The analyzer swallows tool failures, so a missing ELF would
            # produce an exit-0 zeroed report
            _LOGGER.error(
                "%s is missing; compile the configuration first", firmware_elf
            )
            return 1
    else:
        from esphome.platformio import toolchain

        idedata = toolchain.get_idedata(config)
        if idedata is None:
            _LOGGER.error("Failed to get IDE data for memory analysis")
            return 1
        objdump_path = idedata.objdump_path
        readelf_path = idedata.readelf_path

        firmware_elf = Path(idedata.firmware_elf_path)

    # Extract external components from config
    external_components = detect_external_components(config)
    _LOGGER.debug("Detected external components: %s", external_components)

    # Perform component memory analysis
    _LOGGER.info("Analyzing memory usage...")
    analyzer = MemoryAnalyzerCLI(
        str(firmware_elf),
        objdump_path,
        readelf_path,
        external_components,
        idedata=idedata,
        id_labels=describe_auto_ids(config),
    )
    analyzer.analyze()

    # Generate and display component report
    report = analyzer.generate_report()
    print()
    print(report)

    # Perform RAM strings analysis
    _LOGGER.info("Analyzing RAM strings...")
    try:
        ram_analyzer = RamStringsAnalyzer(
            str(firmware_elf),
            objdump_path=objdump_path,
            platform=CORE.target_platform,
        )
        ram_analyzer.analyze()

        # Generate and display RAM strings report
        ram_report = ram_analyzer.generate_report()
        print()
        print(ram_report)
    except Exception as e:  # noqa: BLE001  # pylint: disable=broad-except
        _LOGGER.warning("RAM strings analysis failed: %s", e)

    return 0


def command_rotate_key(args: ArgsProtocol, config: ConfigType) -> int | None:
    from esphome.cli.rotate_key import command_rotate_key as run

    return run(args, config)


def command_rename(args: ArgsProtocol, config: ConfigType) -> int | None:
    from esphome.cli.rename import command_rename as run

    return run(args, config)


def command_prune(args: ArgsProtocol) -> int | None:
    from esphome.cli.prune import command_prune as run

    return run(args)


PRE_CONFIG_ACTIONS = {
    "wizard": command_wizard,
    "version": command_version,
    "dashboard": command_dashboard,
    "vscode": command_vscode,
    "update-all": command_update_all,
    "clean-all": command_clean_all,
    "prune": command_prune,
    "recover-yaml": command_recover_yaml,
}

POST_CONFIG_ACTIONS = {
    "config": command_config,
    "config-hash": command_config_hash,
    "compile": command_compile,
    "upload": command_upload,
    "logs": command_logs,
    "run": command_run,
    "clean": command_clean,
    "clean-mqtt": command_clean_mqtt,
    "idedata": command_idedata,
    "rename": command_rename,
    "rotate-key": command_rotate_key,
    "discover": command_discover,
    "analyze-memory": command_analyze_memory,
    "bundle": command_bundle,
}

SIMPLE_CONFIG_ACTIONS = [
    "clean",
    "clean-mqtt",
    "config",
]


def _add_skip_bootloader_arg(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--skip-bootloader",
        help="Do not build the bootloader or the factory image; "
        "the result can only be flashed over OTA.",
        action="store_true",
    )


def _add_states_args(parser: argparse.ArgumentParser) -> None:
    """Add mutually exclusive ``--states``/``--no-states`` flags to a parser.

    When neither flag is given, the ``ESPHOME_LOG_STATES`` environment variable
    controls whether entity state changes are shown (defaulting to showing them).
    """
    states_group = parser.add_mutually_exclusive_group()
    states_group.add_argument(
        "--states",
        dest="states",
        action="store_true",
        default=None,
        help="Show entity state changes in log output (overrides ESPHOME_LOG_STATES).",
    )
    states_group.add_argument(
        "--no-states",
        dest="states",
        action="store_false",
        default=None,
        help="Do not show entity state changes in log output.",
    )


def _error_format(value: str) -> ErrorFormat:
    try:
        return ErrorFormat(value.lower())
    except ValueError:
        choices = ", ".join(ErrorFormat)
        raise argparse.ArgumentTypeError(
            f"invalid choice: '{value}' (choose from {choices})"
        ) from None


ARGUMENT_HELP_PROMPT_OTA_KEY = (
    "Ask for the OTA encryption key to present to the device instead of using "
    "the one in the configuration, for a device that still runs a previous key. "
    "The key is read without echo, or as one line from stdin when that is not "
    "a terminal; it is never taken from the command line. A calling program "
    f"can hand the key over in the {ENV_OTA_KEY} environment variable instead."
)


def _tcp_port(value: str) -> int:
    try:
        port = int(value)
    except ValueError:
        port = 0
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError(f"{value!r} is not a port from 1 to 65535")
    return port


def parse_args(argv):
    options_parser = argparse.ArgumentParser(add_help=False)
    options_parser.add_argument(
        "-v",
        "--verbose",
        help="Enable verbose ESPHome logs.",
        action="store_true",
        default=get_bool_env("ESPHOME_VERBOSE"),
    )
    options_parser.add_argument(
        "-q", "--quiet", help="Disable all ESPHome logs.", action="store_true"
    )
    options_parser.add_argument(
        "-l",
        "--log-level",
        help="Set the log level.",
        default=os.getenv("ESPHOME_LOG_LEVEL", "INFO"),
        action="store",
        choices=["DEBUG", "INFO", "WARNING", "ERROR", "CRITICAL"],
    )
    options_parser.add_argument(
        "--dashboard", help=argparse.SUPPRESS, action="store_true"
    )
    options_parser.add_argument(
        "-s",
        "--substitution",
        nargs=2,
        action="append",
        help="Add a substitution",
        metavar=("key", "value"),
    )
    options_parser.add_argument(
        "--mdns-address-cache",
        help="mDNS address cache mapping in format 'hostname=ip1,ip2'",
        action="append",
        default=[],
    )
    options_parser.add_argument(
        "--dns-address-cache",
        help="DNS address cache mapping in format 'hostname=ip1,ip2'",
        action="append",
        default=[],
    )
    options_parser.add_argument(
        "--testing-mode",
        help="Enable testing mode (disables validation checks for grouped component testing)",
        action="store_true",
        default=False,
    )
    options_parser.add_argument(
        "--toolchain",
        type=Toolchain,
        default=None,
        choices=list(Toolchain),
        metavar="{" + ",".join(t.value for t in Toolchain) + "}",
        help=(
            "Select toolchain for compiling. Overrides '<platform>.toolchain' in YAML. "
            "Default: the platform's native toolchain where it has one, else "
            f"{Toolchain.PLATFORMIO.value}."
        ),
    )

    options_parser.add_argument(
        "--error-format",
        type=_error_format,
        metavar="{" + ",".join(f.value for f in ErrorFormat) + "}",
        help=(
            "How configuration errors are shown. 'yaml' shows them inside the "
            "failing YAML; 'line' prints one 'file:line:column: error: message' "
            "line per error. Default: $ESPHOME_ERROR_FORMAT, else 'yaml'."
        ),
    )

    parser = argparse.ArgumentParser(
        description=f"ESPHome {const.__version__}", parents=[options_parser]
    )

    parser.add_argument(
        "--version",
        action="version",
        version=f"Version: {const.__version__}",
        help="Print the ESPHome version and exit.",
    )

    mqtt_options = argparse.ArgumentParser(add_help=False)
    mqtt_options.add_argument("--topic", help="Manually set the MQTT topic.")
    mqtt_options.add_argument("--username", help="Manually set the MQTT username.")
    mqtt_options.add_argument("--password", help="Manually set the MQTT password.")
    mqtt_options.add_argument("--client-id", help="Manually set the MQTT client id.")

    subparsers = parser.add_subparsers(
        help="Command to run:", dest="command", metavar="command"
    )
    subparsers.required = True

    parser_config = subparsers.add_parser(
        "config", help="Validate the configuration and spit it out."
    )
    parser_config.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )
    parser_config.add_argument(
        "--show-secrets", help="Show secrets in output.", action="store_true"
    )
    parser_config.add_argument(
        "--no-defaults",
        help="Only output the user-supplied configuration without "
        "schema defaults applied.",
        action="store_true",
    )

    parser_config_hash = subparsers.add_parser(
        "config-hash", help="Calculate the hash of the configuration."
    )
    parser_config_hash.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )

    parser_compile = subparsers.add_parser(
        "compile", help="Read the configuration and compile a program."
    )
    parser_compile.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )
    parser_compile.add_argument(
        "--only-generate",
        help="Only generate source code, do not compile.",
        action="store_true",
    )
    _add_skip_bootloader_arg(parser_compile)

    parser_upload = subparsers.add_parser(
        "upload",
        help="Validate the configuration and upload the latest binary, upload "
        "a prebuilt image named by --file to the device named by --device, "
        "or with --factory upload the complete factory image over the air.",
        parents=[mqtt_options],
    )
    parser_upload.add_argument(
        "configuration",
        help="Your YAML configuration file(s). Optional when --file and --device "
        "name a prebuilt image and the device to send it to.",
        nargs="*",
    )
    parser_upload.add_argument(
        "--ota-port",
        type=_tcp_port,
        help="The device's OTA port, if a configuration file is not given. "
        "Defaults to the platform's port, read from the image named by --file.",
    )
    parser_upload.add_argument(
        "--ota-password",
        help="The device's OTA password, if it has one and a configuration file "
        f"is not given. The {ENV_OTA_PASSWORD} environment variable keeps it out "
        "of the shell history.",
    )
    parser_upload.add_argument(
        "--device",
        action="append",
        help=ARGUMENT_HELP_DEVICE,
    )
    parser_upload.add_argument(
        "--upload_speed",
        help="Override the default or configured upload speed.",
    )
    parser_upload.add_argument(
        "--file",
        help="Manually specify the binary file to upload.",
    )
    parser_upload.add_argument(
        "--ota-platform",
        choices=[CONF_ESPHOME, CONF_WEB_SERVER],
        help=(
            "OTA platform to use for network uploads. Defaults to "
            f"'{CONF_ESPHOME}' (native API) when configured because it uses "
            "challenge-response auth so the password is never sent in "
            f"cleartext on the wire. Falls back to '{CONF_WEB_SERVER}' "
            "(HTTP Basic auth) when that is the only configured platform."
        ),
    )
    parser_upload.add_argument(
        "--prompt-ota-key",
        action="store_true",
        help=ARGUMENT_HELP_PROMPT_OTA_KEY,
    )
    upload_image_type = parser_upload.add_mutually_exclusive_group()
    upload_image_type.add_argument(
        "--partition-table",
        help="Upload as partition table (OTA).",
        action="store_true",
    )
    upload_image_type.add_argument(
        "--bootloader",
        help="Upload as bootloader (OTA).",
        action="store_true",
    )
    upload_image_type.add_argument(
        "--factory",
        help="Upload the complete factory image (bootloader, partition table "
        "and app) over the air. Requires 'allow_partition_access: true' "
        "on the esphome OTA platform in the device's YAML configuration.",
        action="store_true",
    )

    parser_logs = subparsers.add_parser(
        "logs",
        help="Validate the configuration and show all logs.",
        aliases=["log"],
        parents=[mqtt_options],
    )
    parser_logs.add_argument(
        "configuration", help="Your YAML configuration file.", nargs=1
    )
    parser_logs.add_argument(
        "--device",
        action="append",
        help=ARGUMENT_HELP_DEVICE,
    )
    parser_logs.add_argument(
        "--reset",
        "-r",
        action="store_true",
        help="Reset the device before starting serial logs.",
        default=get_bool_env("ESPHOME_SERIAL_LOGGING_RESET"),
    )
    _add_states_args(parser_logs)

    parser_discover = subparsers.add_parser(
        "discover",
        help="Validate the configuration and show all discovered devices.",
        parents=[mqtt_options],
    )
    parser_discover.add_argument(
        "configuration", help="Your YAML configuration file.", nargs=1
    )

    parser_run = subparsers.add_parser(
        "run",
        help="Validate the configuration, create a binary, upload it, and start logs.",
        parents=[mqtt_options],
    )
    parser_run.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )
    parser_run.add_argument(
        "--device",
        action="append",
        help=ARGUMENT_HELP_DEVICE,
    )
    parser_run.add_argument(
        "--upload_speed",
        help="Override the default or configured upload speed.",
    )
    parser_run.add_argument(
        "--no-logs", help="Disable starting logs.", action="store_true"
    )
    _add_skip_bootloader_arg(parser_run)

    _add_states_args(parser_run)

    parser_run.add_argument(
        "--reset",
        "-r",
        action="store_true",
        help="Reset the device before starting serial logs.",
        default=get_bool_env("ESPHOME_SERIAL_LOGGING_RESET"),
    )
    parser_run.add_argument(
        "--ota-platform",
        choices=[CONF_ESPHOME, CONF_WEB_SERVER],
        help=(
            "OTA platform to use for network uploads. Defaults to "
            f"'{CONF_ESPHOME}' (native API) when configured because it uses "
            "challenge-response auth so the password is never sent in "
            f"cleartext on the wire. Falls back to '{CONF_WEB_SERVER}' "
            "(HTTP Basic auth) when that is the only configured platform."
        ),
    )
    parser_run.add_argument(
        "--prompt-ota-key",
        action="store_true",
        help=ARGUMENT_HELP_PROMPT_OTA_KEY,
    )

    parser_clean = subparsers.add_parser(
        "clean-mqtt",
        help="Helper to clear retained messages from an MQTT topic.",
        parents=[mqtt_options],
    )
    parser_clean.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )

    parser_wizard = subparsers.add_parser(
        "wizard",
        help="A helpful setup wizard that will guide you through setting up ESPHome.",
    )
    parser_wizard.add_argument("configuration", help="Your YAML configuration file.")

    subparsers.add_parser("version", help="Print the ESPHome version and exit.")

    parser_recover_yaml = subparsers.add_parser(
        "recover-yaml",
        help="Download the YAML configuration stored on a device by store_yaml. "
        f"The API encryption key is read from {ENV_API_KEY} or asked for.",
    )
    parser_recover_yaml.add_argument(
        "--device", required=True, help="The device's IP address or hostname."
    )
    parser_recover_yaml.add_argument(
        "--output",
        help="New folder for the files. Defaults to <device>-recovered.",
    )
    parser_recover_yaml.add_argument(
        "--api-port",
        type=int,
        default=6053,
        help="The device's API port. Default: %(default)s.",
    )

    parser_clean = subparsers.add_parser(
        "clean", help="Delete all temporary build files."
    )
    parser_clean.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )

    parser_clean_all = subparsers.add_parser(
        "clean-all",
        help="Clean all build and platform files, including machine-global "
        "toolchain caches shared by all configurations, so other projects will "
        "re-download them on next build.",
    )
    parser_clean_all.add_argument(
        "configuration", help="Your YAML file or configuration directory.", nargs="*"
    )

    parser_prune = subparsers.add_parser(
        "prune",
        help="Remove what this ESPHome version no longer builds with by default: "
        "the ESP-IDF, ESP8266 Arduino and nRF Connect SDK versions other than "
        "the recommended ones, with the toolchains and Python environments "
        "those do not use; what PlatformIO installed for ESP32, ESP8266 and "
        "nRF52; other versions of the RP2 and LibreTiny platforms; and the "
        "PlatformIO download cache.",
    )
    parser_prune.add_argument(
        "--dry-run",
        action="store_true",
        help="List what would be removed without removing it.",
    )

    # The dashboard moved to ESPHome Device Builder; the command is kept only to
    # print a redirect (see command_dashboard). Accept and ignore the old flags
    # so legacy invocations reach that message instead of failing on argparse
    # "unrecognized arguments".
    parser_dashboard = subparsers.add_parser("dashboard")
    parser_dashboard.add_argument("configuration", nargs="?", help=argparse.SUPPRESS)
    parser_dashboard.add_argument("--port", help=argparse.SUPPRESS)
    parser_dashboard.add_argument("--address", help=argparse.SUPPRESS)
    parser_dashboard.add_argument("--username", help=argparse.SUPPRESS)
    parser_dashboard.add_argument("--password", help=argparse.SUPPRESS)
    parser_dashboard.add_argument("--socket", help=argparse.SUPPRESS)
    parser_dashboard.add_argument(
        "--open-ui", action="store_true", help=argparse.SUPPRESS
    )
    parser_dashboard.add_argument(
        "--ha-addon", action="store_true", help=argparse.SUPPRESS
    )

    parser_vscode = subparsers.add_parser("vscode")
    parser_vscode.add_argument("configuration", help="Your YAML configuration file.")
    parser_vscode.add_argument("--ace", action="store_true")

    parser_update = subparsers.add_parser("update-all")
    parser_update.add_argument(
        "configuration", help="Your YAML configuration file or directory.", nargs="+"
    )

    parser_idedata = subparsers.add_parser("idedata")
    parser_idedata.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs=1
    )

    parser_rename = subparsers.add_parser(
        "rename",
        help="Rename a device in YAML, compile the binary and upload it.",
    )
    parser_rename.add_argument(
        "configuration", help="Your YAML configuration file.", nargs=1
    )
    parser_rename.add_argument("name", help="The new name for the device.", type=str)

    parser_rotate_key = subparsers.add_parser(
        "rotate-key",
        help=(
            "Change the OTA encryption key over the air: write a new key to the "
            "yaml, build with it, upload with the current key, confirm."
        ),
        parents=[mqtt_options],
    )
    parser_rotate_key.add_argument(
        "configuration", help="Your YAML configuration file.", nargs=1
    )
    parser_rotate_key.add_argument(
        "--device",
        action="append",
        help=ARGUMENT_HELP_DEVICE,
    )
    parser_rotate_key.add_argument(
        "--prompt-new-key",
        action="store_true",
        help=(
            "Ask for the new key instead of generating one; read without echo, "
            "or as one line from stdin when that is not a terminal."
        ),
    )
    parser_rotate_key.add_argument(
        "-y",
        "--yes",
        action="store_true",
        help="Do not ask for confirmation when the api encryption key changes too.",
    )

    parser_analyze_memory = subparsers.add_parser(
        "analyze-memory",
        help="Analyze memory usage by component.",
    )
    parser_analyze_memory.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )

    parser_bundle = subparsers.add_parser(
        "bundle",
        help="Create a self-contained config bundle for remote compilation.",
    )
    parser_bundle.add_argument(
        "configuration", help="Your YAML configuration file(s).", nargs="+"
    )
    parser_bundle.add_argument(
        "-o",
        "--output",
        help="Output path for the bundle archive.",
    )
    parser_bundle.add_argument(
        "--list-only",
        help="List discovered files without creating the archive.",
        action="store_true",
    )

    # Keep backward compatibility with the old command line format of
    # esphome <config> <command>.
    #
    # Unfortunately this can't be done by adding another configuration argument to the
    # main config parser, as argparse is greedy when parsing arguments, so in regular
    # usage it'll eat the command as the configuration argument and error out out
    # because it can't parse the configuration as a command.
    #
    # Instead, if parsing using the current format fails, construct an ad-hoc parser
    # that doesn't actually process the arguments, but parses them enough to let us
    # figure out if the old format is used. In that case, swap the command and
    # configuration in the arguments and retry with the normal parser (and raise
    # a deprecation warning).
    arguments = argv[1:]

    # argcomplete only does anything when the shell-completion machinery
    # invokes us with _ARGCOMPLETE set; skip the import otherwise.
    if "_ARGCOMPLETE" in os.environ:
        import argcomplete

        argcomplete.autocomplete(parser)

    if len(arguments) > 0 and arguments[0] in SIMPLE_CONFIG_ACTIONS:
        args, unknown_args = parser.parse_known_args(arguments)
        if unknown_args:
            _LOGGER.warning("Ignored unrecognized arguments: %s", unknown_args)
    else:
        args = parser.parse_args(arguments)

    # Read here rather than as the option default, so a bad value is reported
    # against the environment variable instead of --error-format
    if args.error_format is None:
        env_value = os.getenv("ESPHOME_ERROR_FORMAT", ErrorFormat.YAML.value)
        try:
            args.error_format = _error_format(env_value)
        except argparse.ArgumentTypeError as err:
            parser.error(f"ESPHOME_ERROR_FORMAT: {err}")
    return args


def _warn_if_source_tree_mismatch() -> None:
    """Warn when the checkout the user is standing in is not the one being run.

    An editable install records one absolute path, so a venv shared between git
    worktrees (or reused after a checkout is copied or renamed) keeps importing
    the tree it was installed from. Every command then silently runs, and
    compiles, sources the user is not looking at. Only fires inside a checkout,
    so ordinary installs never see it.
    """
    try:
        cwd = Path.cwd()
    except OSError:
        return  # working directory is gone; a diagnostic must not break startup
    for candidate in (cwd, *cwd.parents):
        if (candidate / "esphome" / "__main__.py").is_file():
            standing_in = candidate.resolve()
            break
    else:
        return  # not inside a checkout; nothing to compare against

    running = Path(__file__).resolve().parent.parent
    # Both sides are resolved, so on a case-sensitive filesystem this matches
    # plain equality. samefile() compares device and inode, which additionally
    # covers a case-insensitive filesystem (macOS) reaching one directory by
    # differently cased paths. Falls back to equality if either path is gone.
    try:
        same = standing_in.samefile(running)
    except OSError:
        same = standing_in == running
    if same:
        return

    _LOGGER.warning(
        "Running ESPHome from a different checkout than the one you are in:\n"
        "  running from: %s\n"
        "  you are in:   %s\n"
        "The installed esphome resolves to the first, so its sources are used.\n"
        "Run 'python -m esphome' from the second to use that one instead.",
        running,
        standing_in,
    )


_INTEL_MACOS_REMOVAL = "2027.6.0"
_INTEL_MACOS_WARNED_ENV = "ESPHOME_INTEL_MACOS_WARNED"


def _warn_if_intel_macos() -> None:
    """Warn that Intel (x86_64) Python on macOS loses support by _INTEL_MACOS_REMOVAL."""
    if (
        not IS_MACOS
        or platform.machine() != "x86_64"
        or _INTEL_MACOS_WARNED_ENV in os.environ
    ):
        return
    _LOGGER.warning(
        "Support for Intel Macs will end in ESPHome %s or earlier. The Python "
        "packages ESPHome depends on have stopped publishing Intel macOS builds, "
        "so future releases will not install on this machine. On an Apple "
        "Silicon Mac, switch to a native arm64 Python.",
        _INTEL_MACOS_REMOVAL,
    )


def run_esphome(argv):
    from esphome.address_cache import AddressCache

    args = parse_args(argv)
    CORE.dashboard = args.dashboard
    CORE.testing_mode = args.testing_mode
    CORE.error_format = args.error_format

    # Create address cache from command-line arguments
    CORE.address_cache = AddressCache.from_cli_args(
        args.mdns_address_cache, args.dns_address_cache
    )
    # Override log level if verbose is set
    if args.verbose:
        args.log_level = "DEBUG"
    elif args.quiet:
        args.log_level = "CRITICAL"

    setup_log(log_level=args.log_level)
    # Taken out of the environment before any command runs, so no build
    # tool inherits a key a calling program handed over
    args.env_ota_key = os.environ.pop(ENV_OTA_KEY, None)
    args.env_ota_password = os.environ.pop(ENV_OTA_PASSWORD, None)
    args.env_api_key = os.environ.pop(ENV_API_KEY, None)
    if args.env_api_key is not None and args.command != "recover-yaml":
        _LOGGER.warning(
            "%s is set but the %s command does not use it", ENV_API_KEY, args.command
        )
    if args.env_ota_password is not None:
        if args.command != "upload":
            _LOGGER.warning(
                "%s is set but the %s command does not use it",
                ENV_OTA_PASSWORD,
                args.command,
            )
        elif args.configuration:
            # The config's own OTA password applies
            _LOGGER.warning(
                "%s is set but an upload with a configuration does not use it",
                ENV_OTA_PASSWORD,
            )
            args.env_ota_password = None
    if args.command in ("upload", "run"):
        # One key is one device's; several configs run in child processes
        # that would never see it
        if (args.env_ota_key is not None or args.prompt_ota_key) and len(
            args.configuration
        ) > 1:
            raise EsphomeError(
                f"--prompt-ota-key and {ENV_OTA_KEY} take one configuration; "
                f"{len(args.configuration)} were given"
            )
    elif args.env_ota_key is not None:
        _LOGGER.warning(
            "%s is set but the %s command does not use it", ENV_OTA_KEY, args.command
        )
    _warn_if_source_tree_mismatch()
    _warn_if_intel_macos()

    if args.command in PRE_CONFIG_ACTIONS:
        try:
            return PRE_CONFIG_ACTIONS[args.command](args)
        except EsphomeError as e:
            _LOGGER.error(e, exc_info=args.verbose)
            return 1

    _LOGGER.info("ESPHome %s", const.__version__)

    if args.command == "upload":
        if not args.configuration:
            try:
                return command_upload_without_config(args)
            except EsphomeError as e:
                _LOGGER.error(e, exc_info=args.verbose)
                return 1
        if args.ota_port is not None or args.ota_password is not None:
            # The config's own OTA settings apply; quietly ignoring these
            # would send the wrong password or port
            _LOGGER.error(
                "--ota-port and --ota-password only apply to an upload "
                "without a configuration"
            )
            return 1

    # Multiple configurations: use subprocesses to avoid state leakage
    # between compilations (e.g., LVGL touchscreen state in module globals)
    if len(args.configuration) > 1:
        # Build command by reusing argv, replacing all configs with single file
        # argv[0] is the program path, skip it since we prefix with "esphome"
        def build_command(f):
            return (
                [*ESPHOME_COMMAND]
                + [arg for arg in argv[1:] if arg not in args.configuration]
                + [str(f)]
            )

        return run_multiple_configs(args.configuration, build_command)

    # Single configuration
    conf_path = Path(args.configuration[0])
    if any(conf_path.name == x for x in SECRETS_FILES):
        _LOGGER.warning("Skipping secrets file %s", conf_path)
        return 0

    # Bundle support: if the configuration is a .esphomebundle, extract it
    # and rewrite conf_path to the extracted YAML config. The suffix check
    # stays inline so the ordinary run never imports esphome.bundle.
    if conf_path.name.lower().endswith(BUNDLE_EXTENSION):
        if args.command == "rotate-key":
            # The edits would land in the extracted copy, which the next run replaces
            _LOGGER.error(
                "rotate-key edits the yaml; run it on the source configuration"
            )
            return 1
        from esphome.bundle import prepare_bundle_for_compile

        _LOGGER.info("Extracting config bundle %s...", conf_path)
        conf_path = prepare_bundle_for_compile(conf_path)
        # Update the argument so downstream code sees the extracted path
        args.configuration[0] = str(conf_path)

    CORE.config_path = conf_path
    CORE.dashboard = args.dashboard
    CORE.skip_bootloader = getattr(args, "skip_bootloader", False)
    if args.toolchain is not None:
        # CLI toolchain wins over esp32.toolchain in YAML.
        CORE.toolchain = args.toolchain

    # Commands that don't need fresh external components: logs just connects
    # to the device, and clean is about to delete the build directory.
    skip_external = args.command in ("logs", "clean")
    command_line_substitutions = dict(args.substitution) if args.substitution else {}

    # Fast path for upload/logs: reuse the validated-config cache the
    # last compile wrote. Falls back to read_config when missing/stale.
    # Skipped when -s overrides are passed, since the cache was written
    # against the previous substitution set.
    config: ConfigType | None = None
    cache_write_eligible = (
        args.command in ("upload", "logs") and not command_line_substitutions
    )
    # An explicit --toolchain must re-run the per-platform validators, so
    # gate only the cache read; the refresh below saves the result unless
    # the sidecar records a different toolchain.
    cache_read_eligible = cache_write_eligible and args.toolchain is None
    if cache_read_eligible:
        from esphome.compiled_config import load_compiled_config

        config = load_compiled_config(conf_path)
        if config is not None:
            _LOGGER.info(
                "Loaded validated config cache for %s, skipping validation.",
                conf_path.name,
            )

    cache_missed = config is None
    if cache_missed:
        from esphome.config import read_config

        config = read_config(
            command_line_substitutions,
            skip_external_update=skip_external,
            # `esphome config --no-defaults` prints it; rotate-key edits the
            # source lines it keeps
            snapshot_user_config=getattr(args, "no_defaults", False)
            or args.command == "rotate-key",
        )
        if config is None:
            return 2
    CORE.config = config

    # The cache fast path skips validation, and legacy sidecars lack the
    # toolchain field. Must run before the cache refresh below.
    if CORE.toolchain is None:
        CORE.toolchain = Toolchain.PLATFORMIO

    # Refresh the cache so the next upload/logs hits the fast path
    # instead of re-running read_config.
    if cache_write_eligible and cache_missed:
        from esphome.compiled_config import save_compiled_config_and_sidecar

        save_compiled_config_and_sidecar(config)

    if args.command not in POST_CONFIG_ACTIONS:
        safe_print(f"Unknown command {args.command}")
        return 1

    try:
        return POST_CONFIG_ACTIONS[args.command](args, config)
    except EsphomeError as e:
        _LOGGER.error(e, exc_info=args.verbose)
        return 1


def main():
    try:
        return run_esphome(sys.argv)
    except EsphomeError as e:
        _LOGGER.error(e)
        return 1
    except KeyboardInterrupt:
        return 1


if __name__ == "__main__":
    sys.exit(main())
