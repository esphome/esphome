"""Model source resolution and download for the tflite_model_source component.

Handles local file, git shorthand (github://, gitlab://, codeberg://), and
http(s):// URL model sources, including external-file caching and JSON
manifest downloads, and files the device reads from a mounted filesystem.
"""

from dataclasses import dataclass, field
import json
import logging
from pathlib import Path
import posixpath
from urllib.parse import urljoin, urlparse

import esphome.config_validation as cv
from esphome.const import (
    CONF_FILE,
    CONF_MODEL,
    CONF_PASSWORD,
    CONF_PATH,
    CONF_REF,
    CONF_REFRESH,
    CONF_TYPE,
    CONF_URL,
    CONF_USERNAME,
    TYPE_GIT,
    TYPE_LOCAL,
)
from esphome.core import CORE
from esphome.schema_extractors import SCHEMA_EXTRACT, schema_extractor
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

# Component name for external-file caching and git clones (see the DOMAIN
# attribute exported by the package __init__).
_DOMAIN = "tflite_model_source"

TYPE_HTTP = "http"
TYPE_FILESYSTEM = "filesystem"

# Local file paths, git shorthands and http(s):// URLs that point at a model
# file share this suffix; every other remote source is a JSON manifest.
MODEL_SUFFIX = ".tflite"
# A URL with one of these is the model itself: TFLite or ESP-DL
MODEL_URL_SUFFIXES = (MODEL_SUFFIX, ".espdl")

# Shorthand schemes understood by esphome.git.GitFile.from_shorthand.
GIT_SHORTHANDS = ("codeberg://", "github://", "gitlab://")


@dataclass
class _ResolvedModels:
    """Model files resolved during this run, keyed by their source."""

    paths: dict[tuple[str, ...], Path] = field(default_factory=dict)


def _resolved_paths() -> dict[tuple[str, ...], Path]:
    """Return the resolved-model cache of this run.

    Validation resolves (clones/downloads) once and code generation reuses the
    result instead of doing the work again. The cache lives in ``CORE.data`` so
    a long-running process starts each run without carrying paths from the last
    configuration.
    """
    if (data := CORE.data.get(_DOMAIN)) is None:
        data = CORE.data[_DOMAIN] = _ResolvedModels()
    return data.paths


def _cache_dir(url: str) -> Path:
    from esphome import external_files

    return external_files.compute_local_file_path(_DOMAIN, url)


def _is_model_url(url: str) -> bool:
    """Whether the URL path (ignoring any query string) points at a model file."""
    return urlparse(url).path.lower().endswith(MODEL_URL_SUFFIXES)


def _git_model_path(config: ConfigType) -> Path:
    """Clone (or update) the repository and return the model file inside it."""
    key = (TYPE_GIT, config[CONF_URL], config.get(CONF_REF, ""), config[CONF_FILE])
    resolved = _resolved_paths()
    if (path := resolved.get(key)) is not None:
        _LOGGER.debug("Reusing resolved model file %s", path)
        return path

    from esphome import git

    repo_dir, _ = git.clone_or_update(
        url=config[CONF_URL],
        ref=config.get(CONF_REF),
        refresh=config.get(CONF_REFRESH),
        domain=_DOMAIN,
        username=config.get(CONF_USERNAME),
        password=config.get(CONF_PASSWORD),
    )
    model_path = repo_dir / config[CONF_FILE]
    if not model_path.is_file():
        raise cv.Invalid(f"File does not exist in repository: {config[CONF_FILE]}")

    resolved[key] = model_path
    return model_path


def _http_model_path(url: str) -> Path:
    """Download the model (directly or from its JSON manifest) and return it."""
    key = (TYPE_HTTP, url)
    resolved = _resolved_paths()
    if (path := resolved.get(key)) is not None:
        _LOGGER.debug("Reusing downloaded model file %s", path)
        return path

    from esphome import external_files

    cache_dir = _cache_dir(url)
    if _is_model_url(url):
        model_url = url
        model_path = cache_dir / posixpath.basename(urlparse(url).path)
    else:
        manifest_path = cache_dir / "manifest.json"
        manifest_contents = external_files.download_content(url, manifest_path)
        try:
            manifest = json.loads(manifest_contents)
        except ValueError as err:
            raise cv.Invalid(
                f"{url} is neither a model file ({', '.join(MODEL_URL_SUFFIXES)}) "
                f"nor a JSON manifest: {err}"
            ) from err
        if not isinstance(manifest, dict):
            raise cv.Invalid(f"Manifest at {url} must be a JSON object")
        manifest_model = manifest.get(CONF_MODEL)
        if not isinstance(manifest_model, str) or not manifest_model:
            raise cv.Invalid(f"Manifest at {url} does not specify a model file")
        model_url = urljoin(url, manifest_model)
        model_path = cache_dir / posixpath.basename(urlparse(model_url).path)

    external_files.download_content(model_url, model_path)

    resolved[key] = model_path
    return model_path


def _validate_git_shorthand(value: str) -> ConfigType:
    from esphome import git

    try:
        git_file = git.GitFile.from_shorthand(value)
    except ValueError as err:
        # Without this the bare ValueError reaches the user as "not a valid
        # value", which does not say what the shorthand should look like.
        raise cv.Invalid(
            f"Invalid git model shorthand '{value}': {err}\n"
            "Use github://<owner>/<repo>/<path-to-model>.tflite (gitlab:// and "
            "codeberg:// work the same way)"
        ) from err
    conf = {
        CONF_TYPE: TYPE_GIT,
        CONF_URL: git_file.git_url,
        CONF_FILE: git_file.filename,
    }
    if git_file.ref:
        conf[CONF_REF] = git_file.ref
    try:
        return MODEL_SOURCE_MAPPING_SCHEMA(conf)
    except cv.Invalid as err:
        raise cv.Invalid(f"Could not resolve git model '{value}': {err}") from err


