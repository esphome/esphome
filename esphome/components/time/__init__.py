from collections.abc import Callable
import errno
from importlib import resources
import logging
from typing import Any, NamedTuple

import tzlocal

from esphome import automation
import esphome.codegen as cg
from esphome.components.zephyr import zephyr_add_prj_conf
from esphome.config_helpers import filter_source_files_from_defines
import esphome.config_validation as cv
from esphome.const import (
    CONF_AT,
    CONF_CRON,
    CONF_DAYS_OF_MONTH,
    CONF_DAYS_OF_WEEK,
    CONF_HOUR,
    CONF_HOURS,
    CONF_MINUTE,
    CONF_MINUTES,
    CONF_MONTHS,
    CONF_ON_TIME,
    CONF_ON_TIME_SYNC,
    CONF_SECOND,
    CONF_SECONDS,
    CONF_TIMEZONE,
    PLATFORM_BK72XX,
    PLATFORM_ESP32,
    PLATFORM_ESP8266,
    PLATFORM_HOST,
    PLATFORM_LN882X,
    PLATFORM_RP2040,
    PLATFORM_RTL87XX,
)
from esphome.core import CORE, CoroPriority, EsphomeError, coroutine_with_priority
from esphome.helpers import cpp_string_escape
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@esphome/core"]
IS_PLATFORM_COMPONENT = True
DOMAIN = "time"

time_ns = cg.esphome_ns.namespace("time")
RealTimeClock = time_ns.class_("RealTimeClock", cg.PollingComponent)
_request_on_time_slot = cg.slot_counter("TIME_ON_TIME_COUNT")

# C++ types for pre-parsed timezone struct generation
DSTRuleType_cpp = time_ns.enum("DSTRuleType", is_class=True)
DSTRule_cpp = time_ns.struct("DSTRule")
ParsedTimezone_cpp = time_ns.struct("ParsedTimezone")


def _load_tzdata(iana_key: str) -> bytes | None:
    # From https://tzdata.readthedocs.io/en/latest/#examples
    if not iana_key:
        return None
    try:
        package_loc, resource = iana_key.rsplit("/", 1)
    except ValueError:
        # Handle top-level timezone entries like "UTC", "GMT"
        package = "tzdata.zoneinfo"
        resource = iana_key
    else:
        package = "tzdata.zoneinfo." + package_loc.replace("/", ".")

    try:
        return (resources.files(package) / resource).read_bytes()
    except (FileNotFoundError, ModuleNotFoundError, IsADirectoryError):
        return None
    except OSError as e:
        # Windows raises EINVAL for paths with NTFS-illegal chars (e.g. '<'/'>'
        # in POSIX TZ strings like "<+08>-8" that validate_tz feeds back here).
        if e.errno == errno.EINVAL:
            return None
        raise


def _extract_tz_string(tzfile: bytes) -> str:
    try:
        return tzfile.split(b"\n")[-2].decode()
    except (IndexError, UnicodeDecodeError):
        _LOGGER.error("Could not determine TZ string. Please report this issue.")
        _LOGGER.exception("tzfile contents: %s", tzfile)
        raise


def detect_tz() -> str | None:
    if CORE.target_platform not in {
        PLATFORM_ESP8266,
        PLATFORM_ESP32,
        PLATFORM_RP2040,
        PLATFORM_BK72XX,
        PLATFORM_RTL87XX,
        PLATFORM_LN882X,
        PLATFORM_HOST,
    }:
        return None
    # Avoids duplicate logger messages when multiple time components are configured
    data = CORE.data.setdefault(DOMAIN, {})
    if cached := data.get(CONF_TIMEZONE):
        return cached
    if (iana_key := tzlocal.get_localzone_name()) is None or (
        tzfile := _load_tzdata(iana_key)
    ) is None:
        raise EsphomeError(
            "Could not automatically determine timezone, please set timezone manually."
        )
    ret = _extract_tz_string(tzfile)
    _LOGGER.info("Detected timezone '%s'", iana_key)
    _LOGGER.debug(" -> TZ string %s", ret)
    data[CONF_TIMEZONE] = ret
    return ret


def _parse_cron_int(
    value: str, special_mapping: dict[str, int] | None, message: str
) -> int:
    special_mapping = special_mapping or {}
    if isinstance(value, str) and value in special_mapping:
        return special_mapping[value]
    try:
        return int(value)
    except ValueError:
        raise cv.Invalid(message.format(value)) from None


# Second 60 exists only for a leap second
LEAP_SECOND = 60


