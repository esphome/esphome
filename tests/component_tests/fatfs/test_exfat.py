"""Tests for the exfat option of the fatfs filesystem platform."""

import asyncio
from collections.abc import Callable
import os
from pathlib import Path
import shutil
import subprocess
from unittest.mock import patch

import pytest

from esphome.components import fatfs
from esphome.components.esp32 import (
    KEY_COMPONENTS,
    KEY_ESP32,
    KEY_EXTRA_BUILD_FILES,
    KEY_PATH,
    KEY_SDKCONFIG_OPTIONS,
)
from esphome.components.fatfs.filesystem import (
    CONF_EXFAT,
    _check_long_file_names,
    _validate_exfat,
)
from esphome.config import read_config
import esphome.config_validation as cv
from esphome.const import Toolchain
from esphome.core import CORE, EsphomeError

EXFAT_CMAKE = Path(fatfs.__file__).parent / "exfat.cmake"

FFCONF = """#define FF_USE_TRIM\t\t1
#define FF_LBA64\t\t0
#define FF_MIN_GPT\t\t0x10000000
#define FF_FS_EXFAT\t\t0
/* FF_FS_EXFAT == 0; */
"""
FFCONF_EXFAT = """#define FF_USE_TRIM\t\t1
#define FF_LBA64\t\t1
#define FF_MIN_GPT\t\t0x100000000
#define FF_FS_EXFAT\t\t1
/* FF_FS_EXFAT == 0; */
"""
DISKIO = """return s_impls[pdrv]->read(pdrv, buff, sector, count);
return s_impls[pdrv]->write(pdrv, buff, sector, count);
return s_impls[pdrv]->ioctl(pdrv, cmd, buff);
"""
DISKIO_EXFAT = """return sector > 0x100000000ULL - count ? RES_PARERR : s_impls[pdrv]->read(pdrv, buff, sector, count);
return sector > 0x100000000ULL - count ? RES_PARERR : s_impls[pdrv]->write(pdrv, buff, sector, count);
return (cmd == GET_SECTOR_COUNT ? *(LBA_t*)buff = 0 : 0), s_impls[pdrv]->ioctl(pdrv, cmd, buff);
"""
SDMMC = "*((DWORD*) buff) = capacity;\ntrim(*((DWORD*)buff), *((DWORD*)buff + 1));\n"
SDMMC_EXFAT = (
    "*((DWORD*) buff) = capacity;\ntrim(*((LBA_t*)buff), *((LBA_t*)buff + 1));\n"
)
BDL = (
    "DWORD start_sector = *((DWORD *)buff);\nDWORD end_sector = *((DWORD *)buff + 1);\n"
)
BDL_EXFAT = (
    "DWORD start_sector = *((LBA_t *)buff);\nDWORD end_sector = *((LBA_t *)buff + 1);\n"
)
# What ESP-IDF does with the CMakeLists.txt of a component when it collects the requirements
RUN = """set(CMAKE_BUILD_EARLY_EXPANSION 1)
macro(idf_component_register)
  file(WRITE "${CMAKE_CURRENT_LIST_DIR}/registered" "${ARGN}")
  return()
endmacro()
include("${CMAKE_CURRENT_LIST_DIR}/fatfs/CMakeLists.txt")
"""

needs_cmake = pytest.mark.skipif(not shutil.which("cmake"), reason="needs cmake")


@pytest.fixture
def source(tmp_path: Path) -> Path:
    source = tmp_path / "idf" / "components" / "fatfs"
    for name, content in {
        "CMakeLists.txt": "idf_component_register(SRCS src/ff.c)\n",
        "Kconfig": "",
        "diskio/diskio.c": DISKIO,
        "diskio/diskio_bdl.c": BDL,
        "diskio/diskio_sdmmc.c": SDMMC,
        "port/freertos/ffsystem.c": "system",
        "src/ff.c": "fatfs",
        "src/ff.h": "header",
        "src/ffconf.h": FFCONF,
        "test_apps/main.c": "",
        "vfs/vfs_fat.c": "vfs",
    }.items():
        path = source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8", newline="\n")
    return source


def _run_cmake(tmp_path: Path) -> subprocess.CompletedProcess[str]:
    dest = tmp_path / "exfat" / "fatfs"
    dest.mkdir(parents=True, exist_ok=True)
    shutil.copy(EXFAT_CMAKE, dest / "CMakeLists.txt")
    script = tmp_path / "exfat" / "run.cmake"
    script.write_text(RUN, encoding="utf-8")
    return subprocess.run(
        ["cmake", "-P", str(script)],
        env={**os.environ, "IDF_PATH": str(tmp_path / "idf")},
        capture_output=True,
        text=True,
        check=False,
    )


@needs_cmake
def test_cmake_builds_a_changed_copy(source: Path, tmp_path: Path) -> None:
    result = _run_cmake(tmp_path)
    assert result.returncode == 0, result.stderr
    assert result.stderr == ""
    dest = tmp_path / "exfat" / "fatfs"
    for name, content in {
        "src/ffconf.h": FFCONF_EXFAT,
        "diskio/diskio.c": DISKIO_EXFAT,
        "diskio/diskio_bdl.c": BDL_EXFAT,
        "diskio/diskio_sdmmc.c": SDMMC_EXFAT,
    }.items():
        assert (dest / name).read_text(encoding="utf-8") == content
    for name in ("src/ff.c", "port/freertos/ffsystem.c", "vfs/vfs_fat.c"):
        assert (dest / name).read_text(encoding="utf-8") == (source / name).read_text(
            encoding="utf-8"
        )
    assert not (dest / "test_apps").exists()
    registered = (dest / "registered").read_text(encoding="utf-8")
    assert registered == f"KCONFIG;{(source / 'Kconfig').as_posix()};SRCS;src/ff.c"
    # The original stays as it was
    assert (source / "src" / "ffconf.h").read_text(encoding="utf-8") == FFCONF


