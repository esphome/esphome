"""Delta app uploads over the esphome OTA platform, imported only with ``allow_delta: true``."""

from __future__ import annotations

from collections.abc import Callable
import contextlib
import logging
from pathlib import Path
import tempfile

from esphome import espota2
from esphome.core import CORE, EsphomeError
from esphome.helpers import copy_file_if_changed
from esphome.storage_json import storage_path
from esphome.types import ConfigType

_LOGGER = logging.getLogger(__name__)

Upload = Callable[[Path, int], tuple[int, str | None]]


def upload_app(
    upload: Upload,
    binary: Path,
    ota_type: int,
    ota_conf: ConfigType,
    delta_from: str | None,
) -> tuple[int, str | None]:
    """Send a patch against the image the device runs, else the full image; keep it after a success."""
    if ota_type != espota2.OTA_TYPE_UPDATE_APP:
        return upload(binary, ota_type)

    base = Path(delta_from) if delta_from else _base_path(ota_conf)
    result = None
    if delta_from or base.is_file():
        result = _upload_delta(upload, base, binary, explicit=bool(delta_from))
    if result is None:
        result = upload(binary, espota2.OTA_TYPE_UPDATE_APP)
    if result[0] == 0:
        keep_base(binary, ota_conf)
    return result


def keep_base(binary: Path, ota_conf: ConfigType) -> None:
    """Keep the image the device now runs as the next patch base; a failure only warns."""
    base_store = _base_path(ota_conf)
    try:
        copy_file_if_changed(binary, base_store)
    except (OSError, EsphomeError) as err:
        _LOGGER.warning(
            "Could not keep %s as the base of the next delta patch: %s", base_store, err
        )


def _base_path(ota_conf: ConfigType) -> Path:
    """Where the last installed app image is kept, as the base of the next delta patch."""
    if path := ota_conf.get(espota2.CONF_DELTA_BASE):
        return CORE.relative_config_path(path)
    # Not in the build folder, which a clean build deletes
    return storage_path().with_suffix(".last-installed.ota.bin")


def _upload_delta(
    upload: Upload,
    base: Path,
    binary: Path,
    explicit: bool,
) -> tuple[int, str | None] | None:
    """Send a patch from base to binary; None means send the full image instead.

    Failures are errors with --delta-from; a patch from the saved base falls back to the full image.
    """
    from esphome.delta_patch import make_patch

    with contextlib.ExitStack() as stack:
        try:
            patch = make_patch(base, binary)
            tmp_dir = stack.enter_context(tempfile.TemporaryDirectory())
            patch_path = Path(tmp_dir) / "firmware.delta.bin"
            patch_path.write_bytes(patch)
        except (EsphomeError, ImportError, MemoryError, OSError) as err:
            if explicit:
                if isinstance(err, EsphomeError):
                    raise
                # The CLI reports only EsphomeError without a traceback
                raise EsphomeError(
                    f"Could not make the delta patch ({type(err).__name__}): {err}"
                ) from err
            _LOGGER.warning("No delta patch (%s); uploading the full image", err)
            return None
        _LOGGER.info(
            "Delta patch: %s bytes for a %s-byte image",
            len(patch),
            binary.stat().st_size,
        )
        try:
            return upload(patch_path, espota2.OTA_TYPE_UPDATE_APP_DELTA)
        except espota2.OTADeltaRefused as err:
            if explicit:
                _LOGGER.error(err)
                return 1, None
            _LOGGER.warning("%s Uploading the full image.", err)
            return None