def _parse_cron_range(
    part: str, min_value: int, max_value: int, special_mapping: dict[str, int] | None
) -> list[int]:
    """Return the values of a range like 1-5 in order; 22-2 wraps around."""
    data = part.split("-")
    if len(data) > 2:
        raise cv.Invalid(
            f"Can't have more than two '-' in range time expression '{part}'"
        )
    begin, end = data
    begin_n = _parse_cron_int(
        begin, special_mapping, "Number for time range must be integer, got {}"
    )
    end_n = _parse_cron_int(
        end, special_mapping, "Number for time range must be integer, got {}"
    )
    for n in (begin_n, end_n):
        if not min_value <= n <= max_value:
            raise cv.Invalid(
                f"Range '{part}': {n} is out of range (min={min_value} max={max_value})"
            )
    if end_n < begin_n:
        return [*range(begin_n, max_value + 1), *range(min_value, end_n + 1)]
    return list(range(begin_n, end_n + 1))


def _parse_cron_part(
    part: str, min_value: int, max_value: int, special_mapping: dict[str, int] | None
) -> set[int]:
    if part in ("*", "?"):
        return set(range(min_value, max_value + 1))
    if "/" in part:
        data = part.split("/")
        if len(data) > 2:
            raise cv.Invalid(
                f"Can't have more than two '/' in one time expression, got {part}"
            )
        offset, repeat = data
        if "-" in offset:
            # A range with a step, like 0-30/5
            values = _parse_cron_range(offset, min_value, max_value, special_mapping)
            if values[0] > values[-1] and LEAP_SECOND in values:
                # The leap second is not counted, so 50-10/5 and 60-10/5 give 0, 5 and 10
                values.remove(LEAP_SECOND)
        else:
            offset_n = min_value
            if offset and offset not in ("*", "?"):
                offset_n = _parse_cron_int(
                    offset,
                    special_mapping,
                    "Offset for '/' time expression must be an integer, got {}",
                )
            if not min_value <= offset_n <= max_value:
                raise cv.Invalid(
                    f"Step '{part}': offset {offset_n} is out of range (min={min_value} max={max_value})"
                )
            values = range(offset_n, max_value + 1)

        repeat_n = _parse_cron_int(
            repeat, None, "Repeat for '/' time expression must be an integer, got {}"
        )
        if repeat_n < 1:
            raise cv.Invalid(
                f"Step '{part}': repeat must be at least 1, got {repeat_n}"
            )
        return set(values[::repeat_n])
    if "-" in part:
        return set(_parse_cron_range(part, min_value, max_value, special_mapping))

    return {
        _parse_cron_int(
            part,
            special_mapping,
            "Number for time expression must be an integer, got {}",
        )
    }


def cron_expression_validator(name, min_value, max_value, special_mapping=None):
    def validator(value):
        if isinstance(value, list):
            for v in value:
                if not isinstance(v, int):
                    raise cv.Invalid(
                        f"Expected integer for {v} '{name}', got {type(v)}"
                    )
                if v < min_value or v > max_value:
                    raise cv.Invalid(
                        f"{name} {v} is out of range (min={min_value} max={max_value})."
                    )
            # YAML true/false pass as 1/0
            return sorted({int(v) for v in value})
        value = cv.string(value)
        values = set()
        for part in value.split(","):
            values |= _parse_cron_part(part, min_value, max_value, special_mapping)
        return validator(list(values))

    return validator


class CronField(NamedTuple):
    """An on_time schedule key, the ESPTime member it checks, its value range and value names."""

    key: str
    member: str
    low: int
    high: int
    names: dict[str, int] | None = None

    def validator(self) -> Callable[[Any], list[int]]:
        return cron_expression_validator(
            self.key.replace("_", " "), self.low, self.high, self.names
        )


SECONDS_FIELD = CronField(CONF_SECONDS, "second", 0, LEAP_SECOND)
MINUTES_FIELD = CronField(CONF_MINUTES, "minute", 0, 59)
HOURS_FIELD = CronField(CONF_HOURS, "hour", 0, 23)
DAYS_OF_MONTH_FIELD = CronField(CONF_DAYS_OF_MONTH, "day_of_month", 1, 31)
MONTHS_FIELD = CronField(
    CONF_MONTHS,
    "month",
    1,
    12,
    {
        "JAN": 1,
        "FEB": 2,
        "MAR": 3,
        "APR": 4,
        "MAY": 5,
        "JUN": 6,
        "JUL": 7,
        "AUG": 8,
        "SEP": 9,
        "OCT": 10,
        "NOV": 11,
        "DEC": 12,
    },
)
DAYS_OF_WEEK_FIELD = CronField(
    CONF_DAYS_OF_WEEK,
    "day_of_week",
    1,
    7,
    {"SUN": 1, "MON": 2, "TUE": 3, "WED": 4, "THU": 5, "FRI": 6, "SAT": 7},
)
CRON_FIELDS = (
    SECONDS_FIELD,
    MINUTES_FIELD,
    HOURS_FIELD,
    DAYS_OF_MONTH_FIELD,
    MONTHS_FIELD,
    DAYS_OF_WEEK_FIELD,
)
CRON_KEYS = [field.key for field in CRON_FIELDS]

