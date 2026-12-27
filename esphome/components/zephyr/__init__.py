from argparse import Namespace
from collections.abc import Callable, Hashable
import logging
import os
from pathlib import Path
import textwrap
from types import ModuleType
from typing import TYPE_CHECKING, Literal, NamedTuple, NotRequired, TypedDict

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import (
    CONF_BOARD,
    CONF_COMPILE_PROCESS_LIMIT,
    CONF_ESPHOME,
    CONF_FRAMEWORK,
    CONF_TOOLCHAIN,
    CONF_TYPE,
    CONF_VARIANT,
    CONF_VERSION,
    KEY_CORE,
    KEY_TARGET_FRAMEWORK,
    KEY_TARGET_PLATFORM,
    Toolchain,
)
from esphome.core import CORE, CoroPriority, EsphomeError, coroutine_with_priority
from esphome.core.config import (
    BOARD_MAX_LENGTH,
    debug_scheduler_enabled,
    environment_variables,
)
from esphome.helpers import copy_file_if_changed, write_file_if_changed
from esphome.types import ConfigType
from esphome.writer import clean_cmake_cache

from .const import (
    KEY_BOARD,
    KEY_BOOTLOADER,
    KEY_EXTRA_BUILD_FILES,
    KEY_KCONFIG,
    KEY_OVERLAY,
    KEY_OVERLAY_BUILDER,
    KEY_PM_STATIC,
    KEY_PRJ_CONF,
    KEY_SYSBUILD,
    KEY_VARIANT_RESOLVED,
    KEY_ZEPHYR,
    zephyr_ns,
)

if TYPE_CHECKING:
    from .variants import ZephyrManifest, ZephyrVariant, ZephyrVariantResolved

CODEOWNERS = ["@tomaszduda23"]
DOMAIN = "zephyr"

_LOGGER = logging.getLogger(__name__)


class HexValue:
    """Wrap an integer so it is written as 0x... in prj.conf (required for hex Kconfig types)."""

    def __init__(self, value: int) -> None:
        self.value = value

    def __eq__(self, other: object) -> bool:
        if isinstance(other, HexValue):
            return self.value == other.value
        return NotImplemented

    def __repr__(self) -> str:
        return f"HexValue(0x{self.value:X})"

    def __str__(self) -> str:
        return f"0x{self.value:X}"


PrjConfValueType = bool | str | int | HexValue


class Section:
    def __init__(self, name: str, address: int, size: int, region: str) -> None:
        self.name = name
        self.address = address
        self.size = size
        self.region = region
        self.end_address = self.address + self.size

    def __str__(self) -> str:
        return (
            f"{self.name}:\n"
            f"  address: 0x{self.address:X}\n"
            f"  end_address: 0x{self.end_address:X}\n"
            f"  region: {self.region}\n"
            f"  size: 0x{self.size:X}"
        )


class CdcAcmUser(NamedTuple):
    name: str
    # Only writes with uart_poll_out() and never sets the IRQ callback (the logger)
    write_only: bool
    # Can share the port with write-only users (protocols that skip unframed text)
    allow_write_only: bool


class ZephyrData(TypedDict):
    board: str
    bootloader: str
    prj_conf: dict[str, dict[str, tuple[PrjConfValueType, bool]]]
    overlay: dict[str, str]
    extra_build_files: dict[str, Path]
    pm_static: list[Section]
    kconfig: str
    sysbuild: bool
    overlay_builder: list[Callable[[], str]]
    # CDC ACM port number -> components that use it
    cdc_acm_users: dict[int, list[CdcAcmUser]]
    # Add port 0 even when no component claims a port (see zephyr_require_cdc_acm())
    cdc_acm_required: bool
    # The active variant with its resolved manifest and version; set by the chips in a
    # platform's zephyr_variants, not by nrf52
    variant_resolved: NotRequired["ZephyrVariantResolved"]
    # Board -> its parsed devicetree (an edtlib EDT); dts_lookup
    board_edt_cache: NotRequired[dict[str, object]]
    # (board, lookup) -> what dts_lookup read from that devicetree
    board_lookup_cache: NotRequired[dict[tuple[str, Hashable], object]]


