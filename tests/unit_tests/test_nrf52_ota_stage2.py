"""Tests for the nRF52 stage2 OTA layout and artifact helpers."""

from pathlib import Path

import pytest

from esphome.components.nrf52 import ota_stage2
from esphome.components.nrf52.const import (
    OTA_BOOTLOADER_SIZE,
    OTA_BOOTLOADER_START,
    OTA_META_MAGIC,
    OTA_META_SIZE,
    OTA_META_START,
    OTA_SLOT0_START,
    OTA_SLOT1_START,
    OTA_SLOT_SIZE,
    OTA_STAGE2_SIZE,
    OTA_STAGE2_START,
    OTA_STORAGE_SIZE,
    OTA_STORAGE_START,
)
from esphome.core import EsphomeError


def test_no_sd_ota_layout_is_contiguous_and_page_aligned() -> None:
    """Every region except the MBR starts after the previous one and ends at 1 MB."""
    assert OTA_SLOT0_START == OTA_STAGE2_START + OTA_STAGE2_SIZE
    assert OTA_SLOT1_START == OTA_SLOT0_START + OTA_SLOT_SIZE
    assert OTA_META_START == OTA_SLOT1_START + OTA_SLOT_SIZE
    assert OTA_STORAGE_START == OTA_META_START + OTA_META_SIZE
    assert OTA_BOOTLOADER_START == OTA_STORAGE_START + OTA_STORAGE_SIZE
    assert OTA_BOOTLOADER_START + OTA_BOOTLOADER_SIZE == 0x100000
    for region in (
        OTA_STAGE2_START,
        OTA_STAGE2_SIZE,
        OTA_SLOT0_START,
        OTA_SLOT_SIZE,
        OTA_SLOT1_START,
        OTA_META_START,
        OTA_META_SIZE,
        OTA_STORAGE_START,
        OTA_STORAGE_SIZE,
        OTA_BOOTLOADER_START,
        OTA_BOOTLOADER_SIZE,
    ):
        assert region % 0x1000 == 0


def test_partition_overlay_points_app_at_slot0() -> None:
    overlay = ota_stage2.partition_overlay()
    assert "/delete-node/" not in overlay
    assert "esphome_slot0_partition: partition@5000" in overlay
    assert "esphome_slot1_partition: partition@78000" in overlay
    assert "esphome_update_meta_partition: partition@eb000" in overlay
    assert "esphome_storage_partition: partition@ec000" in overlay
    assert "esphome_uf2_bootloader_partition: partition@f4000" in overlay
    assert "zephyr,code-partition = &esphome_slot0_partition;" in overlay
    assert "zephyr,settings-partition = &esphome_storage_partition;" in overlay


def _app_image(sp: int = 0x20040000, reset: int = OTA_SLOT0_START | 1) -> bytes:
    return sp.to_bytes(4, "little") + reset.to_bytes(4, "little") + b"\x00" * 8


def test_app_image_vector_table_validation() -> None:
    ota_stage2._validate_app_vector_table(_app_image())
    with pytest.raises(EsphomeError, match="linked for slot0"):
        ota_stage2._validate_app_vector_table(_app_image(reset=0x1001))
    with pytest.raises(EsphomeError, match="linked for slot0"):
        ota_stage2._validate_app_vector_table(_app_image(sp=0x10000000))


