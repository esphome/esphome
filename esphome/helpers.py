from __future__ import annotations

from collections.abc import Callable, Iterable, MutableMapping
from contextlib import suppress
import importlib
import ipaddress
import logging
import os
from pathlib import Path
import re
import stat
import sys
from types import ModuleType
from typing import TYPE_CHECKING, TextIO

from esphome.const import __version__ as ESPHOME_VERSION

if TYPE_CHECKING:
    from esphome.address_cache import AddressCache

# Type aliases for socket address information
AddrInfo = tuple[
    int,  # family (AF_INET, AF_INET6, etc.)
    int,  # type (SOCK_STREAM, SOCK_DGRAM, etc.)
    int,  # proto (IPPROTO_TCP, etc.)
    str,  # canonname
    tuple[str, int] | tuple[str, int, int, int],  # sockaddr (IPv4 or IPv6)
]
IPv4SockAddr = tuple[str, int]  # (host, port)
IPv6SockAddr = tuple[str, int, int, int]  # (host, port, flowinfo, scope_id)
SockAddr = IPv4SockAddr | IPv6SockAddr

_LOGGER = logging.getLogger(__name__)

# cv.boolean's closed spelling tables, shared with the strict env-knob
# parser (build_helpers.ccache.parse_enable_env)
TRUTHY_BOOL_STRINGS = frozenset({"true", "yes", "on", "enable"})
FALSY_BOOL_STRINGS = frozenset({"false", "no", "off", "disable"})
# cv.boolean's spelling tables plus the 1/0 env convention
TRUTHY_ENV_STRINGS = TRUTHY_BOOL_STRINGS | {"1"}
FALSY_ENV_STRINGS = FALSY_BOOL_STRINGS | {"0"}

IS_MACOS = sys.platform == "darwin"
IS_WINDOWS = sys.platform == "win32"
IS_LINUX = sys.platform.startswith("linux")

# FNV-1 hash constants (must match C++ in esphome/core/helpers.h)
FNV1_OFFSET_BASIS = 2166136261
FNV1_PRIME = 16777619


def unique_name(name: str, taken: Callable[[str], bool]) -> str:
    """``name``, or ``name_2``, ``name_3``, ... for the first that is not ``taken``."""
    candidate, tries = name, 1
    while taken(candidate):
        tries += 1
        candidate = f"{name}_{tries}"
    return candidate


def ensure_unique_string(preferred_string, current_strings):
    return unique_name(preferred_string, set(current_strings).__contains__)


def _fnv1_hash(values: Iterable[int]) -> int:
    """FNV-1 32-bit hash (multiply then XOR) over a sequence of integer values."""
    hash_value = FNV1_OFFSET_BASIS
    for value in values:
        hash_value = (hash_value * FNV1_PRIME) & 0xFFFFFFFF
        hash_value ^= value
    return hash_value


def fnv1_hash(string: str) -> int:
    """FNV-1 32-bit hash function (multiply then XOR) over code points."""
    return _fnv1_hash(map(ord, string))


def fnv1a_32bit_hash(string: str) -> int:
    """FNV-1a 32-bit hash function (XOR then multiply).

    Note: This uses 32-bit hash instead of 64-bit for several reasons:
    1. ESPHome targets 32-bit microcontrollers with limited RAM (often <320KB)
    2. Using 64-bit hashes would double the RAM usage for storing IDs
    3. 64-bit operations are slower on 32-bit processors

    While there's a ~50% collision probability at ~77,000 unique IDs,
    ESPHome validates for collisions at compile time, preventing any
    runtime issues. In practice, most ESPHome installations only have
    a handful of area_ids and device_ids (typically <10 areas and <100
    devices), making collisions virtually impossible.
    """
    hash_value = FNV1_OFFSET_BASIS
    for char in string:
        hash_value ^= ord(char)
        hash_value = (hash_value * FNV1_PRIME) & 0xFFFFFFFF
    return hash_value