def zephyr_set_core_data(config: ConfigType) -> None:
    CORE.data[KEY_ZEPHYR] = ZephyrData(
        board=config[CONF_BOARD],
        bootloader=config[KEY_BOOTLOADER],
        prj_conf={},
        overlay={
            "": "",
        },  # set empty to make sure that overlay is cleared after config change
        overlay_builder=[],
        cdc_acm_users={},
        cdc_acm_required=False,
        extra_build_files={},
        pm_static=[],
        kconfig="",
        # When OTA is disabled, the image is built without a bootloader even if the
        # config says `bootloader: mcuboot`, so the image can be smaller. This was
        # the default behaviour in SDK 2.6.1.
        sysbuild=False,
    )


def zephyr_data() -> ZephyrData:
    return CORE.data[KEY_ZEPHYR]


def _get_data() -> ZephyrData | dict[str, object]:
    """Raise if the platform schema, which sets the target framework, has not run yet."""
    if (data := CORE.data.get(KEY_ZEPHYR)) is not None:
        return data
    if (framework := CORE.data.get(KEY_CORE, {}).get(KEY_TARGET_FRAMEWORK)) is None:
        raise RuntimeError("Zephyr variant read before the platform schema set it")
    if framework == KEY_ZEPHYR:
        raise RuntimeError("Zephyr build without Zephyr data")
    return {}


def _variant_resolved() -> "ZephyrVariantResolved | None":
    """The active variant with the manifest and version its `framework:` block resolved
    to; None as for zephyr_variant_name()."""
    return _get_data().get(KEY_VARIANT_RESOLVED)


def zephyr_variant() -> "ZephyrVariant | None":
    """The active variant's ZephyrVariant; None as for zephyr_variant_name()."""
    resolved = _variant_resolved()
    return resolved.variant if resolved is not None else None


def zephyr_variant_name() -> str | None:
    """The active chip from a platform's zephyr_variants; None for nrf52 and others."""
    variant = zephyr_variant()
    return variant.name if variant is not None else None


def zephyr_variant_family_module() -> ModuleType | None:
    """The active variant's family module; None without one, or as for zephyr_variant_name()."""
    variant = zephyr_variant()
    return variant.family_module if variant is not None else None


def zephyr_variant_family_name() -> str | None:
    """The active variant's family name, e.g. "stm32"; None without one, or as for
    zephyr_variant_name()."""
    family = zephyr_variant_family_module()
    return family.FAMILY if family is not None else None


def zephyr_framework_type() -> str | None:
    """The active `framework: type:`, e.g. "zephyr"; None as for zephyr_variant_name()."""
    manifest = zephyr_manifest()
    return manifest.framework_type if manifest is not None else None


def zephyr_manifest() -> "ZephyrManifest | None":
    """The manifest the active variant's `framework: type:` selected; None as for
    zephyr_variant_name()."""
    resolved = _variant_resolved()
    return resolved.manifest if resolved is not None else None


def zephyr_additional_framework_projects() -> frozenset[str]:
    """Projects beyond the framework's required ones: the family's HALs on mainline."""
    # deferred: the variants module imports this one
    from .variants import ZEPHYR_MAINLINE

    if zephyr_manifest() != ZEPHYR_MAINLINE:
        return frozenset()
    # Mainline fetches no vendor HAL by default, so the family must name its own
    if (family := zephyr_variant_family_module()) is None:
        raise RuntimeError(
            f"{zephyr_variant_name()} builds on mainline Zephyr without a family "
            "to name its vendor HALs"
        )
    return family.ADDITIONAL_FRAMEWORK_PROJECTS