def _validate_source_shorthand(value: object) -> ConfigType:
    if not isinstance(value, str):
        raise cv.Invalid("Model source must be a string or a mapping")

    # Scheme prefixes are checked before the .tflite suffix so that a
    # github://owner/repo/models/digit.tflite shorthand is cloned instead of
    # being treated as a local path.
    if value.startswith(GIT_SHORTHANDS):
        return _validate_git_shorthand(value)
    if value.startswith(("http://", "https://")):
        return MODEL_SOURCE_MAPPING_SCHEMA({CONF_TYPE: TYPE_HTTP, CONF_URL: value})
    try:
        return MODEL_SOURCE_MAPPING_SCHEMA({CONF_TYPE: TYPE_LOCAL, CONF_PATH: value})
    except cv.Invalid as err:
        raise cv.Invalid(
            f"Cannot use '{value}' as a local model file: {err}\n"
            f"Use a local {MODEL_SUFFIX} path, a github://<owner>/<repo>/<path> "
            "shorthand or an http(s):// URL"
        ) from err


def _process_git_source(config: ConfigType) -> ConfigType:
    _git_model_path(config)
    return config


GIT_SCHEMA = cv.All(
    cv.GIT_SCHEMA.extend(
        {
            cv.Required(CONF_FILE): cv.string,
            cv.Optional(CONF_REFRESH, default="1d"): cv.All(
                cv.string, cv.source_refresh
            ),
        }
    ),
    _process_git_source,
)


def _process_http_source(config: ConfigType) -> ConfigType:
    _http_model_path(config[CONF_URL])
    return config


HTTP_SCHEMA = cv.All({cv.Required(CONF_URL): cv.url}, _process_http_source)


LOCAL_SCHEMA = cv.Schema({cv.Required(CONF_PATH): cv.All(cv.file_, cv.string)})


def _validate_device_path(value: object) -> str:
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/"):
        raise cv.Invalid(
            f"'{value}' is not the absolute path of a file on the device, "
            f"such as /sdcard/models/digit{MODEL_SUFFIX}"
        )
    return value


# path: where the device reads the model. file: the same model on the build machine,
# which gives the build its size, checksum and operators.
FILESYSTEM_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_PATH): _validate_device_path,
        cv.Required(CONF_FILE): cv.All(cv.file_, cv.string),
    }
)


MODEL_SOURCE_MAPPING_SCHEMA = cv.typed_schema(
    {
        TYPE_GIT: GIT_SCHEMA,
        TYPE_LOCAL: LOCAL_SCHEMA,
        TYPE_HTTP: HTTP_SCHEMA,
        TYPE_FILESYSTEM: FILESYSTEM_SCHEMA,
    }
)


@schema_extractor("schema")
def validate_model_source(value: ConfigType | str) -> ConfigType:
    """Validate a model source shorthand string or typed mapping."""
    if value is SCHEMA_EXTRACT:
        # The dumper cannot call the shorthand validator, so expose the mapping
        # shape behind it and keep its keys in the generated language schema.
        return MODEL_SOURCE_MAPPING_SCHEMA
    if isinstance(value, dict):
        return MODEL_SOURCE_MAPPING_SCHEMA(value)
    return _validate_source_shorthand(value)


MODEL_SOURCE_SCHEMA = validate_model_source


def resolve_model_source(entry_config: ConfigType) -> tuple[Path, bytes]:
    """Return the resolved ``(path, bytes)`` of the configured model."""
    model_spec = entry_config[CONF_MODEL]
    source_type = model_spec[CONF_TYPE]
    if source_type == TYPE_LOCAL:
        return _read_model_file(CORE.relative_config_path(model_spec[CONF_PATH]))
    if source_type == TYPE_GIT:
        return _read_model_file(_git_model_path(model_spec))
    if source_type == TYPE_HTTP:
        return _read_model_file(_http_model_path(model_spec[CONF_URL]))
    if source_type == TYPE_FILESYSTEM:
        return _read_model_file(CORE.relative_config_path(model_spec[CONF_FILE]))
    raise cv.Invalid(f"Unknown model source type: {source_type}")


def device_model_path(entry_config: ConfigType) -> str | None:
    """Where the device reads the model, ``None`` for a model built into the firmware."""
    model_spec = entry_config[CONF_MODEL]
    if model_spec[CONF_TYPE] != TYPE_FILESYSTEM:
        return None
    return model_spec[CONF_PATH]


def resolve_model_manifest(entry_config: ConfigType) -> dict | None:
    """Return the JSON manifest the model was named by, ``None`` for a model file.

    Only an ``http(s)://`` source can name a manifest.
    """
    model_spec = entry_config[CONF_MODEL]
    if model_spec[CONF_TYPE] != TYPE_HTTP or _is_model_url(model_spec[CONF_URL]):
        return None
    # Downloads and checks the manifest, unless this run already did.
    _http_model_path(model_spec[CONF_URL])
    manifest_path = _cache_dir(model_spec[CONF_URL]) / "manifest.json"
    return json.loads(manifest_path.read_bytes())


def _read_model_file(model_path: str | Path) -> tuple[Path, bytes]:
    model_path = Path(model_path)
    try:
        model_data = model_path.read_bytes()
    except OSError as err:
        raise cv.Invalid(f"Could not read model file {model_path}: {err}") from err
    return model_path, model_data