_CRON_VALIDATORS = {field.key: field.validator() for field in CRON_FIELDS}


def validate_cron_raw(value):
    value = cv.string(value)
    value = value.split(" ")
    if len(value) != len(CRON_FIELDS):
        raise cv.Invalid(
            f"Cron expression must consist of exactly {len(CRON_FIELDS)} space-separated parts, not {len(value)}"
        )
    return {
        key: validator(part)
        for (key, validator), part in zip(_CRON_VALIDATORS.items(), value, strict=True)
    }


def validate_time_at(value):
    value = cv.time_of_day(value)
    at = {
        CONF_HOURS: [value[CONF_HOUR]],
        CONF_MINUTES: [value[CONF_MINUTE]],
        CONF_SECONDS: [value[CONF_SECOND]],
    }
    return {
        key: validator(at.get(key, "*")) for key, validator in _CRON_VALIDATORS.items()
    }


def validate_cron_keys(value):
    option = next((o for o in (CONF_CRON, CONF_AT) if o in value), None)
    if option is None:
        return cv.has_at_least_one_key(*CRON_KEYS)(value)
    for key in value:
        if key in CRON_KEYS:
            raise cv.Invalid(f"Cannot use option {key} when {option}: is specified.")
    if CONF_CRON in value and CONF_AT in value:
        raise cv.Invalid("Cannot use option at with cron!")
    parsed = value[option]
    value = {x: value[x] for x in value if x != option}
    value.update(parsed)
    return value


def cron_field_check(field: CronField, values: list[int]) -> str | None:
    """C++ check that valid ``x.<member>`` is one of the validated ``values``; None for the full range.

    An empty list never matches, one value is compared, more use a mask as wide as the field's range.
    """
    if values == list(range(field.low, field.high + 1)):
        return None
    if not values:
        return "false"
    member = f"x.{field.member}"
    if len(values) == 1:
        return f"{member} == {values[0]}"
    mask = sum(1 << value for value in values)
    suffix = "ULL" if field.high >= 32 else "U"
    return f"(({mask:#x}{suffix} >> {member}) & 1)"


def on_time_check(conf: ConfigType) -> str | None:
    checks = []
    for field in CRON_FIELDS:
        if (values := conf.get(field.key)) is None:
            continue
        if (check := cron_field_check(field, values)) is not None:
            checks.append(check)
    return " && ".join(checks) or None


def validate_tz(value: str) -> str:
    value = cv.string_strict(value)

    tzfile = _load_tzdata(value)
    if tzfile is not None:
        value = _extract_tz_string(tzfile)
        is_iana = True
    else:
        is_iana = False

    # Validate that the POSIX TZ string is parseable (skip empty strings)
    if value:
        from aioesphomeapi.posix_tz import parse_posix_tz as parse_posix_tz_python

        try:
            parse_posix_tz_python(value)
        except ValueError as e:
            if is_iana:
                raise cv.Invalid(f"Invalid POSIX timezone string '{value}': {e}") from e
            raise cv.Invalid(
                f"Invalid POSIX timezone string '{value}': {e}. "
                f"If you meant to use an IANA timezone, check the list of valid "
                f"timezones at "
                f"https://en.wikipedia.org/wiki/List_of_tz_database_time_zones"
            ) from e

    return value


TIME_SCHEMA = cv.Schema(
    {
        cv.Optional(CONF_TIMEZONE): cv.All(
            cv.only_with_framework(["arduino", "esp-idf", "host"]),
            validate_tz,
        ),
        cv.Optional(CONF_ON_TIME): automation.validate_automation(
            {
                **{
                    cv.Optional(key): validator
                    for key, validator in _CRON_VALIDATORS.items()
                },
                cv.Optional(CONF_CRON): validate_cron_raw,
                cv.Optional(CONF_AT): validate_time_at,
            },
            validate_cron_keys,
        ),
        cv.Optional(CONF_ON_TIME_SYNC): automation.validate_automation({}),
    }
).extend(
    # The 15min default suits nearly everyone, so editors show it under "advanced"
    cv.polling_component_schema("15min", visibility=cv.Visibility.ADVANCED)
)