# `type:` and `version:` are checked by the variant's config_schema, which knows its
# manifests; see resolve_variant()
_FRAMEWORK_SCHEMA: cv.Schema = cv.Schema(
    {
        cv.Optional(CONF_TYPE): cv.string_strict,
        # "recommended" is the manifest's default version, the same as leaving it out
        cv.Optional(CONF_VERSION): cv.string_strict,
    }
)


def zephyr_toolchain_schema(variant_modules: dict[str, ModuleType]) -> cv.Schema:
    """The <platform>: schema, limited to the platform's `variant_modules`."""
    return cv.Schema(
        {
            cv.Required(CONF_VARIANT): cv.one_of(*variant_modules, upper=True),
            cv.Optional(CONF_BOARD): cv.All(
                cv.string_strict, cv.ByteLength(max=BOARD_MAX_LENGTH)
            ),
            cv.Optional(CONF_FRAMEWORK, default={}): _FRAMEWORK_SCHEMA,
            # Zephyr is the only one; accepted as on nrf52
            cv.Optional(CONF_TOOLCHAIN): cv.toolchain_enum((Toolchain.ZEPHYR,)),
        }
    )


def zephyr_config_schema(
    config: ConfigType, variant_modules: dict[str, ModuleType], platform: str
) -> ConfigType:
    """Validate a <platform>: block whose variants come from `variant_modules`."""
    core = CORE.data.setdefault(KEY_CORE, {})
    core[KEY_TARGET_PLATFORM] = platform
    core[KEY_TARGET_FRAMEWORK] = KEY_ZEPHYR
    config = zephyr_toolchain_schema(variant_modules)(config)
    # The schema's toolchain: key, the command line or the default
    config = cv.resolve_toolchain(platform, (Toolchain.ZEPHYR,), Toolchain.ZEPHYR)(
        config
    )
    variant_module = variant_modules[config[CONF_VARIANT]]
    return variant_module.config_schema(config)


def zephyr_add_prj_conf(
    name: str,
    value: PrjConfValueType,
    required: bool = True,
    image: str = "",
) -> None:
    """Set an zephyr prj conf value."""
    if not name.startswith("CONFIG_"):
        name = "CONFIG_" + name
    if image not in zephyr_data()[KEY_PRJ_CONF]:
        zephyr_data()[KEY_PRJ_CONF][image] = {}
    prj_conf = zephyr_data()[KEY_PRJ_CONF][image]
    if name not in prj_conf:
        prj_conf[name] = (value, required)
        return
    old_value, old_required = prj_conf[name]
    if old_value != value and old_required:
        raise ValueError(
            f"{name} already set with value '{old_value}', cannot set again to '{value}'"
        )
    if required:
        prj_conf[name] = (value, required)


def zephyr_add_prj_conf_min(name: str, value: int, image: str = "") -> None:
    """Require a numeric zephyr prj conf value of at least ``value``.

    For sizes several components ask for, such as the main stack: the largest
    request wins instead of two different requests failing the build.
    """
    if not name.startswith("CONFIG_"):
        name = "CONFIG_" + name
    prj_conf = zephyr_data()[KEY_PRJ_CONF].setdefault(image, {})
    if name in prj_conf:
        value = max(value, prj_conf[name][0])
    prj_conf[name] = (value, True)


def zephyr_add_overlay(content: str, image: str = "") -> None:
    data = zephyr_data()
    if image not in data[KEY_OVERLAY]:
        data[KEY_OVERLAY][image] = ""
    data[KEY_OVERLAY][image] += textwrap.dedent(content)


