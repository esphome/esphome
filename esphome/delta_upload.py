"""Delta app uploads over the esphome OTA platform (``allow_delta: true``).

Imported only when a delta upload is possible, so plain uploads load none of it.
"""

from __future__ import annotations

from collections.abc import Callable
import logging
from pathlib import Path
import tempfile

from esphome import espota2
from esphome.core import CORE, EsphomeError
from esphome.helpers import copy_file_if_changed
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
    """Send a patch against the image the device runs, or the full image when none can be used.

    A successful upload keeps the image as the base of the next patch.
    """
    if delta_from:
        if ota_type != espota2.OTA_TYPE_UPDATE_APP:
            raise EsphomeError("--delta-from is for app updates only")
        if not ota_conf.get("allow_delta"):
            raise EsphomeError(
                "--delta-from needs 'allow_delta: true' on the esphome OTA platform"
            )
    if ota_type != espota2.OTA_TYPE_UPDATE_APP:
        return upload(binary, ota_type)

    base_store = _base_path(ota_conf)
    base = Path(delta_from) if delta_from else base_store
    result = None
    if delta_from or base.is_file():
        result = _upload_delta(upload, base, binary, explicit=bool(delta_from))
    if result is None:
        result = upload(binary, espota2.OTA_TYPE_UPDATE_APP)
    if result[0] == 0:
        _keep_base(binary, base_store)
    return result


def keep_base(binary: Path, ota_conf: ConfigType) -> None:
    """Keep an image installed another way (web_server) as the base of the next patch."""
    _keep_base(binary, _base_path(ota_conf))


def _keep_base(binary: Path, base_store: Path) -> None:
    """Keep the image the device now runs; a failure here never fails the finished upload."""
    try:
        copy_file_if_changed(binary, base_store)
    except (OSError, EsphomeError) as err:
        _LOGGER.warning(
            "Could not keep %s as the base of the next delta patch: %s", base_store, err
        )


def _base_path(ota_conf: ConfigType) -> Path:
    """Where the last installed app image is kept, as the base of the next delta patch."""
    if path := ota_conf.get("delta_base"):
        return CORE.relative_config_path(path)
    # Beside the device's storage JSON, not in the build folder: a clean build
    # (framework change, removed integration) deletes that and the base with it.
    return CORE.data_dir / "storage" / f"{CORE.config_filename}.last-installed.ota.bin"


def _upload_delta(
    upload: Upload,
    base: Path,
    binary: Path,
    explicit: bool,
) -> tuple[int, str | None] | None:
    """Send a patch from base to binary. None means: send the full image instead.

    A patch the user asked for (--delta-from) fails loudly; one made from the saved base falls back to the full image
    when it cannot be made or the device refuses it.
    """
    from esphome.delta_patch import make_patch

    with tempfile.TemporaryDirectory() as tmp_dir:
        patch_path = Path(tmp_dir) / "firmware.delta.bin"
        try:
            patch = make_patch(base, binary)
            patch_path.write_bytes(patch)
        except (EsphomeError, ImportError, MemoryError, OSError) as err:
            if explicit:
                raise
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