def _emit_dst_rule_fields(prefix, rule):
    """Emit field-by-field assignments for a DSTRule to avoid rodata struct blob."""
    fields = {
        "time_seconds": rule.time_seconds,
        "day": rule.day,
        "type": getattr(DSTRuleType_cpp, rule.type.name),
        "month": rule.month,
        "week": rule.week,
        "day_of_week": rule.day_of_week,
    }
    for name, value in fields.items():
        cg.add(cg.RawExpression(f"{prefix}.{name} = {value}"))


def _emit_parsed_timezone_fields(parsed):
    """Set a scoped ParsedTimezone field by field, then call set_global_tz().

    Field assignments keep the constants as immediates in flash instead of a const
    struct in .rodata, which is RAM on ESP8266. The scope lets several time platforms
    each declare their own `tz` in one build.
    """
    cg.add(cg.RawStatement("{"))
    cg.add(cg.RawExpression("time::ParsedTimezone tz{}"))
    cg.add(cg.RawExpression(f"tz.std_offset_seconds = {parsed.std_offset_seconds}"))
    cg.add(cg.RawExpression(f"tz.dst_offset_seconds = {parsed.dst_offset_seconds}"))
    _emit_dst_rule_fields("tz.dst_start", parsed.dst_start)
    _emit_dst_rule_fields("tz.dst_end", parsed.dst_end)
    cg.add(time_ns.set_global_tz(cg.RawExpression("tz")))
    cg.add(cg.RawStatement("}"))


async def setup_time_core_(time_var, config):
    timezone = config.get(CONF_TIMEZONE)
    # an empty timezone is treated as disabling timezones completely as before
    if timezone is None:
        timezone = detect_tz()
    if timezone:
        cg.add_define("USE_TIME_TIMEZONE")

        if CORE.is_host:
            # Host platform also needs setenv("TZ")/tzset() for libc compatibility
            cg.add(cg.RawExpression(f'setenv("TZ", {cpp_string_escape(timezone)}, 1)'))
            cg.add(cg.RawExpression("tzset()"))

        # Pre-parse at codegen time, emit struct directly
        from aioesphomeapi.posix_tz import parse_posix_tz as parse_posix_tz_python

        try:
            parsed = parse_posix_tz_python(timezone)
        except ValueError as e:
            raise EsphomeError(f"Invalid timezone: {timezone}") from e
        _emit_parsed_timezone_fields(parsed)

    if on_time := config.get(CONF_ON_TIME):
        cg.add_define("USE_TIME_TRIGGERS")
        for conf in on_time:
            _request_on_time_slot(str(time_var))
            await automation.build_callback_automation(
                time_var,
                "add_on_time_callback",
                [],
                conf,
                params=[(cg.ESPTime, "x")],
                forward=[],
                when=on_time_check(conf),
            )
        cg.add(time_var.start_on_time_checks())

    for conf in config.get(CONF_ON_TIME_SYNC, []):
        await automation.build_callback_automation(
            time_var, "add_on_time_sync_callback", [], conf
        )


async def register_time(time_var, config):
    await setup_time_core_(time_var, config)


@coroutine_with_priority(CoroPriority.CORE)
async def to_code(config):
    if CORE.using_zephyr:
        zephyr_add_prj_conf("POSIX_CLOCK", True)
        # From sdk-nrf 2.8.0 newlib time() gets the clock through gettimeofday(),
        # which Zephyr only provides with XSI_SINGLE_PROCESS. Without it time()
        # always returns -1.
        if CORE.framework_version >= cv.Version(2, 8, 0):
            zephyr_add_prj_conf("POSIX_SINGLE_PROCESS", True)
            zephyr_add_prj_conf("XSI_SINGLE_PROCESS", True)
    cg.add_define("USE_TIME")
    cg.add_global(time_ns.using)


automation.register_apply_condition(
    "time.has_time",
    cv.Schema(
        {
            cv.GenerateID(): cv.use_id(RealTimeClock),
        }
    ),
    "now().is_valid()",
)


# posix_tz.cpp is fully #ifdef'd on USE_TIME_TIMEZONE, set only when a
# timezone is configured or detected.
FILTER_SOURCE_FILES = filter_source_files_from_defines(
    {
        "posix_tz.cpp": "USE_TIME_TIMEZONE",
    }
)