def zephyr_entropy_to_code(
    rng_compat: str | None, advice: str = "", *, allow_insecure: bool = False
) -> None:
    """Give random_bytes() an entropy source: the board's zephyr,entropy choice, else
    the SoC's first `rng_compat` node, enabled and chosen; else, with `allow_insecure`,
    Zephyr's insecure test generator. Raises EsphomeError without it.
    `rng_compat` None: the chip has no hardware source to use. `allow_insecure` is for
    variants with such chips. `advice` ends the warning the test generator gets."""
    # deferred: dts_lookup imports this module
    from .dts_lookup import get_rng_node_ref

    board = zephyr_data()[KEY_BOARD]
    if rng_compat is not None and (ref := get_rng_node_ref(board, rng_compat)):
        zephyr_add_prj_conf("ENTROPY_GENERATOR", True)
        # Zephyr reads only the chosen node; random_bytes() needs its driver for sys_csrand_get()
        zephyr_add_overlay(
            f'&{ref} {{ status = "okay"; }};\n'
            f"/ {{ chosen {{ zephyr,entropy = &{ref}; }}; }};"
        )
        return
    if not allow_insecure:
        raise EsphomeError(
            f"Board '{board}' has no hardware random number source ESPHome can use, and "
            f"{zephyr_variant_name()} does not allow an insecure software one"
        )
    zephyr_add_prj_conf("TEST_RANDOM_GENERATOR", True)
    _LOGGER.warning(
        "Board '%s' has no hardware random number source ESPHome can use, so an "
        "insecure software one is used (CONFIG_TEST_RANDOM_GENERATOR). WPA2 and "
        "TLS keys are not secure.%s",
        board,
        f" {advice}" if advice else "",
    )


def zephyr_add_overlay_builder(func: Callable[[], str]) -> None:
    data = zephyr_data()
    if func not in data[KEY_OVERLAY_BUILDER]:
        data[KEY_OVERLAY_BUILDER].append(func)


def add_extra_build_file(filename: str, path: Path) -> bool:
    """Add an extra build file to the project."""
    extra_build_files = zephyr_data()[KEY_EXTRA_BUILD_FILES]
    if filename not in extra_build_files:
        extra_build_files[filename] = path
        return True
    return False


def add_extra_script(stage: str, filename: str, path: Path) -> None:
    """Add an extra script to the project."""
    key = f"{stage}:{filename}"
    if add_extra_build_file(filename, path):
        cg.add_platformio_option("extra_scripts", [key])


def zephyr_to_code(config: ConfigType) -> None:
    cg.add_build_flag("-DUSE_ZEPHYR")
    # Zephyr's base warnings include -Wdouble-promotion, which every float passed to a log call
    # trips; the promotion is how variadic arguments work, so the warning only adds noise
    cg.add_build_flag("-Wno-double-promotion")
    cg.add_define("USE_NATIVE_64BIT_TIME")
    # The settings subsystem finds stored preferences by key, so key migration is possible
    cg.add_define("USE_PREFERENCE_KEY_LOOKUP")
    cg.set_cpp_standard("gnu++20")
    # c++ support
    zephyr_add_prj_conf("STD_CPP20", True)

    # <err> os: ***** USAGE FAULT *****
    # <err> os:   Illegal load of EXC_RETURN into PC
    zephyr_add_prj_conf("MAIN_STACK_SIZE", 2048, required=False)

    CORE.add_job(_cdc_acm_to_code)


@coroutine_with_priority(CoroPriority.FINAL)
async def _cdc_acm_to_code() -> None:
    # Runs last so these required options override the optional defaults that
    # platforms (nrf52) set during their own to_code
    _cdc_acm_add_ports()


PreferenceStorage = Literal["NVS", "ZMS"]


def zephyr_setup_preferences(storage: PreferenceStorage = "NVS") -> None:
    """Store preferences through the settings subsystem.

    `storage` picks the Zephyr storage backend: NVS for flash, ZMS for RRAM and MRAM.
    """
    cg.add(zephyr_ns.setup_preferences())
    zephyr_add_prj_conf("SETTINGS", True)
    zephyr_add_prj_conf(storage, True)
    zephyr_add_prj_conf(f"SETTINGS_{storage}", True)
    zephyr_add_prj_conf("FLASH_MAP", True)
    zephyr_add_prj_conf("FLASH", True)