def fnv1_hash_object_id(name: str) -> int:
    """Compute FNV-1 hash of name with snake_case + sanitize transformations.

    IMPORTANT: Must produce same result as C++ fnv1_hash_object_id() in helpers.h
    with per_code_point set. This is the OLD entity hash; it computes preference
    keys that existing devices already have stored (see
    https://github.com/esphome/backlog/issues/85) and is also still used for live
    keys derived from config IDs (see the motion component's calibration key).
    Note: lower() here is Unicode aware while the C++ reconstruction is not; see
    the known limitation note on the C++ function.
    """
    return fnv1_hash(sanitize(snake_case(name)))


def fnv1_hash_name(name: str) -> int:
    """Compute FNV-1 hash of the raw entity name (UTF-8 bytes, no transformations).

    IMPORTANT: Must produce same result as C++ fnv1_hash_bytes() in helpers.h,
    which hashes the name bytes as stored on the device.
    Used for pre-computing entity keys at code generation time.
    """
    return _fnv1_hash(name.encode("utf-8"))


def strip_accents(value: str) -> str:
    """Remove accents from a string."""
    import unicodedata

    return "".join(
        c
        for c in unicodedata.normalize("NFD", str(value))
        if unicodedata.category(c) != "Mn"
    )


def slugify(value: str) -> str:
    """Convert a string to a valid C++ identifier slug."""
    from esphome.const import ALLOWED_NAME_CHARS

    value = (
        strip_accents(value)
        .lower()
        .replace(" ", "_")
        .replace("-", "_")
        .replace("__", "_")
        .strip("_")
    )
    return "".join(c for c in value if c in ALLOWED_NAME_CHARS)


def friendly_name_slugify(value: str) -> str:
    """Convert a friendly name to a slug with dashes instead of underscores.

    Used by device-builder (esphome/device-builder), which slugifies friendly
    names into the YAML filename / device name during adoption + wizard flows.
    Coordinate with the device-builder team before changing the
    slugification rules — the mapping must stay stable so existing
    on-disk filenames keep matching across releases.
    """
    return slugify(value).replace("_", "-")


def indent_all_but_first_and_last(text, padding="  "):
    lines = text.splitlines(True)
    if len(lines) <= 2:
        return text
    return lines[0] + "".join(padding + line for line in lines[1:-1]) + lines[-1]


def indent_list(text, padding="  "):
    return [padding + line for line in text.splitlines()]


def indent(text, padding="  "):
    return "\n".join(indent_list(text, padding))


def format_duration(seconds: float) -> str:
    """Format a duration in seconds as a short string like "1d 2h" or "42s".

    Uses the two largest non-zero units, with unit suffixes matching the YAML
    time period shorthand (d, h, min, s).
    """
    remainder = max(0, int(seconds))
    parts = []
    for suffix, length in (("d", 86400), ("h", 3600), ("min", 60), ("s", 1)):
        value, remainder = divmod(remainder, length)
        if value:
            parts.append(f"{value}{suffix}")
    return " ".join(parts[:2]) if parts else "0s"


# From https://stackoverflow.com/a/14945195/8924614
def cpp_string_escape(string, encoding="utf-8"):
    def _should_escape(byte: int) -> bool:
        if not 32 <= byte < 127:
            return True
        return byte in (ord("\\"), ord('"'))

    if isinstance(string, str):
        string = string.encode(encoding)
    result = ""
    for character in string:
        if _should_escape(character):
            result += f"\\{character:03o}"
        else:
            result += chr(character)
    return f'"{result}"'


def cpp_u16string_escape(string: str) -> str:
    """Escape a string as a C++ u"..." literal, which the compiler encodes as UTF-16."""
    result = ""
    for character in string:
        code = ord(character)
        if code >= 127:
            # Surrogate escapes are ill-formed in C++; the compiler splits astral code points
            result += f"\\U{code:08X}"
        elif code < 32 or character in ("\\", '"'):
            result += f"\\{code:03o}"
        else:
            result += character
    return f'u"{result}"'


def run_system_command(*args):
    import subprocess

    with subprocess.Popen(
        args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, close_fds=False
    ) as p:
        stdout, stderr = p.communicate()
        rc = p.returncode
        return rc, stdout, stderr


