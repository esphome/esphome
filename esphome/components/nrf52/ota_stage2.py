"""Minimal stage2 loader support for the no-SoftDevice Adafruit bootloader.

The stock Adafruit UF2 bootloader starts whatever sits at 0x1000 and has no way
for a running application to stage a new image. This module builds a small
bare-metal loader that sits at 0x1000, owns two application slots, and copies
an OTA image from slot1 into slot0 on the next boot.
"""

from __future__ import annotations

import logging
from pathlib import Path

from esphome.core import EsphomeError
from esphome.framework_helpers import run_command_ok

from .const import (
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

_LOGGER = logging.getLogger(__name__)

_STAGE2_SOURCE_DIR = Path(__file__).parent / "stage2"
_UF2_FAMILY_ID = "0xADA52840"


def partition_overlay() -> str:
    """Devicetree overlay for the no-SoftDevice layout with two app slots.

    The labels are prefixed so they do not collide with the partition labels
    different boards define for SoftDevice/MCUboot layouts. The old nodes are
    left in the devicetree; the chosen properties below make Zephyr use the
    ESPHome partitions for code and settings.
    """
    return f"""
        &flash0 {{
            partitions {{
                compatible = "fixed-partitions";
                #address-cells = <1>;
                #size-cells = <1>;

                esphome_mbr_partition: partition@0 {{
                    label = "mbr";
                    read-only;
                    reg = <0x0 0x{OTA_STAGE2_START:x}>;
                }};

                esphome_stage2_partition: partition@{OTA_STAGE2_START:x} {{
                    label = "stage2";
                    read-only;
                    reg = <0x{OTA_STAGE2_START:x} 0x{OTA_STAGE2_SIZE:x}>;
                }};

                esphome_slot0_partition: partition@{OTA_SLOT0_START:x} {{
                    label = "slot0";
                    reg = <0x{OTA_SLOT0_START:x} 0x{OTA_SLOT_SIZE:x}>;
                }};

                esphome_slot1_partition: partition@{OTA_SLOT1_START:x} {{
                    label = "slot1";
                    reg = <0x{OTA_SLOT1_START:x} 0x{OTA_SLOT_SIZE:x}>;
                }};

                esphome_update_meta_partition: partition@{OTA_META_START:x} {{
                    label = "update_meta";
                    reg = <0x{OTA_META_START:x} 0x{OTA_META_SIZE:x}>;
                }};

                esphome_storage_partition: partition@{OTA_STORAGE_START:x} {{
                    label = "storage";
                    reg = <0x{OTA_STORAGE_START:x} 0x{OTA_STORAGE_SIZE:x}>;
                }};

                esphome_uf2_bootloader_partition: partition@{OTA_BOOTLOADER_START:x} {{
                    label = "uf2-bootloader";
                    read-only;
                    reg = <0x{OTA_BOOTLOADER_START:x} 0x{OTA_BOOTLOADER_SIZE:x}>;
                }};
            }};
        }};

        / {{
            chosen {{
                zephyr,code-partition = &esphome_slot0_partition;
                zephyr,settings-partition = &esphome_storage_partition;
            }};
        }};
    """


def _write_bytes_if_changed(path: Path, data: bytes) -> None:
    if not path.is_file() or path.read_bytes() != data:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def build_stage2(build_dir: Path, env: dict[str, str] | None = None) -> Path:
    """Compile the bare-metal stage2 loader with the pinned Zephyr toolchain."""
    # Imported lazily so config-only tests do not touch the SDK paths.
    from .framework import toolchain_tool  # noqa: PLC0415

    out_dir = build_dir / "zephyr" / "stage2"
    out_dir.mkdir(parents=True, exist_ok=True)
    elf = out_dir / "stage2.elf"
    binary = out_dir / "stage2.bin"
    map_file = out_dir / "stage2.map"
    source = _STAGE2_SOURCE_DIR / "stage2.c"
    linker = _STAGE2_SOURCE_DIR / "stage2.ld"

    compile_cmd = [
        str(toolchain_tool("gcc")),
        "-mcpu=cortex-m4",
        "-mthumb",
        "-Os",
        "-ffreestanding",
        "-nostdlib",
        "-fno-builtin",
        "-fno-common",
        "-fno-tree-loop-distribute-patterns",
        "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables",
        # The flash layout lives in const.py; pass it to the C source and the
        # linker script so all three cannot drift apart.
        f"-DOTA_STAGE2_START=0x{OTA_STAGE2_START:x}U",
        f"-DOTA_SLOT0_START=0x{OTA_SLOT0_START:x}U",
        f"-DOTA_SLOT_SIZE=0x{OTA_SLOT_SIZE:x}U",
        f"-DOTA_SLOT1_START=0x{OTA_SLOT1_START:x}U",
        f"-DOTA_META_START=0x{OTA_META_START:x}U",
        f"-DOTA_META_MAGIC=0x{OTA_META_MAGIC:x}U",
        f"-Wl,--defsym=OTA_STAGE2_START=0x{OTA_STAGE2_START:x}",
        f"-Wl,--defsym=OTA_STAGE2_SIZE=0x{OTA_STAGE2_SIZE:x}",
        "-Wl,--gc-sections",
        # Pass -T to the compiler driver, not through -Wl,-T: the Zephyr SDK
        # driver otherwise adds its default picolibc.ld script as well.
        "-T",
        str(linker),
        f"-Wl,-Map,{map_file}",
        "-o",
        str(elf),
        str(source),
        "-lgcc",
    ]
    if not run_command_ok(compile_cmd, env=env, stream_output=True):
        raise EsphomeError("Failed to build the nRF52 OTA stage2 loader")

    objcopy_cmd = [
        str(toolchain_tool("objcopy")),
        "-O",
        "binary",
        str(elf),
        str(binary),
    ]
    if not run_command_ok(objcopy_cmd, env=env, stream_output=True):
        raise EsphomeError("Failed to extract the nRF52 OTA stage2 binary")

    size = binary.stat().st_size
    if size > OTA_STAGE2_SIZE:
        raise EsphomeError(
            f"The nRF52 OTA stage2 loader is {size} bytes, "
            f"but its flash region is only {OTA_STAGE2_SIZE} bytes"
        )
    _LOGGER.info(
        "nRF52 OTA stage2 loader: %d bytes (reserved %d bytes)",
        size,
        OTA_STAGE2_SIZE,
    )
    return binary


def _find_app_bin(west_out: Path, zephyr_dir: Path) -> Path:
    for candidate in (
        west_out / "zephyr.bin",
        zephyr_dir / "zephyr.bin",
        zephyr_dir / "zephyr" / "zephyr.bin",
    ):
        if candidate.is_file():
            return candidate
    raise EsphomeError(
        "The nRF52 build did not produce zephyr.bin for the application image"
    )


def _validate_app_vector_table(image: bytes) -> None:
    if len(image) < 8:
        raise EsphomeError("The nRF52 OTA application image is too small")
    initial_sp = int.from_bytes(image[0:4], "little")
    reset_vector = int.from_bytes(image[4:8], "little")
    if (
        initial_sp < 0x20000000
        or initial_sp > 0x20040000
        or (initial_sp & 3) != 0
        or (reset_vector & 1) == 0
        or not (
            OTA_SLOT0_START <= (reset_vector & ~1) < OTA_SLOT0_START + OTA_SLOT_SIZE
        )
    ):
        raise EsphomeError(
            "The nRF52 OTA application image does not look like an app linked "
            f"for slot0 at 0x{OTA_SLOT0_START:x}"
        )


def prepare_no_sd_ota_artifacts(
    build_dir: Path,
    zephyr_dir: Path,
    west_out: Path,
    paths: dict,
    env: dict[str, str] | None = None,
) -> None:
    """Create the combined stage2+app UF2 for initial flash."""
    # West's app-only UF2 starts at slot0 and cannot boot this layout. Remove
    # it and any stale combined UF2 before a check can fail, so a failed build
    # never leaves a flashable UF2 without the stage2 loader.
    for stale_uf2 in (west_out / "zephyr.uf2", zephyr_dir / "zephyr.uf2"):
        stale_uf2.unlink(missing_ok=True)

    app_bin = _find_app_bin(west_out, zephyr_dir).read_bytes()
    if len(app_bin) > OTA_SLOT_SIZE:
        raise EsphomeError(
            f"The application image is {len(app_bin)} bytes, but an OTA slot is "
            f"only {OTA_SLOT_SIZE} bytes; reduce the firmware size"
        )
    _validate_app_vector_table(app_bin)

    stage2_bin = build_stage2(build_dir, env).read_bytes()

    combined = stage2_bin + b"\xff" * (OTA_STAGE2_SIZE - len(stage2_bin)) + app_bin
    combined_path = zephyr_dir / "stage2" / "combined.bin"
    _write_bytes_if_changed(combined_path, combined)

    uf2conv = paths["framework_path"] / "zephyr" / "scripts" / "build" / "uf2conv.py"
    if not uf2conv.is_file():
        raise EsphomeError(f"uf2conv.py was not found at {uf2conv}")
    uf2_cmd = [
        str(paths["python_executable"]),
        str(uf2conv),
        "-f",
        _UF2_FAMILY_ID,
        "-b",
        f"0x{OTA_STAGE2_START:x}",
        "-c",
        "-o",
        str(zephyr_dir / "zephyr.uf2"),
        str(combined_path),
    ]
    if not run_command_ok(uf2_cmd, env=env, stream_output=True):
        raise EsphomeError("Failed to generate the combined nRF52 UF2 image")

    _LOGGER.info(
        "nRF52 app image: %d bytes (slot size %d), combined UF2 includes the stage2 loader",
        len(app_bin),
        OTA_SLOT_SIZE,
    )