def _format_prj_conf_val(value: PrjConfValueType) -> str:
    if isinstance(value, bool):
        return "y" if value else "n"
    if isinstance(value, HexValue):
        return hex(value.value)
    if isinstance(value, int):
        return str(value)
    if isinstance(value, str):
        return f'"{value}"'
    raise ValueError


def zephyr_claim_cdc_acm(
    id: int,
    user: str,
    *,
    write_only: bool = False,
    allow_write_only: bool = False,
) -> None:
    """Reserve CDC ACM port `id` for `user`. Call from FINAL_VALIDATE_SCHEMA.

    zephyr_to_code() later adds the device tree node and Kconfig options for
    every claimed port, so components do not set up the port themselves.

    Components on the same port share one device, and the device has only one
    IRQ callback slot: the component set up last takes all received data from
    the other. So a port normally has one user. The exception is a `write_only`
    user (the logger), which never sets the IRQ callback; it may share the port
    with a user that sets `allow_write_only` because its protocol skips text
    that is not part of its own frames (mcumgr).
    """
    new = CdcAcmUser(user, write_only, allow_write_only)
    users = zephyr_data()["cdc_acm_users"].setdefault(id, [])
    for other in users:
        if other.name == user:
            return
        if (new.write_only and other.allow_write_only) or (
            other.write_only and new.allow_write_only
        ):
            continue
        raise cv.Invalid(
            f"USB CDC ACM port {id} (cdc_acm_uart{id}) is used by both "
            f"'{other.name}' and '{user}'. Each port can only be used by one component."
        )
    users.append(new)


def zephyr_use_usb_device_next() -> bool:
    """Return True when the build uses the new Zephyr USB device stack.

    The new stack (device_next) is used from nRF Connect SDK 3.4.1, where the
    legacy stack is deprecated. Older SDKs keep the legacy stack.
    """
    return CORE.is_nrf52 and CORE.framework_version >= cv.Version(3, 4, 1)


def _disable_board_cdc_acm_overlay() -> str:
    """Disable the CDC ACM port that boards with a USB serial backend add.

    On boards without that port the overlay adds an empty disabled node, which
    does nothing, so it is safe on every board.
    """
    return """
        &zephyr_udc0 {
            board_cdc_acm_uart: board_cdc_acm_uart {
                status = "disabled";
            };
        };
    """


def zephyr_enable_usb_cdc_acm() -> None:
    """Enable the USB device stack with the CDC ACM class."""
    zephyr_add_prj_conf("SERIAL", True)
    # DTR (port opened) and the bit rate are read with uart_line_ctrl_get()
    zephyr_add_prj_conf("UART_LINE_CTRL", True)
    if zephyr_use_usb_device_next():
        zephyr_add_prj_conf("USB_DEVICE_STACK", False)
        zephyr_add_prj_conf("USB_DEVICE_STACK_NEXT", True)
        zephyr_add_prj_conf("USBD_CDC_ACM_CLASS", True)
        # The serial number string descriptor is read from the chip ID
        zephyr_add_prj_conf("HWINFO", True)
        # prevent logging when buffer is full
        zephyr_add_prj_conf("USBD_CDC_ACM_LOG_LEVEL_WRN", True)
        # Boards with a USB serial backend (xiao_ble, feather_nrf52840, ...) start their own USB
        # device at boot with their own CDC ACM port. usb_device.cpp sets up the device instead,
        # and only the ports ESPHome adds may be on the bus.
        zephyr_add_prj_conf("CDC_ACM_SERIAL_INITIALIZE_AT_BOOT", False)
        zephyr_add_overlay_builder(_disable_board_cdc_acm_overlay)
        return
    zephyr_add_prj_conf("USB_DEVICE_STACK", True)
    zephyr_add_prj_conf("USB_CDC_ACM", True)
    # prevent device to go to susspend, without this communication stop working in python
    # there should be a way to solve it
    zephyr_add_prj_conf("USB_DEVICE_REMOTE_WAKEUP", False)
    # prevent logging when buffer is full
    zephyr_add_prj_conf("USB_CDC_ACM_LOG_LEVEL_WRN", True)


