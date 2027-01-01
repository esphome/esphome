from dataclasses import dataclass, field
import logging

import esphome.codegen as cg
from esphome.components import api
from esphome.components.noise import (
    ENCRYPTION_SCHEMA,
    new_psk_progmem,
    static_encryption_key,
    validate_encryption_key,
)
from esphome.components.ota import (
    BASE_OTA_SCHEMA,
    DOMAIN as OTA_DOMAIN,
    OTAComponent,
    ota_ns,
    ota_to_code,
)
from esphome.config_helpers import (
    filter_source_files_from_defines,
    merge_platform_entries,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_API,
    CONF_ENCRYPTION,
    CONF_ESPHOME,
    CONF_ID,
    CONF_KEY,
    CONF_NUM_ATTEMPTS,
    CONF_OTA,
    CONF_PASSWORD,
    CONF_PLATFORM,
    CONF_PORT,
    CONF_REBOOT_TIMEOUT,
    CONF_SAFE_MODE,
    CONF_VERSION,
    CONF_WEB_SERVER,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_RP2,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE, core_data_accessor, coroutine_with_priority
from esphome.coroutine import CoroPriority
from esphome.espota2 import (
    CONF_ALLOW_DELTA,
    CONF_ALLOW_PLAINTEXT_UPLOAD,
    CONF_DELTA_BASE,
    CONF_OLD_KEY,
    DEFAULT_OTA_PORTS,
)
import esphome.final_validate as fv
from esphome.types import ConfigType

from .. import DOMAIN

CONF_ALLOW_PARTITION_ACCESS = "allow_partition_access"

_LOGGER = logging.getLogger(__name__)


CODEOWNERS = ["@esphome/core"]
DEPENDENCIES = ["network"]


def AUTO_LOAD(config: ConfigType) -> list[str]:
    """Auto-load sha256 only for password auth and noise only when encryption is
    configured; the api key offer inherits noise from the api component."""
    # A falsy config is a tooling probe for the maximal set
    if not config:
        return ["sha256", "socket", "noise"]
    base = ["socket"]
    # Keyed on the password alone, not password without encryption as USE_OTA_PASSWORD is:
    # final validation can merge ota blocks, and a merged block must not lack sha256
    if CONF_PASSWORD in config:
        base.append("sha256")
    if CONF_ENCRYPTION in config:
        base.append("noise")
    return base


@dataclass
class _OTAWarnings:
    # Final validation runs once per original entry, after same-port entries were merged into one
    password_ports: set[int] = field(default_factory=set)


_get_warnings = core_data_accessor("esphome_ota", _OTAWarnings)

esphome = cg.esphome_ns.namespace("esphome")
ESPHomeOTAComponent = esphome.class_("ESPHomeOTAComponent", OTAComponent)


def _check_same_port_merge(merged: ConfigType, ota_conf: ConfigType) -> None:
    if merged[CONF_VERSION] != ota_conf.get(CONF_VERSION):
        raise cv.Invalid(
            f"Found multiple configurations but {CONF_VERSION} is inconsistent"
        )
    if merged[CONF_ID].is_manual and ota_conf.get(CONF_ID).is_manual:
        raise cv.Invalid(f"Found multiple configurations but {CONF_ID} is inconsistent")
    if (
        CONF_PASSWORD in merged
        and CONF_PASSWORD in ota_conf
        and merged[CONF_PASSWORD] != ota_conf[CONF_PASSWORD]
    ):
        raise cv.Invalid(
            f"Found multiple configurations but {CONF_PASSWORD} is inconsistent"
        )
    # Encryption blocks conflict only when both pin a key; a bare
    # `encryption:` (a package/device split) is compatible with a
    # keyed one, and merge_config yields the keyed result
    merged_enc = merged.get(CONF_ENCRYPTION, {})
    other_enc = ota_conf.get(CONF_ENCRYPTION, {})
    for option in (CONF_KEY, CONF_OLD_KEY):
        merged_key = merged_enc.get(option)
        other_key = other_enc.get(option)
        if merged_key and other_key and merged_key != other_key:
            raise cv.Invalid(
                f"Found multiple configurations but {CONF_ENCRYPTION} "
                f"{option} is inconsistent"
            )


def ota_esphome_final_validate(config: ConfigType) -> None:
    full_conf = fv.full_config.get()
    full_ota_conf = full_conf[OTA_DOMAIN]
    for ota_conf in full_ota_conf:
        if ota_conf.get(CONF_PLATFORM) != DOMAIN:
            continue
        for option in (CONF_ALLOW_DELTA, CONF_ALLOW_PARTITION_ACCESS):
            if ota_conf.get(option) and not CORE.is_esp32:
                raise cv.Invalid(f"{option} is only supported on the esp32")
    result = merge_platform_entries(
        full_ota_conf,
        DOMAIN,
        key=lambda ota_conf: ota_conf.get(CONF_PORT),
        check=_check_same_port_merge,
    )
    merged_ota_esphome_configs_by_port = result.merged
    ports_with_merged_configs = [
        port for port, count in result.counts.items() for _ in range(count - 1)
    ]

    if len(merged_ota_esphome_configs_by_port) > 1:
        raise cv.Invalid(
            f"Only a single port is supported for '{CONF_OTA}' "
            f"'{CONF_PLATFORM}: {CONF_ESPHOME}'. Got ports "
            f"{sorted(merged_ota_esphome_configs_by_port.keys())}. Consolidate "
            f"onto a single port; configs sharing a port are merged automatically."
        )

    api_conf = full_conf.get(CONF_API) or {}
    for ota_conf in merged_ota_esphome_configs_by_port.values():
        # Merging same-port blocks can combine a password from one block with
        # encryption from another; re-check the exclusion on the merged result.
        _validate_no_password_with_encryption(ota_conf)
        if CONF_DELTA_BASE in ota_conf and not ota_conf.get(CONF_ALLOW_DELTA):
            raise cv.Invalid(f"{CONF_DELTA_BASE} needs '{CONF_ALLOW_DELTA}: true'")
        if (encryption_conf := ota_conf.get(CONF_ENCRYPTION)) is not None:
            _resolve_encryption_key(encryption_conf, api_conf)
            continue
        # An empty password still compiles the check, for set_auth_password() in a lambda
        if CONF_PASSWORD not in ota_conf:
            continue
        warned = _get_warnings().password_ports
        if ota_conf[CONF_PORT] in warned:
            continue
        warned.add(ota_conf[CONF_PORT])
        # Remove before 2027.7.0: the password becomes an error, except next to allow_plaintext_upload
        if static_encryption_key(api_conf) is not None:
            hint = f" (a bare '{CONF_ENCRYPTION}:' block reuses the '{CONF_API}' key)"
        elif CONF_ENCRYPTION in api_conf:
            hint = (
                f" with its own '{CONF_KEY}:' (the '{CONF_API}' key is provisioned "
                f"at runtime and cannot be reused; for the first upload to a device "
                f"that runs a provisioned key, set that key as '{CONF_OLD_KEY}' or "
                "flash over serial)"
            )
        else:
            hint = ""
        _LOGGER.warning(
            "'%s' %s is deprecated and will be removed in ESPHome 2027.7.0. "
            "It authenticates the uploader but does not encrypt the upload, so "
            "the firmware image and the secrets in it can cross the network in "
            "plaintext. Use '%s' instead%s - "
            "see https://esphome.io/components/ota/esphome/#configuration-variables",
            CONF_OTA,
            CONF_PASSWORD,
            CONF_ENCRYPTION,
            hint,
        )
        if CONF_ENCRYPTION in api_conf and not api_conf[CONF_ENCRYPTION].get(CONF_KEY):
            # Holds until the password is replaced by an ota key
            _LOGGER.warning(
                "Whoever provisions the '%s' %s %s can upload firmware without the "
                "'%s' %s; add a 'provisioning:' block to limit when a key can be "
                "provisioned",
                CONF_API,
                CONF_ENCRYPTION,
                CONF_KEY,
                CONF_OTA,
                CONF_PASSWORD,
            )
    # web_server and prometheus keep the shared listener up; the captive
    # portal's copy only exists on the fallback AP and is the recovery path.
    # web_server `ota: false` gates /update behind the captive portal on
    # every listener
    web_server_conf = full_conf.get(CONF_WEB_SERVER)
    plaintext_update_reachable = (
        web_server_conf.get(CONF_OTA) is not False
        if web_server_conf is not None
        else "prometheus" in full_conf
    )
    if (
        plaintext_update_reachable
        and any(conf.get(CONF_PLATFORM) == CONF_WEB_SERVER for conf in full_ota_conf)
        and any(
            CONF_ENCRYPTION in conf
            for conf in merged_ota_esphome_configs_by_port.values()
        )
    ):
        _LOGGER.warning(
            "OTA encryption does not cover the %s OTA platform; its "
            "plaintext /update endpoint accepts the same image",
            CONF_WEB_SERVER,
        )

    full_conf[OTA_DOMAIN] = result.entries
    fv.full_config.set(full_conf)

    if len(ports_with_merged_configs) > 0:
        _LOGGER.warning(
            "Found and merged multiple configurations for %s %s %s port(s) %s",
            CONF_OTA,
            CONF_PLATFORM,
            CONF_ESPHOME,
            ports_with_merged_configs,
        )


def _resolve_encryption_key(encryption_conf: ConfigType, api_conf: ConfigType) -> None:
    """Resolve the one encryption key per device into the ota block.

    An explicit ota key must match the api key, a bare block inherits it,
    a runtime provisioned api key cannot be inherited, and an old_key equal
    to the resolved key is a leftover from a finished rotation.
    """
    api_key = api_conf.get(CONF_ENCRYPTION, {}).get(CONF_KEY)
    if ota_key := encryption_conf.get(CONF_KEY):
        if api_key and ota_key != api_key:
            raise cv.Invalid(
                f"'{CONF_OTA}' {CONF_ENCRYPTION} {CONF_KEY} must match the "
                f"'{CONF_API}' {CONF_ENCRYPTION} {CONF_KEY}; omit the "
                f"'{CONF_OTA}' {CONF_KEY} to use the '{CONF_API}' one"
            )
    elif not api_key:
        if CONF_ENCRYPTION in api_conf:
            raise cv.Invalid(
                f"the '{CONF_API}' {CONF_ENCRYPTION} {CONF_KEY} is provisioned at "
                f"runtime and cannot be inherited at build time; set an explicit "
                f"'{CONF_OTA}' {CONF_ENCRYPTION} {CONF_KEY}"
            )
        raise cv.Invalid(
            f"'{CONF_OTA}' {CONF_ENCRYPTION} has no {CONF_KEY} and there is no "
            f"'{CONF_API}' {CONF_ENCRYPTION} {CONF_KEY} to inherit; set one of them"
        )
    else:
        encryption_conf[CONF_KEY] = api_key
    if encryption_conf.get(CONF_OLD_KEY) == encryption_conf[CONF_KEY]:
        raise cv.Invalid(
            f"'{CONF_OLD_KEY}' is the same as '{CONF_KEY}'; remove '{CONF_OLD_KEY}' "
            "once the device runs the new key"
        )


# Uploader side options live only on the ota block; the api block keeps the
# shared schema. The firmware is built with `key` alone, `old_key` never
# reaches the device
_ENCRYPTION_SCHEMA = ENCRYPTION_SCHEMA.extend(
    {
        cv.Optional(CONF_OLD_KEY): cv.sensitive(validate_encryption_key),
        cv.Optional(CONF_ALLOW_PLAINTEXT_UPLOAD): cv.boolean,
    }
)


def _encryption_schema(config: ConfigType | None) -> ConfigType:
    # Only a bare `encryption:` block is keyless; `false` or a list must fail
    return _ENCRYPTION_SCHEMA({} if config is None else config)


# Also called on merged same-port configs in final validate, where schemas
# do not run
def _validate_no_password_with_encryption(config: ConfigType) -> ConfigType:
    if (
        CONF_PASSWORD not in config
        or (encryption := config.get(CONF_ENCRYPTION)) is None
    ):
        return config
    # The migration install may still have to answer the old firmware's
    # password prompt on the plaintext leg; the password is not built in
    if encryption.get(CONF_ALLOW_PLAINTEXT_UPLOAD):
        return config
    raise cv.Invalid(
        f"'{CONF_PASSWORD}' cannot be combined with '{CONF_ENCRYPTION}'; the "
        f"encryption key already authenticates the uploader, remove '{CONF_PASSWORD}' "
        f"(or set '{CONF_ALLOW_PLAINTEXT_UPLOAD}: true' for the one install that "
        f"migrates a device still asking for it)"
    )


# Platforms with an OTA flash backend (ota_backend_factory.h)
_SUPPORTED_PLATFORMS = [
    PLATFORM_ESP8266,
    PLATFORM_ESP32,
    PLATFORM_RP2,
    PLATFORM_BK72XX,
    PLATFORM_LN882X,
    PLATFORM_RTL87XX,
    PLATFORM_HOST,
]


def _validate_platform(config: ConfigType) -> ConfigType:
    if CORE.target_platform in _SUPPORTED_PLATFORMS:
        return config
    hint = (
        f"; use '{CONF_PLATFORM}: zephyr_mcumgr' for OTA updates on nRF52"
        if CORE.is_nrf52
        else ""
    )
    raise cv.Invalid(
        f"'{CONF_PLATFORM}: {DOMAIN}' is not supported on {CORE.target_platform}{hint}"
    )


def _consume_ota_sockets(config: ConfigType) -> ConfigType:
    """Register socket needs for OTA component."""
    from esphome.components import socket

    # OTA needs 1 listening socket. The active transfer connection during an update
    # uses a TCP PCB from the general pool, covered by MIN_TCP_SOCKETS headroom.
    socket.consume_sockets(1, "ota", socket.SocketType.TCP_LISTEN)(config)
    return config


CONFIG_SCHEMA = cv.All(
    _validate_platform,
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ESPHomeOTAComponent),
            cv.Optional(CONF_VERSION, default=2): cv.one_of(1, 2, int=True),
            cv.SplitDefault(CONF_PORT, **DEFAULT_OTA_PORTS): cv.port,
            cv.Optional(CONF_ALLOW_PARTITION_ACCESS, default=False): cv.boolean,
            cv.Optional(CONF_ALLOW_DELTA): cv.boolean,
            cv.Optional(CONF_DELTA_BASE): cv.string,
            cv.Optional(CONF_PASSWORD): cv.sensitive(),
            cv.Optional(CONF_ENCRYPTION): _encryption_schema,
            cv.Optional(CONF_NUM_ATTEMPTS): cv.invalid(
                f"'{CONF_SAFE_MODE}' (and its related configuration variables) has moved from 'ota' to its own component. See https://esphome.io/components/safe_mode"
            ),
            cv.Optional(CONF_REBOOT_TIMEOUT): cv.invalid(
                f"'{CONF_SAFE_MODE}' (and its related configuration variables) has moved from 'ota' to its own component. See https://esphome.io/components/safe_mode"
            ),
            cv.Optional(CONF_SAFE_MODE): cv.invalid(
                f"'{CONF_SAFE_MODE}' (and its related configuration variables) has moved from 'ota' to its own component. See https://esphome.io/components/safe_mode"
            ),
        }
    )
    .extend(BASE_OTA_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA),
    _validate_no_password_with_encryption,
    _consume_ota_sockets,
)

