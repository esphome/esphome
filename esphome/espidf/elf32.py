"""Section headers and symbols of a linked ELF32 little-endian firmware.

Every read is bounds checked: anything malformed or truncated raises ``ValueError``.
"""

from __future__ import annotations

from collections.abc import Iterable
from dataclasses import dataclass
import functools
from pathlib import Path
import struct
from typing import BinaryIO

SHN_UNDEF = 0
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHF_ALLOC = 0x2
SHF_EXECINSTR = 0x4
_HEADER_SIZE = 52  # sizeof(Elf32_Ehdr)
_SHDR_SIZE = 40  # sizeof(Elf32_Shdr)
_SYM_SIZE = 16  # sizeof(Elf32_Sym)


@dataclass(frozen=True)
class Section:
    type: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int
    entsize: int


def _file_size(f: BinaryIO) -> int:
    end = f.seek(0, 2)
    f.seek(0)
    return end


def _read_sections(f: BinaryIO, elf: Path, size: int) -> list[Section]:
    header = f.read(_HEADER_SIZE)
    if len(header) < _HEADER_SIZE or header[:6] != b"\x7fELF\x01\x01":
        raise ValueError(f"{elf} is not a 32-bit little-endian ELF")
    (e_shoff,) = struct.unpack_from("<I", header, 0x20)
    e_shentsize, e_shnum = struct.unpack_from("<HH", header, 0x2E)
    if e_shentsize < _SHDR_SIZE:
        raise ValueError(f"{elf} has an invalid section header size")
    # 0 means none, or a count in section 0 (extended numbering): a firmware always has a few sections
    if e_shnum == 0:
        raise ValueError(f"{elf} has no section header count")
    # A table overlapping the ELF header would be read as section headers
    if e_shoff < _HEADER_SIZE:
        raise ValueError(f"{elf} has an invalid section header offset")
    # Checked against the file before reading: the header alone could ask for 4 GiB
    if e_shoff + e_shnum * e_shentsize > size:
        raise ValueError(f"{elf} has a truncated section header table")
    f.seek(e_shoff)
    table = f.read(e_shnum * e_shentsize)
    sections = []
    for off in range(0, len(table), e_shentsize):
        _, sh_type, flags, addr, offset, sh_size, link, _, _, entsize = (
            struct.unpack_from("<10I", table, off)
        )
        sections.append(Section(sh_type, flags, addr, offset, sh_size, link, entsize))
    return sections


def _read_range(
    f: BinaryIO, elf: Path, size: int, section: Section, what: str
) -> bytes:
    if section.offset + section.size > size:
        raise ValueError(f"{elf} has a truncated {what}")
    f.seek(section.offset)
    return f.read(section.size)


def section_headers(elf: Path) -> list[Section]:
    """The section header table, read without loading the whole file."""
    with elf.open("rb") as f:
        return _read_sections(f, elf, _file_size(f))


def symbol_values(elf: Path, names: Iterable[str]) -> dict[str, int]:
    """Values of the named symbols, reading only the symbol and string tables.

    A name defined twice with different values is ambiguous: a link that went wrong, not a damaged file, so it
    raises ``EsphomeError``.
    """
    from esphome.core import EsphomeError

    # Compared as bytes, so the other symbols are never decoded
    wanted = {name.encode(): name for name in names}
    found: dict[str, int] = {}
    with elf.open("rb") as f:
        size = _file_size(f)
        sections = _read_sections(f, elf, size)
        for section in sections:
            if section.type != SHT_SYMTAB:
                continue
            if (
                section.entsize < _SYM_SIZE
                or section.size % section.entsize
                or section.link >= len(sections)
                or sections[section.link].type != SHT_STRTAB
            ):
                raise ValueError(f"{elf} has an invalid symbol table")
            symbols = _read_range(f, elf, size, section, "symbol table")
            strings = _read_range(f, elf, size, sections[section.link], "string table")
            for pos in range(0, len(symbols), section.entsize):
                st_name, st_value = struct.unpack_from("<II", symbols, pos)
                (st_shndx,) = struct.unpack_from("<H", symbols, pos + 14)
                if st_shndx == SHN_UNDEF:
                    # A reference, not a definition: its value means nothing
                    continue
                end = strings.find(b"\0", st_name)
                if end < 0:
                    raise ValueError(f"{elf} has a truncated string table")
                if (name := wanted.get(strings[st_name:end])) is None:
                    continue
                if found.setdefault(name, st_value) != st_value:
                    raise EsphomeError(f"{elf} defines {name} twice")
    return found


@functools.cache
def code_ranges(elf: Path) -> tuple[tuple[int, int], ...]:
    """The address ranges of the allocated, executable sections of ``elf``.

    Raises ``OSError``/``ValueError`` for an unreadable or malformed file.
    """
    code = SHF_ALLOC | SHF_EXECINSTR
    return tuple(
        (section.addr, section.addr + section.size)
        for section in section_headers(elf)
        if section.flags & code == code
    )