def zephyr_enable_cdc_acm_rate_callback() -> None:
    """Make the bit rate a USB host sets on a CDC ACM port reach zephyr::CdcAcm."""
    cg.add_define("USE_ZEPHYR_CDC_ACM_RATE_CALLBACK")
    # The new stack reports the rate with a USB device message, so it needs no option
    if not zephyr_use_usb_device_next():
        zephyr_add_prj_conf("CDC_ACM_DTE_RATE_CALLBACK_SUPPORT", True)
        # The callback runs on the USB driver's 1 KB work queue and posts to the scheduler;
        # with debug_scheduler that post formats log lines there, about 1.3 KB of stack
        if debug_scheduler_enabled():
            zephyr_add_prj_conf_min("USB_NRFX_WORK_QUEUE_STACK_SIZE", 2048)


def zephyr_require_cdc_acm() -> None:
    """Make sure the USB device has a CDC ACM port, even when no component claims one.

    For users that only watch the bit rate the host sets (DFU), which works on any
    port. On the legacy stack, boards with a USB serial backend keep their own port.
    """
    zephyr_enable_usb_cdc_acm()
    if zephyr_use_usb_device_next():
        zephyr_data()["cdc_acm_required"] = True


def zephyr_enable_poweroff() -> None:
    """Enable sys_poweroff(); Zigbee builds leave it out and stay awake instead."""
    if "zigbee" not in CORE.loaded_integrations:
        zephyr_add_prj_conf("POWEROFF", True)


def _cdc_acm_add_ports() -> None:
    """Set up every CDC ACM port claimed with zephyr_claim_cdc_acm()."""
    data = zephyr_data()
    ids = sorted(data["cdc_acm_users"])
    if not ids and data["cdc_acm_required"]:
        ids = [0]
    if not ids:
        return
    zephyr_enable_usb_cdc_acm()
    nodes = "".join(
        f"""
                cdc_acm_uart{id}: cdc_acm_uart{id} {{
                    compatible = "zephyr,cdc-acm-uart";
                }};"""
        for id in ids
    )
    zephyr_add_overlay(
        f"""
            &zephyr_udc0 {{{nodes}
            }};
        """
    )


def zephyr_add_kconfig(kconfig: str) -> None:
    zephyr_data()[KEY_KCONFIG] += textwrap.dedent(kconfig) + "\n"


def zephyr_add_pm_static(sections: list[Section]) -> None:
    zephyr_data()[KEY_PM_STATIC].extend(sections)


def _write_file_if_changed_or_remove_when_empty(path: Path, content: str) -> bool:
    """Write content to path, or remove a stale file when content is empty.

    Returns True if the file changed on disk.
    """
    if content:
        return write_file_if_changed(path, content)
    if path.is_file():
        path.unlink()
        return True
    return False