def test_build_stage2_uses_driver_linker_script(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The Zephyr SDK adds picolibc.ld unless -T is given to the driver itself."""
    from esphome.components.nrf52 import framework

    monkeypatch.setattr(
        framework,
        "toolchain_tool",
        lambda name: tmp_path / f"arm-zephyr-eabi-{name}",
    )

    commands: list[list[str]] = []

    def fake_run(cmd, **_kwargs) -> bool:
        commands.append([str(part) for part in cmd])
        if "objcopy" in str(cmd[0]):
            Path(cmd[-1]).write_bytes(b"\x00" * 1028)
        return True

    monkeypatch.setattr(ota_stage2, "run_command_ok", fake_run)

    binary = ota_stage2.build_stage2(tmp_path / "build")
    assert binary.read_bytes() == b"\x00" * 1028
    compile_cmd = commands[0]
    assert compile_cmd[compile_cmd.index("-T") + 1].endswith("stage2.ld")
    assert not any(part.startswith("-Wl,-T") for part in compile_cmd)
    assert f"-DOTA_SLOT0_START=0x{OTA_SLOT0_START:x}U" in compile_cmd
    assert f"-DOTA_META_MAGIC=0x{OTA_META_MAGIC:x}U" in compile_cmd
    assert f"-Wl,--defsym=OTA_STAGE2_START=0x{OTA_STAGE2_START:x}" in compile_cmd
    assert f"-Wl,--defsym=OTA_STAGE2_SIZE=0x{OTA_STAGE2_SIZE:x}" in compile_cmd


def test_prepare_no_sd_ota_artifacts(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    build_dir = tmp_path / "build"
    zephyr_dir = build_dir / "zephyr"
    west_out = zephyr_dir / "zephyr"
    west_out.mkdir(parents=True)
    app = _app_image() + b"app"
    (west_out / "zephyr.bin").write_bytes(app)
    (west_out / "zephyr.uf2").write_bytes(b"app-only")
    (zephyr_dir / "zephyr.uf2").write_bytes(b"stale")

    stage2_bin = tmp_path / "stage2.bin"
    stage2_bin.write_bytes(b"\x11\x22\x33\x44")
    monkeypatch.setattr(
        ota_stage2, "build_stage2", lambda _build_dir, _env=None: stage2_bin
    )

    framework_path = tmp_path / "framework"
    uf2conv = framework_path / "zephyr" / "scripts" / "build" / "uf2conv.py"
    uf2conv.parent.mkdir(parents=True)
    uf2conv.touch()
    paths = {
        "python_executable": tmp_path / "python",
        "framework_path": framework_path,
    }

    calls: list[list[str]] = []

    def fake_run(cmd, **_kwargs) -> bool:
        calls.append([str(part) for part in cmd])
        Path(cmd[cmd.index("-o") + 1]).write_bytes(b"combined")
        return True

    monkeypatch.setattr(ota_stage2, "run_command_ok", fake_run)

    ota_stage2.prepare_no_sd_ota_artifacts(build_dir, zephyr_dir, west_out, paths)

    combined = (zephyr_dir / "stage2" / "combined.bin").read_bytes()
    assert combined == b"\x11\x22\x33\x44" + b"\xff" * (OTA_STAGE2_SIZE - 4) + app
    assert not (west_out / "zephyr.uf2").exists()
    assert (zephyr_dir / "zephyr.uf2").read_bytes() == b"combined"
    assert len(calls) == 1
    cmd = calls[0]
    assert "-f" in cmd and "0xADA52840" in cmd
    assert "-b" in cmd and "0x1000" in cmd
    assert str(zephyr_dir / "zephyr.uf2") in cmd


def test_prepare_no_sd_ota_artifacts_rejects_oversized_app(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    build_dir = tmp_path / "build"
    zephyr_dir = build_dir / "zephyr"
    west_out = zephyr_dir / "zephyr"
    west_out.mkdir(parents=True)
    (west_out / "zephyr.uf2").write_bytes(b"app-only")
    (zephyr_dir / "zephyr.uf2").write_bytes(b"stale")
    too_big = _app_image() + b"\x00" * OTA_SLOT_SIZE
    (west_out / "zephyr.bin").write_bytes(too_big)
    with pytest.raises(EsphomeError, match="OTA slot"):
        ota_stage2.prepare_no_sd_ota_artifacts(
            build_dir,
            zephyr_dir,
            west_out,
            {"framework_path": tmp_path, "python_executable": tmp_path / "python"},
        )
    assert not (west_out / "zephyr.uf2").exists()
    assert not (zephyr_dir / "zephyr.uf2").exists()