FINAL_VALIDATE_SCHEMA = ota_esphome_final_validate


FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        "ota_esphome_noise.cpp": "USE_OTA_ENCRYPTION",
        "ota_esphome_inflate_session.cpp": "USE_OTA_DEFLATE",
        "ota_esphome_inflate.c": "USE_OTA_DEFLATE",
    }
)


def unprotected_ota_configured() -> bool:
    """True when an esphome OTA accepts firmware with neither a password nor an encryption key."""
    if api.encryption_configured():
        return False  # the api key also guards OTA uploads
    return any(
        conf.get(CONF_PLATFORM) == DOMAIN
        and CONF_PASSWORD not in conf
        and CONF_ENCRYPTION not in conf
        for conf in CORE.config.get(OTA_DOMAIN) or []
    )


def enable_deflate() -> None:
    """Compile the on-the-fly inflater for compressed uploads."""
    cg.add_define("USE_OTA_DEFLATE")


@coroutine_with_priority(CoroPriority.OTA_UPDATES)
async def to_code(config: ConfigType) -> None:
    var = cg.new_Pvariable(config[CONF_ID])
    cg.add(var.set_port(config[CONF_PORT]))

    # Compile the auth path whenever `password:` is present in YAML, even if empty.
    # An empty password opts in to the auth code path so set_auth_password() can be
    # called at runtime (e.g. to rotate the password from a lambda). When `password:`
    # is omitted entirely, the auth path is excluded to save flash on small devices.
    # A password is never built in next to encryption: validation only lets
    # the two coexist for the migration install, where the password answers
    # the running firmware and the build is authenticated by the key
    if CONF_PASSWORD in config and CONF_ENCRYPTION not in config:
        cg.add_define("USE_OTA_PASSWORD")
        if config[CONF_PASSWORD]:
            cg.add(var.set_auth_password(config[CONF_PASSWORD]))
    cg.add_define("USE_OTA_VERSION", config[CONF_VERSION])

    if config.get(CONF_ALLOW_PARTITION_ACCESS):
        cg.add_define("USE_OTA_PARTITIONS")
        # Before App.setup(), so other tasks only read the cache
        cg.add(ota_ns.prime_running_app_position())

    if config.get(CONF_ALLOW_DELTA):
        from esphome.components import esp32

        cg.add_define("USE_OTA_DELTA")
        esp32.add_idf_component(name="espressif/esp_delta_ota", ref="1.1.4")

    # ESP8266 and RP2040 inflate gzip at reboot; the rest inflate on the fly
    if not (CORE.is_esp8266 or CORE.is_rp2):
        enable_deflate()

    # One key per device: an api encryption block supplies it (static or
    # runtime) and offers; the ota block only adds the requirement
    api_conf = CORE.config.get(CONF_API) or {}
    if key := static_encryption_key(config) or static_encryption_key(api_conf):
        # Build time key: the ota keeps its own pointer so safe mode, which
        # has no api server, still has it
        cg.add_define("USE_OTA_ENCRYPTION")
        cg.add(var.set_noise_psk(new_psk_progmem(key)))
    elif CONF_ENCRYPTION in api_conf:
        # Runtime key: found in the api server, or in preferences in safe mode
        cg.add_define("USE_OTA_ENCRYPTION")
        cg.add_define("USE_OTA_ENCRYPTION_PROVISIONED")
    if CONF_ENCRYPTION in config:
        cg.add_define("USE_OTA_ENCRYPTION_REQUIRED")

    # Build flag so lwip_fast_select.c (a .c file that can't include defines.h) sees it.
    cg.add_build_flag("-DUSE_OTA_PLATFORM_ESPHOME")

    await cg.register_component(var, config)
    await ota_to_code(var, config)