def mkdir_p(path: Path):
    if not path:
        # Empty path - means create current dir
        return
    try:
        path.mkdir(parents=True, exist_ok=True)
    except OSError as err:
        import errno

        if err.errno == errno.EEXIST and path.is_dir():
            pass
        else:
            from esphome.core import EsphomeError

            raise EsphomeError(f"Error creating directories {path}: {err}") from err


def is_ip_address(host):
    try:
        ipaddress.ip_address(host)
        return True
    except ValueError:
        return False


def addr_preference_(res: AddrInfo) -> int:
    # Trivial alternative to RFC6724 sorting. Put sane IPv6 first, then
    # Legacy IP, then IPv6 link-local addresses without an actual link.
    sa = res[4]
    ip = ipaddress.ip_address(sa[0])
    if ip.version == 4:
        return 2
    if ip.is_link_local and sa[3] == 0:
        return 3
    return 1


def _add_ip_addresses_to_addrinfo(
    addresses: list[str], port: int, res: list[AddrInfo]
) -> None:
    """Helper to add IP addresses to addrinfo results with error handling."""
    import socket

    for addr in addresses:
        try:
            res += socket.getaddrinfo(
                addr, port, proto=socket.IPPROTO_TCP, flags=socket.AI_NUMERICHOST
            )
        except OSError:
            _LOGGER.debug("Failed to parse IP address '%s'", addr)


def resolve_ip_address(
    host: str | list[str], port: int, address_cache: AddressCache | None = None
) -> list[AddrInfo]:
    import socket

    # There are five cases here. The host argument could be one of:
    #  • a *list* of IP addresses discovered by MQTT,
    #  • a single IP address specified by the user,
    #  • a .local hostname to be resolved by mDNS,
    #  • a normal hostname to be resolved in DNS, or
    #  • A URL from which we should extract the hostname.

    hosts: list[str]
    if isinstance(host, list):
        hosts = host
    else:
        if not is_ip_address(host):
            # Deferred: upload/logs with an IP target never parse a URL.
            from urllib.parse import urlparse

            url = urlparse(host)
            if url.scheme != "":
                host = url.hostname
        hosts = [host]

    res: list[AddrInfo] = []

    # Fast path: if all hosts are already IP addresses
    if all(is_ip_address(h) for h in hosts):
        _add_ip_addresses_to_addrinfo(hosts, port, res)
        # Sort by preference
        res.sort(key=addr_preference_)
        return res

    # Process hosts

    uncached_hosts: list[str] = []

    for h in hosts:
        if is_ip_address(h):
            _add_ip_addresses_to_addrinfo([h], port, res)
        elif address_cache and (cached := address_cache.get_addresses(h)):
            _add_ip_addresses_to_addrinfo(cached, port, res)
        else:
            # Not cached, need to resolve
            if address_cache and address_cache.has_cache():
                _LOGGER.info("Host %s not in cache, will need to resolve", h)
            uncached_hosts.append(h)

    # If we have uncached hosts (only non-IP hostnames), resolve them
    if uncached_hosts:
        from aioesphomeapi.host_resolver import AddrInfo as AioAddrInfo

        from esphome.core import EsphomeError
        from esphome.resolver import AsyncResolver

        resolver = AsyncResolver(uncached_hosts, port)
        addr_infos: list[AioAddrInfo] = []
        try:
            addr_infos = resolver.resolve()
        except EsphomeError as err:
            if not res:
                # No pre-resolved addresses available, DNS resolution is fatal
                raise
            _LOGGER.info("%s (using %d already resolved IP addresses)", err, len(res))

        # Convert aioesphomeapi AddrInfo to our format
        for addr_info in addr_infos:
            sockaddr = addr_info.sockaddr
            if addr_info.family == socket.AF_INET6:
                # IPv6
                sockaddr_tuple = (
                    sockaddr.address,
                    sockaddr.port,
                    sockaddr.flowinfo,
                    sockaddr.scope_id,
                )
            else:
                # IPv4
                sockaddr_tuple = (sockaddr.address, sockaddr.port)

            res.append(
                (
                    addr_info.family,
                    addr_info.type,
                    addr_info.proto,
                    "",  # canonname
                    sockaddr_tuple,
                )
            )

    # Sort by preference
    res.sort(key=addr_preference_)
    return res