@needs_cmake
def test_cmake_follows_the_source(source: Path, tmp_path: Path) -> None:
    """A changed ESP-IDF is picked up, and unchanged files are not written again."""
    _run_cmake(tmp_path)
    dest = tmp_path / "exfat" / "fatfs" / "src"
    os.utime(dest / "ffconf.h", (0, 0))
    os.utime(dest / "ff.c", (0, 0))
    (source / "src" / "ff.h").write_text("new header", encoding="utf-8")
    assert _run_cmake(tmp_path).returncode == 0
    assert (dest / "ff.h").read_text(encoding="utf-8") == "new header"
    assert (dest / "ffconf.h").stat().st_mtime == 0
    assert (dest / "ff.c").stat().st_mtime == 0


@needs_cmake
@pytest.mark.parametrize(
    ("name", "line"),
    [
        ("src/ffconf.h", "FF_FS_EXFAT\t\t0"),
        ("src/ffconf.h", "FF_LBA64\t\t0"),
        ("src/ffconf.h", "FF_MIN_GPT\t\t0x10000000"),
        ("diskio/diskio.c", "->read"),
        ("diskio/diskio.c", "->write"),
        ("diskio/diskio.c", "->ioctl"),
        ("diskio/diskio_bdl.c", "_sector = *((DWORD"),
        ("diskio/diskio_sdmmc.c", "(DWORD*)buff"),
    ],
)
def test_cmake_stops_when_a_line_is_missing(
    source: Path, tmp_path: Path, name: str, line: str
) -> None:
    path = source / name
    text = path.read_text(encoding="utf-8")
    assert line in text
    path.write_text(text.replace(line, "other"), encoding="utf-8")
    result = _run_cmake(tmp_path)
    assert result.returncode != 0
    assert "Cannot turn on exFAT" in result.stderr


@needs_cmake
def test_cmake_without_the_block_device_driver(source: Path, tmp_path: Path) -> None:
    """Older versions of ESP-IDF do not have this file."""
    (source / "diskio" / "diskio_bdl.c").unlink()
    result = _run_cmake(tmp_path)
    assert result.returncode == 0, result.stderr


def test_code_generation_does_not_need_esp_idf(
    generate_main: Callable[[str], str],
) -> None:
    """ESP-IDF is installed at build time, so the code generation only names the files."""
    with patch("esphome.espidf.toolchain._get_idf_path", side_effect=AssertionError):
        generate_main("tests/component_tests/fatfs/exfat.yaml")

    dest = CORE.relative_build_path("exfat", "fatfs")
    assert not dest.exists()
    data = CORE.data[KEY_ESP32]
    assert data[KEY_COMPONENTS]["fatfs"][KEY_PATH] == str(dest)
    files = data[KEY_EXTRA_BUILD_FILES]
    assert files["exfat/fatfs/CMakeLists.txt"][KEY_PATH] == EXFAT_CMAKE
    assert data[KEY_SDKCONFIG_OPTIONS]["CONFIG_FATFS_USE_LABEL"] is True


@pytest.mark.parametrize("exfat", [True, False])
def test_exfat_needs_the_esp_idf_toolchain(exfat: bool) -> None:
    CORE.toolchain = Toolchain.PLATFORMIO
    config = {CONF_EXFAT: exfat}
    if not exfat:
        assert _validate_exfat(config) == config
        return
    with pytest.raises(cv.Invalid, match="toolchain: esp-idf") as err:
        _validate_exfat(config)
    assert err.value.path == [CONF_EXFAT]


def test_exfat_passes_with_the_esp_idf_toolchain() -> None:
    CORE.toolchain = Toolchain.ESP_IDF
    _validate_exfat({CONF_EXFAT: True})


def test_exfat_needs_long_file_names() -> None:
    CORE.data[KEY_ESP32] = {KEY_SDKCONFIG_OPTIONS: {"CONFIG_FATFS_LFN_NONE": True}}
    with pytest.raises(EsphomeError, match="needs long file names"):
        asyncio.run(_check_long_file_names())


@pytest.mark.parametrize("exfat", [True, False])
def test_exfat_is_set_per_filesystem(
    generate_main: Callable[[str], str], tmp_path: Path, exfat: bool
) -> None:
    """format() must not make exFAT on a filesystem that does not ask for it."""
    config = Path("tests/component_tests/fatfs/exfat.yaml").read_text(encoding="utf-8")
    path = tmp_path / "exfat.yaml"
    path.write_text(
        config.replace("exfat: true", f"exfat: {str(exfat).lower()}"), encoding="utf-8"
    )
    assert ("->set_exfat(true)" in generate_main(path)) is exfat


@pytest.mark.parametrize("exfat", [True, False])
def test_exfat_refuses_another_fatfs_component(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], exfat: bool
) -> None:
    """It would replace the changed copy, and leave exFAT off without a message."""
    config = Path("tests/component_tests/fatfs/exfat.yaml").read_text(encoding="utf-8")
    components = "    components:\n      - name: fatfs\n        path: my_fatfs\n"
    CORE.config_path = tmp_path / "exfat.yaml"
    CORE.config_path.write_text(
        config.replace("\nstorage:", f"{components}\nstorage:").replace(
            "exfat: true", f"exfat: {str(exfat).lower()}"
        ),
        encoding="utf-8",
    )
    (tmp_path / "my_fatfs").mkdir()
    assert (read_config({}) is None) is exfat
    output = capsys.readouterr().out
    assert ("exFAT needs the 'fatfs' component of ESP-IDF" in output) is exfat