def copy_files() -> None:
    for builder_func in zephyr_data()[KEY_OVERLAY_BUILDER]:
        overlay_contents = builder_func()
        zephyr_add_overlay(overlay_contents)

    changed = False

    for image, want_opts in zephyr_data()[KEY_PRJ_CONF].items():
        prj_conf = (
            "\n".join(
                f"{name}={_format_prj_conf_val(value[0])}"
                for name, value in sorted(want_opts.items())
            )
            + "\n"
        )

        if image:
            path = CORE.relative_build_path(f"zephyr/sysbuild/{image}.conf")
        else:
            path = CORE.relative_build_path("zephyr/prj.conf")

        changed |= write_file_if_changed(path, prj_conf)

    for image, content in zephyr_data()[KEY_OVERLAY].items():
        if image:
            path = CORE.relative_build_path(f"zephyr/sysbuild/{image}.overlay")
        else:
            path = CORE.relative_build_path("zephyr/app.overlay")
        changed |= write_file_if_changed(path, content)

    for filename, path in zephyr_data()[KEY_EXTRA_BUILD_FILES].items():
        changed |= copy_file_if_changed(
            path,
            CORE.relative_build_path(filename),
        )

    pm_static = "\n".join(str(item) for item in zephyr_data()[KEY_PM_STATIC])
    changed |= _write_file_if_changed_or_remove_when_empty(
        CORE.relative_build_path("zephyr/pm_static.yml"), pm_static
    )

    kconfig = zephyr_data()[KEY_KCONFIG]
    if kconfig:
        kconfig = (
            textwrap.dedent(
                """
                menu "Zephyr"
                source "Kconfig.zephyr"
                endmenu
                """
            )
            + "\n"
            + kconfig
        )
    changed |= _write_file_if_changed_or_remove_when_empty(
        CORE.relative_build_path("zephyr/Kconfig"), kconfig
    )

    sysbuild_conf = ""
    if zephyr_data()[KEY_SYSBUILD]:
        sysbuild_conf = "SB_CONFIG_BOOTLOADER_MCUBOOT=y\n"
    changed |= _write_file_if_changed_or_remove_when_empty(
        CORE.relative_build_path("zephyr/sysbuild.conf"), sysbuild_conf
    )

    if changed:
        # A configure-time input changed; drop the CMake cache so the build
        # can't reuse stale configure results (the native sdk-nrf toolchain
        # rebuilds pristine when the cache is missing).
        clean_cmake_cache()


async def zephyr_toolchain_to_code(
    config: ConfigType, variant_module: ModuleType
) -> None:
    """Code generation of a platform building a Zephyr variant, whose module is
    `variant_module`."""
    # deferred: the variants module imports this one
    from .framework import install_workspace_and_toolchain

    # Core sets these at the end of code generation, too late for a proxy the install
    # needs
    os.environ.update(environment_variables())
    # Code generation reads the board's devicetree from the workspace; the compile
    # installs again for projects components ask for later
    install_workspace_and_toolchain()

    # Before zephyr_to_code: its weak 2048 is too small for these builds
    zephyr_add_prj_conf("MAIN_STACK_SIZE", 4096, required=False)
    zephyr_to_code(config)
    if (family := zephyr_variant_family_module()) is not None:
        family.to_code(config)
    variant_module.to_code(config)


def run_compile(args: Namespace, config: ConfigType) -> bool:
    """Build a platform's Zephyr variant with west."""
    # deferred: the variants module imports this one
    from esphome.build_helpers.ccache import resolve_ccache_path
    from esphome.build_helpers.idedata import warn_if_idedata_missing
    from esphome.framework_helpers import run_command_ok

    from .build_zephyr import (
        clean_changed_build,
        generate_cmake_lists,
        west_build_command,
    )
    from .framework import get_build_env, install_workspace_and_toolchain
    from .toolchain import get_build_dir, get_idedata

    # Again: components may ask for more projects after code generation
    python_executable, framework_path, sdk_path = install_workspace_and_toolchain()
    env = get_build_env(
        python_executable, framework_path, sdk_path, resolve_ccache_path()
    )
    if (limit := config[CONF_ESPHOME].get(CONF_COMPILE_PROCESS_LIMIT)) is not None:
        # west's -j would not reach the app's build, which sysbuild starts on its own
        env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(limit)

    build_dir = get_build_dir()
    clean_changed_build(build_dir, generate_cmake_lists("Zephyr", False))
    west_cmd = west_build_command(
        python_executable,
        zephyr_data()[KEY_BOARD],
        build_dir,
        build_dir.parent / "zephyr",
        # Off by default on mainline; the image paths assume its layout
        sysbuild=True,
    )
    if not run_command_ok(
        west_cmd,
        env=env,
        stream_output=True,
        cwd=str(framework_path),
        clean_env=True,
    ):
        raise EsphomeError("Zephyr native build failed")

    warn_if_idedata_missing(get_idedata)
    return True