def format_ip_url(family: int, sockaddr: tuple, port: int, path: str) -> str:
    """Build an ``http://host:port/path`` URL for a resolved address.

    ``family``/``sockaddr`` come from a :func:`resolve_ip_address` entry. IPv6
    literals must be wrapped in brackets in URLs; link-local addresses need a
    percent-encoded zone index per RFC 6874.
    """
    import socket

    ip = sockaddr[0]
    if family == socket.AF_INET6:
        scope = sockaddr[3] if len(sockaddr) >= 4 else 0
        host_part = f"[{ip}%25{scope}]" if scope else f"[{ip}]"
    else:
        host_part = ip
    return f"http://{host_part}:{port}{path}"


def sort_ip_addresses(address_list: list[str]) -> list[str]:
    """Takes a list of IP addresses in string form, e.g. from mDNS or MQTT,
    and sorts them into the best order to actually try connecting to them.

    This is roughly based on RFC6724 but a lot simpler: First we choose
    IPv6 addresses, then Legacy IP addresses, and lowest priority is
    link-local IPv6 addresses that don't have a link specified (which
    are useless, but mDNS does provide them in that form). Addresses
    which cannot be parsed are silently dropped.
    """
    import socket

    # First "resolve" all the IP addresses to getaddrinfo() tuples of the form
    # (family, type, proto, canonname, sockaddr)
    res: list[AddrInfo] = []
    _add_ip_addresses_to_addrinfo(address_list, 0, res)

    # Now use that information to sort them.
    res.sort(key=addr_preference_)

    # Finally, turn the getaddrinfo() tuples back into plain hostnames.
    return [socket.getnameinfo(r[4], socket.NI_NUMERICHOST)[0] for r in res]


def get_usable_cpu_count() -> int:
    """Return the number of CPUs usable by this process (affinity-aware
    on Python 3.13+); 1 when the count is undeterminable."""
    count = (
        os.process_cpu_count() if hasattr(os, "process_cpu_count") else os.cpu_count()
    )
    return count or 1


def effective_compile_process_limit(limit: int | None) -> int | None:
    """Return the compile jobs to use on this machine for a configured limit.

    ``compile_process_limit`` is portable configuration: it may be validated
    on a machine with fewer CPUs (for example a dashboard host) than the
    machine that eventually compiles the firmware (for example a remote
    builder), so validation must not reject values above the validating
    machine's CPU count. The limit is therefore clamped here, at compile
    time, to the CPUs usable by the building machine. ``None`` means no
    explicit limit was configured and the toolchain default applies.
    """
    if limit is None:
        return None
    return max(1, min(limit, get_usable_cpu_count()))


def get_bool_env(var, default=False):
    """Read a boolean env var: the ``cv.boolean`` spellings plus ``1``/``0``;
    anything else falls through to ``bool(value)``."""
    value = os.getenv(var, default)
    if isinstance(value, str):
        value = value.lower()
        if value in TRUTHY_ENV_STRINGS:
            return True
        if value in FALSY_ENV_STRINGS:
            return False
    return bool(value)


def get_str_env(var, default=None):
    return str(os.getenv(var, default))


def get_int_env(var, default=0):
    return int(os.getenv(var, default))


def is_ha_addon():
    return get_bool_env("ESPHOME_IS_HA_ADDON")


def add_git_ceiling_directory(env: MutableMapping[str, str], directory: Path) -> None:
    """Add ``directory`` to ``env``'s ``GIT_CEILING_DIRECTORIES`` list.

    Git stops walking up the directory tree to find a repository once it reaches
    a ceiling directory, so this caps the search at ``directory`` (the ESPHome
    project root). Without it, an uninitialized or corrupt git repo in a parent
    directory makes the ``git describe`` that build toolchains run for the app
    version error out and fail the whole build.

    ``GIT_CEILING_DIRECTORIES`` is an ``os.pathsep``-joined list of absolute
    paths; any existing entries are preserved and duplicates are skipped.
    """
    ceiling = str(directory)
    existing = env.get("GIT_CEILING_DIRECTORIES", "")
    parts = existing.split(os.pathsep) if existing else []
    if ceiling not in parts:
        parts.append(ceiling)
        env["GIT_CEILING_DIRECTORIES"] = os.pathsep.join(parts)


# Deletion attempts when a directory keeps being repopulated mid-delete
RMTREE_MAX_ATTEMPTS = 3


def rmtree(path: Path | str) -> None:
    """Remove a directory tree, tolerating common filesystem races.

    Read-only files (e.g. git pack files on Windows) get the read-only flag
    removed and are retried. Paths that are already gone, whether the target
    itself or entries vanishing mid-delete, are treated as removed.
    Directories repopulated mid-delete (e.g. Finder recreating .DS_Store on
    macOS) are retried a few times.
    """

    import errno
    import shutil
    import time

    def _onexc(func: Callable[..., object], path: str | Path, exc: OSError) -> None:
        if isinstance(exc, FileNotFoundError):
            _LOGGER.debug("rmtree: %s already gone", path)
            return
        if os.access(path, os.W_OK):
            raise exc
        Path(path).chmod(stat.S_IWUSR | stat.S_IRUSR)
        func(path)

    last_err: OSError | None = None
    for attempt in range(RMTREE_MAX_ATTEMPTS - 1):
        try:
            shutil.rmtree(path, onexc=_onexc)
            return
        except OSError as err:
            if err.errno not in (errno.ENOTEMPTY, errno.EEXIST):
                raise
            _LOGGER.debug(
                "rmtree: %s repopulated mid-delete (attempt %d): %s",
                path,
                attempt + 1,
                err,
            )
            last_err = err
            # Give the racing writer (e.g. Finder) time to settle
            time.sleep(0.05 * (attempt + 1))
    try:
        shutil.rmtree(path, onexc=_onexc)
    except OSError as err:
        # Keep the earlier races visible in the traceback
        raise err from last_err


def walk_files(path: Path):
    for root, _, files in os.walk(path):
        for name in files:
            yield Path(root) / name


def read_file(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as err:
        from esphome.core import EsphomeError

        raise EsphomeError(f"Error reading file {path}: {err}") from err
    except UnicodeDecodeError as err:
        from esphome.core import EsphomeError

        raise EsphomeError(f"Error reading file {path}: {err}") from err


def _write_file(
    path: Path,
    text: str | bytes,
    private: bool = False,
) -> None:
    """Atomically writes `text` to the given path.

    Automatically creates all parent directories.
    """
    # Deferred: a cache-hit upload/logs run never writes a file; keep the
    # tempfile/shutil chain (bz2, lzma, random) off that path.
    import shutil
    import tempfile

    data = text
    if isinstance(text, str):
        data = text.encode()

    directory = path.parent
    directory.mkdir(exist_ok=True, parents=True)

    tmp_filename: Path | None = None
    missing_fchmod = False
    try:
        # Modern versions of Python tempfile create this file with mode 0o600
        with tempfile.NamedTemporaryFile(
            mode="wb", dir=directory, delete=False
        ) as f_handle:
            f_handle.write(data)
            tmp_filename = Path(f_handle.name)

            if not private:
                try:
                    os.fchmod(f_handle.fileno(), 0o644)
                except AttributeError:
                    # os.fchmod is not available on Windows
                    missing_fchmod = True
        shutil.move(tmp_filename, path)
        if missing_fchmod:
            path.chmod(0o644)
    finally:
        if tmp_filename and tmp_filename.exists():
            try:
                tmp_filename.unlink()
            except OSError as err:
                # If we are cleaning up then something else went wrong, so
                # we should suppress likely follow-on errors in the cleanup
                _LOGGER.error(
                    "File replacement cleanup failed for %s while saving %s: %s",
                    tmp_filename,
                    path,
                    err,
                )


def write_file(path: Path, text: str | bytes, private: bool = False) -> None:
    """Atomically write text or bytes to path. Wraps OSError as EsphomeError.

    Used by esphome-device-builder for in-place YAML rewrites; the
    atomicity (sibling tempfile + shutil.move) and EsphomeError
    wrapping are part of the public contract.
    """
    try:
        _write_file(path, text, private=private)
    except OSError as err:
        from esphome.core import EsphomeError

        raise EsphomeError(f"Could not write file at {path}") from err


def path_define_flag(name: str, path: Path) -> str:
    """A ``-D<name>="<path>"`` build flag that every build's shell lexer decodes
    to the same single argument (ESP-IDF and Zephyr then quote each token for
    CMake), even when the path holds spaces or shell characters."""
    # forward slashes for Windows, then escape what shlex would not pass
    # through literally
    escaped = re.sub(r"[^\w/.:+=,-]", r"\\\g<0>", Path(path).as_posix())
    return f'-D{name}=\\"{escaped}\\"'


def write_file_if_changed(path: Path, text: str) -> bool:
    """Write text to the given path, but not if the contents match already.

    Returns true if the file was changed.
    """
    src_content = None
    if path.is_file():
        try:
            src_content = path.read_text(encoding="utf-8")
        except UnicodeDecodeError as err:
            # Replace a damaged file rather than abort the regeneration that
            # fixes it; an OSError may hide an intact file, so it still raises
            _LOGGER.warning("Replacing damaged file %s: %s", path, err)
            with suppress(OSError):
                path.unlink(missing_ok=True)
        except OSError as err:
            from esphome.core import EsphomeError

            raise EsphomeError(f"Error reading file {path}: {err}") from err
    if src_content == text:
        return False
    write_file(path, text)
    return True


def copy_file_if_changed(src: Path, dst: Path) -> bool:
    """Copy file from src to dst if contents differ.

    Returns True if file was copied, False if files already matched.
    """
    import shutil

    if file_compare(src, dst):
        return False
    dst.parent.mkdir(parents=True, exist_ok=True)
    try:
        shutil.copyfile(src, dst)
    except OSError as err:
        if isinstance(err, PermissionError):
            # Older esphome versions copied over the src file permissions too.
            # So when the dst file had 444 permissions, the dst file would have those
            # too and subsequent writes would fail

            # -> delete file (it would be overwritten anyway), and try again
            # if that fails, use normal error handler
            with suppress(OSError):
                Path(dst).unlink()
                shutil.copyfile(src, dst)
                return True

        from esphome.core import EsphomeError

        raise EsphomeError(f"Error copying file {src} to {dst}: {err}") from err
    return True


def list_starts_with(list_, sub):
    return len(sub) <= len(list_) and all(list_[i] == x for i, x in enumerate(sub))


def file_compare(path1: Path, path2: Path) -> bool:
    """Return True if the files path1 and path2 have the same contents."""
    try:
        stat1, stat2 = path1.stat(), path2.stat()
    except OSError:
        # File doesn't exist or another error -> not equal
        return False

    if (
        stat.S_IFMT(stat1.st_mode) != stat.S_IFREG
        or stat.S_IFMT(stat2.st_mode) != stat.S_IFREG
    ):
        # At least one of them is not a regular file (or does not exist)
        return False
    if stat1.st_size != stat2.st_size:
        # Different sizes
        return False

    bufsize = 8 * 1024
    # Read files in blocks until a mismatch is found
    with path1.open("rb") as fh1, path2.open("rb") as fh2:
        while True:
            blob1, blob2 = fh1.read(bufsize), fh2.read(bufsize)
            if blob1 != blob2:
                # Different content
                return False
            if not blob1:
                # Reached end
                return True


# A dict of types that need to be converted to heaptypes before a class can be added
# to the object
_TYPE_OVERLOADS = {
    int: type("EInt", (int,), {}),
    float: type("EFloat", (float,), {}),
    str: type("EStr", (str,), {}),
    dict: type("EDict", (dict,), {}),
    list: type("EList", (list,), {}),
}

# cache created classes here
_CLASS_LOOKUP = {}


def add_class_to_obj(value, cls):
    """Add a class to a python type.

    This function modifies value so that it has cls as a basetype.
    The value itself may be modified by this action! You must use the return
    value of this function however, since some types need to be copied first (heaptypes).
    """
    if isinstance(value, cls):
        # If already is instance, do not add
        return value

    # The built-in types refuse a __class__ change, so copy them into a heap
    # subtype first. Matching the exact type, as a subclass is already a heap type.
    if (overload := _TYPE_OVERLOADS.get(type(value))) is not None:
        value = overload(value)

    # Any other non heap type raises TypeError here
    orig_cls = value.__class__
    key = (orig_cls, cls)
    new_cls = _CLASS_LOOKUP.get(key)
    if new_cls is None:
        new_cls = orig_cls.__class__(orig_cls.__name__, (orig_cls, cls), {})
        _CLASS_LOOKUP[key] = new_cls
    value.__class__ = new_cls
    return value


def snake_case(value: str) -> str:
    """Same behaviour as `helpers.cpp` method `str_snake_case`."""
    return value.replace(" ", "_").lower()


_DISALLOWED_CHARS = re.compile(r"[^a-zA-Z0-9-_]")


def sanitize(value: str) -> str:
    """Same behaviour as `helpers.cpp` method `str_sanitize`."""
    return _DISALLOWED_CHARS.sub("_", value)


class ProgressBar:
    """A simple terminal progress bar for upload operations."""

    def __init__(self, header: str, stream: TextIO | None = None) -> None:
        # Local import to avoid a top-level cycle with esphome.core.
        from esphome.core import CORE

        self.header = header
        self.stream = stream or sys.stderr
        self.last_progress: int | None = None
        # Enable when writing to an interactive TTY *or* when running under
        # ``--dashboard``. The dashboard captures our stderr via
        # ``stdout=PIPE, stderr=STDOUT`` and parses the ``\rUploading: NN%``
        # frames to drive its own progress UI -- gating purely on ``isatty()``
        # silently disables every dashboard-side flash-progress indicator.
        is_tty = hasattr(self.stream, "isatty") and self.stream.isatty()
        self.enabled = is_tty or CORE.dashboard

    def update(self, progress: float) -> None:
        if not self.enabled:
            return
        bar_length = 60
        status = ""
        if progress >= 1:
            progress = 1
            status = "Done...\r\n"
        new_progress = int(progress * 100)
        if new_progress == self.last_progress:
            return
        self.last_progress = new_progress
        block = int(round(bar_length * progress))
        text = f"\r{self.header}: [{'=' * block + ' ' * (bar_length - block)}] {new_progress}% {status}"
        sys.stderr.write(text)
        sys.stderr.flush()

    def done(self) -> None:
        # No frame drawn, or the 100% frame already ended its own line
        if not self.enabled or self.last_progress is None or self.last_progress == 100:
            return
        sys.stderr.write("\n")
        sys.stderr.flush()

    def interrupt(self) -> None:
        """End a mid-row frame so the next write starts on its own row.

        The next ``update()`` redraws the bar; a finished bar stays done.
        """
        if self.last_progress == 100:
            return
        self.done()
        self.last_progress = None


def docs_url(path: str) -> str:
    """Return the URL to the documentation for a given path."""
    # Local import to avoid circular import
    from esphome.core import Version

    version = Version.parse(ESPHOME_VERSION)
    if version.is_beta:
        docs_format = "https://beta.esphome.io/{path}"
    elif version.is_dev:
        docs_format = "https://next.esphome.io/{path}"
    else:
        docs_format = "https://esphome.io/{path}"

    path = path.removeprefix("/")
    return docs_format.format(path=path)


def zstd_module() -> ModuleType:
    """The zstd module: the standard library one from Python 3.14, otherwise the backport."""
    try:
        return importlib.import_module("compression.zstd")
    except ImportError:
        return importlib.import_module("backports.zstd")
