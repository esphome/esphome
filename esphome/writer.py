import importlib
import json
import logging
import os
from pathlib import Path
import re
import subprocess
import time

from esphome import loader, word_only_features
from esphome.compiled_config import save_compiled_config
from esphome.config import iter_component_configs, iter_components
from esphome.const import (
    HEADER_FILE_EXTENSIONS,
    PLATFORM_ESP32,
    SOURCE_FILE_EXTENSIONS,
    __version__,
)
from esphome.core import CORE, LINE_DIRECTIVE_RESET, EsphomeError, line_directive
from esphome.git import _GIT_REPO_SCOPING_ENV
from esphome.helpers import (
    copy_file_if_changed,
    cpp_string_escape,
    is_ha_addon,
    read_file,
    rmtree,
    walk_files,
    write_file_if_changed,
)
from esphome.storage_json import StorageJSON, storage_path

_LOGGER = logging.getLogger(__name__)

CPP_AUTO_GENERATE_BEGIN = "// ========== AUTO GENERATED CODE BEGIN ==========="
CPP_AUTO_GENERATE_END = "// =========== AUTO GENERATED CODE END ============"
CPP_INCLUDE_BEGIN = "// ========== AUTO GENERATED INCLUDE BLOCK BEGIN ==========="
CPP_INCLUDE_END = "// ========== AUTO GENERATED INCLUDE BLOCK END ==========="

CPP_BASE_FORMAT = (
    """// Auto generated code by esphome
""",
    """"

void setup() {
  """,
    """
  App.setup();
}

void loop() {
  App.loop();
}
""",
)

UPLOAD_SPEED_OVERRIDE = {
    "esp210": 57600,
}


def get_flags(key):
    flags = set()
    for _, component, conf in iter_component_configs(CORE.config):
        flags |= getattr(component, key)(conf)
    return flags


def get_include_text():
    include_text = '#include "esphome.h"\nusing namespace esphome;\n'
    for _, component, conf in iter_component_configs(CORE.config):
        if not hasattr(component, "includes"):
            continue
        includes = component.includes
        if callable(includes):
            includes = includes(conf)
        if includes is None:
            continue
        if isinstance(includes, list):
            includes = "\n".join(includes)
        if not includes:
            continue
        include_text += f"{includes}\n"
    return include_text


def replace_file_content(text, pattern, repl):
    content_new, count = re.subn(pattern, repl, text, flags=re.MULTILINE)
    return content_new, count


def storage_should_clean(old: StorageJSON | None, new: StorageJSON) -> bool:
    """Return True when the build tree must be wiped before reuse.

    Predicate is True when *old* is missing (first build),
    ``src_version`` differs, ``build_path`` differs, the build
    ``toolchain`` differs (e.g. switching between the PlatformIO and
    native ESP-IDF toolchains, which produce incompatible build trees),
    the ``framework`` or ``framework_version`` differs (e.g. switching
    arduino <-> esp-idf, or bumping the ESP-IDF version, which also
    produce incompatible build trees), or a previously loaded
    integration was removed in *new*. Adding integrations or changing
    unrelated fields (friendly name, esphome version, etc.) does not
    trigger a clean.

    Used by esphome-device-builder (esphome/device-builder) to gate
    its remote-build artifact materialiser so a local → remote → local
    cycle preserves PlatformIO's local object cache instead of wiping
    it on every cycle. The signature, semantics, and ``None`` handling
    for *old* are part of the public contract; keep them stable so the
    offloader's wipe decision tracks core's.
    """
    if old is None:
        return True

    if old.src_version != new.src_version:
        return True
    if old.build_path != new.build_path:
        return True
    if old.toolchain != new.toolchain:
        return True
    if old.framework != new.framework:
        return True
    if old.framework_version != new.framework_version:
        return True
    # Check if any components have been removed
    return bool(old.loaded_integrations - new.loaded_integrations)


def storage_should_update_cmake_cache(old: StorageJSON, new: StorageJSON) -> bool:
    # ESP32 uses CMake for both Arduino and ESP-IDF frameworks
    return (
        old.loaded_integrations != new.loaded_integrations
        or old.loaded_platforms != new.loaded_platforms
    ) and new.core_platform == PLATFORM_ESP32


def update_storage_json() -> None:
    """Refresh the storage sidecar and clean an incompatible build.

    Runs at the start of ``write_cpp`` -- BEFORE any source/project files are
    regenerated -- so the clean below can safely ``full``-wipe the whole build
    directory (a switch of toolchain/framework/version also drops the stale
    project scaffolding, not just the compiled objects).
    """
    path = storage_path()
    old = StorageJSON.load(path)
    new = StorageJSON.from_esphome_core(CORE, old)

    # Refresh the cache upload/logs read on the next call.
    if CORE.config is not None:
        save_compiled_config(CORE.config)

    if old == new:
        return

    if storage_should_clean(old, new):
        if old is not None and old.loaded_integrations - new.loaded_integrations:
            removed = old.loaded_integrations - new.loaded_integrations
            _LOGGER.info(
                "Components removed (%s), cleaning build files...",
                ", ".join(sorted(removed)),
            )
        else:
            _LOGGER.info("Core config or version changed, cleaning build files...")
        clean_build(clear_pio_cache=False, full=True)
    elif storage_should_update_cmake_cache(old, new):
        _LOGGER.info("Integrations changed, cleaning cmake cache...")
        clean_cmake_cache()

    new.save(path)


def find_begin_end(text, begin_s, end_s):
    begin_index = text.find(begin_s)
    if begin_index == -1:
        raise EsphomeError(
            "Could not find auto generated code begin in file, either "
            "delete the main sketch file or insert the comment again."
        )
    if text.find(begin_s, begin_index + 1) != -1:
        raise EsphomeError(
            "Found multiple auto generate code begins, don't know "
            "which to chose, please remove one of them."
        )
    end_index = text.find(end_s)
    if end_index == -1:
        raise EsphomeError(
            "Could not find auto generated code end in file, either "
            "delete the main sketch file or insert the comment again."
        )
    if text.find(end_s, end_index + 1) != -1:
        raise EsphomeError(
            "Found multiple auto generate code endings, don't know "
            "which to chose, please remove one of them."
        )

    return text[:begin_index], text[(end_index + len(end_s)) :]


DEFINES_H_FORMAT = ESPHOME_H_FORMAT = """\
#pragma once
#include "esphome/core/macros.h"
{}
"""
VERSION_H_FORMAT = """\
#pragma once
#include "esphome/core/macros.h"
#define ESPHOME_VERSION "{}"
#define ESPHOME_VERSION_CODE VERSION_CODE({}, {}, {})
"""
DEFINES_H_TARGET = "esphome/core/defines.h"
VERSION_H_TARGET = "esphome/core/version.h"
BUILD_INFO_DATA_H_TARGET = "esphome/core/build_info_data.h"
BUILD_INFO_DATA_CPP_TARGET = "esphome/core/build_info_data.cpp"
ENTITY_TYPES_H_TARGET = "esphome/core/entity_types.h"
WORD_ONLY_FEATURES_H_TARGET = "esphome/core/word_only_features.h"
# Headers that must not be included bare from esphome.h or the clang-tidy
# all-headers file: X-macro files and headers main.cpp includes itself.
ESPHOME_H_EXCLUDE = {
    Path(ENTITY_TYPES_H_TARGET),
    Path("esphome/components/api/api_entity_types.h"),
    # included inside the APIConnection class body
    Path("esphome/components/api/api_pb2_handlers.h"),
    # main.cpp includes it after defining esphome_controllers()
    Path("esphome/core/controller_dispatch.h"),
    # build machinery, not user API
    Path("esphome/core/pch_prefix.h"),
}
ESPHOME_README_TXT = """
THIS DIRECTORY IS AUTO-GENERATED, DO NOT MODIFY

ESPHome automatically populates the build directory, and any
changes to this directory will be removed the next time esphome is
run.

For modifying esphome's core files, please use a development esphome install
or the external_components feature.
"""


def copy_src_tree():
    source_files: list[loader.FileResource] = []
    for _, component in iter_components(CORE.config):
        source_files += component.resources
    source_files_map = {
        Path(x.package.replace(".", "/") + "/" + x.resource): x for x in source_files
    }

    # Convert to list and sort
    source_files_l = list(source_files_map.items())
    source_files_l.sort()

    # Build #include list for esphome.h
    include_l = []
    for target, _ in source_files_l:
        if target.suffix in HEADER_FILE_EXTENSIONS and target not in ESPHOME_H_EXCLUDE:
            include_l.append(f'#include "{target}"')
    include_l.append("")
    include_s = "\n".join(include_l)

    source_files_copy = source_files_map.copy()
    ignore_targets = [
        Path(x)
        for x in (
            DEFINES_H_TARGET,
            VERSION_H_TARGET,
            BUILD_INFO_DATA_H_TARGET,
            BUILD_INFO_DATA_CPP_TARGET,
            WORD_ONLY_FEATURES_H_TARGET,
        )
    ]
    for t in ignore_targets:
        source_files_copy.pop(t, None)

    sources_changed = False
    for fname in walk_files(CORE.relative_src_path("esphome")):
        p = Path(fname)
        if p.suffix not in SOURCE_FILE_EXTENSIONS:
            # Not a source file, ignore
            continue
        # Transform path to target path name
        target = p.relative_to(CORE.relative_src_path())
        if target in ignore_targets:
            # Ignore defines.h, will be dealt with later
            continue
        if target not in source_files_copy:
            # Source file removed, delete target
            p.unlink()
            _LOGGER.debug("Source removed: %s", target)
            sources_changed = True
        else:
            src_file = source_files_copy.pop(target)
            with src_file.path() as src_path:
                if copy_file_if_changed(src_path, p):
                    _LOGGER.debug("Source changed: %s", target)
                    sources_changed = True

    # Now copy new files
    for target, src_file in source_files_copy.items():
        dst_path = CORE.relative_src_path(*target.parts)
        with src_file.path() as src_path:
            if copy_file_if_changed(src_path, dst_path):
                _LOGGER.debug("Source added: %s", target)
                sources_changed = True

    # Finally copy defines
    if write_file_if_changed(
        CORE.relative_src_path("esphome", "core", "defines.h"), generate_defines_h()
    ):
        _LOGGER.debug("Source changed: esphome/core/defines.h")
        sources_changed = True
    features_h = CORE.relative_src_path(*WORD_ONLY_FEATURES_H_TARGET.split("/"))
    try:
        previous = features_h.read_text(encoding="utf-8")
    except FileNotFoundError:
        previous = ""
    except (OSError, UnicodeDecodeError) as err:
        # Every feature starts on again; the link decides anew
        _LOGGER.warning("Could not read %s: %s", features_h, err)
        previous = ""
    if write_file_if_changed(features_h, word_only_features.generate_header(previous)):
        _LOGGER.debug("Source changed: %s", WORD_ONLY_FEATURES_H_TARGET)
        sources_changed = True
    write_file_if_changed(CORE.relative_build_path("README.txt"), ESPHOME_README_TXT)
    if write_file_if_changed(
        CORE.relative_src_path("esphome.h"), ESPHOME_H_FORMAT.format(include_s)
    ):
        _LOGGER.debug("Source changed: esphome.h")
        sources_changed = True
    if write_file_if_changed(
        CORE.relative_src_path("esphome", "core", "version.h"), generate_version_h()
    ):
        _LOGGER.debug("Source changed: esphome/core/version.h")
        sources_changed = True

    # Generate new build_info files if needed
    build_info_data_h_path = CORE.relative_src_path(
        "esphome", "core", "build_info_data.h"
    )
    build_info_data_cpp_path = CORE.relative_src_path(
        "esphome", "core", "build_info_data.cpp"
    )
    build_info_json_path = CORE.relative_build_path("build_info.json")
    config_hash, build_time, build_time_str, comment = get_build_info()

    # Defensively force a rebuild if the build_info files don't exist, or if
    # there was a config change which didn't actually cause a source change
    if _build_info_stale(
        build_info_data_h_path,
        build_info_data_cpp_path,
        build_info_json_path,
        config_hash,
    ):
        sources_changed = True

    # Write build_info header and JSON metadata
    if sources_changed:
        # write_file_if_changed avoids bumping mtime on identical content,
        # which is what makes the stable header actually isolate metadata churn.
        write_file_if_changed(
            build_info_data_h_path,
            generate_build_info_data_h(),
        )
        write_file_if_changed(
            build_info_data_cpp_path,
            generate_build_info_data_cpp(
                config_hash, build_time, build_time_str, comment
            ),
        )
        write_file_if_changed(
            build_info_json_path,
            json.dumps(
                {
                    "config_hash": config_hash,
                    "build_time": build_time,
                    "build_time_str": build_time_str,
                    "esphome_version": __version__,
                },
                indent=2,
            )
            + "\n",
        )

    platform = "esphome.components." + CORE.target_platform
    try:
        module = importlib.import_module(platform)
        copy_files = module.copy_files
        copy_files()
    except AttributeError:
        pass


def generate_defines_h():
    define_content_l = [x.as_macro for x in CORE.defines]
    define_content_l.sort()
    return DEFINES_H_FORMAT.format("\n".join(define_content_l))


def generate_version_h():
    match = re.match(r"^(\d+)\.(\d+).(\d+)-?\w*$", __version__)
    if not match:
        raise EsphomeError(f"Could not parse version {__version__}.")
    return VERSION_H_FORMAT.format(
        __version__, match.group(1), match.group(2), match.group(3)
    )


def _build_info_stale(
    h_path: Path, cpp_path: Path, json_path: Path, config_hash: int
) -> bool:
    """Whether the build-info sources must regenerate (missing or stale)."""
    if not h_path.exists() or not cpp_path.exists():
        _LOGGER.debug("Build info files missing; regenerating")
        return True
    try:
        existing = json.loads(json_path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        # An absent build_info.json is stale, not damaged; rebuild quietly
        _LOGGER.debug("Build info JSON missing; regenerating")
        return True
    except (ValueError, OSError) as err:
        # ValueError covers both JSONDecodeError and UnicodeDecodeError;
        # unlink so the regenerating write never re-reads the bad copy.
        # "Unreadable" not "damaged": EACCES/EISDIR land here too
        _LOGGER.warning("Regenerating unreadable build_info.json: %s", err)
        try:
            # missing_ok: a concurrent clean may have removed it already
            json_path.unlink(missing_ok=True)
        except OSError as unlink_err:
            # The later write re-reads the file, so a kept unreadable copy
            # fails again with a misattributed error; name the real cause
            _LOGGER.warning(
                "Could not remove unreadable build_info.json: %s", unlink_err
            )
        return True
    if not isinstance(existing, dict):
        # Valid JSON that is not an object (truncated or hand-edited) is
        # stale, not a traceback
        _LOGGER.debug("Build info JSON malformed; regenerating")
        return True
    if (
        existing.get("config_hash") != config_hash
        or existing.get("esphome_version") != __version__
    ):
        _LOGGER.debug(
            "Build info stale (config_hash %s -> %s, version %s -> %s)",
            existing.get("config_hash"),
            config_hash,
            existing.get("esphome_version"),
            __version__,
        )
        return True
    return False


def get_build_info() -> tuple[int, int, str, str]:
    """Calculate build_info values from current config.

    Returns:
        Tuple of (config_hash, build_time, build_time_str, comment)
    """
    config_hash = CORE.config_hash
    build_time = int(time.time())
    build_time_str = time.strftime("%Y-%m-%d %H:%M:%S %z", time.localtime(build_time))
    comment = CORE.comment or ""
    return config_hash, build_time, build_time_str, comment


def generate_build_info_data_h() -> str:
    """Generate stable declarations for build info provided by generated C++."""
    return """#pragma once
// Auto-generated build_info declarations
#include <cstddef>
#include <cstdint>
#include <ctime>
#ifdef USE_ESP8266
#include <pgmspace.h>
#endif

namespace esphome {
extern const uint32_t ESPHOME_CONFIG_HASH;
extern const uint32_t ESPHOME_CONFIG_VERSION_HASH;
extern const time_t ESPHOME_BUILD_TIME;
extern const size_t ESPHOME_COMMENT_SIZE;
#ifdef USE_ESP8266
extern const char ESPHOME_BUILD_TIME_STR[] PROGMEM;
extern const char ESPHOME_COMMENT_STR[] PROGMEM;
#else
extern const char ESPHOME_BUILD_TIME_STR[];
extern const char ESPHOME_COMMENT_STR[];
#endif
}  // namespace esphome
"""


def generate_build_info_data_cpp(
    config_hash: int, build_time: int, build_time_str: str, comment: str
) -> str:
    """Generate build_info_data.cpp with config hash, build time, and comment."""
    from esphome.core.config import COMMENT_MAX_LEN

    # Defense-in-depth clamp; errors="ignore" drops a partial trailing UTF-8
    # sequence so the literal never decodes to a truncated codepoint.
    encoded = comment.encode("utf-8")[:COMMENT_MAX_LEN]
    comment = encoded.decode("utf-8", errors="ignore")
    # cpp_string_escape wraps in quotes; strip them since the template has them.
    escaped_comment = cpp_string_escape(comment)[1:-1]
    comment_size = len(comment.encode("utf-8")) + 1  # +1 for NUL
    return f"""// Auto-generated build_info data
#include "esphome/core/build_info_data.h"
#include "esphome/core/helpers.h"
#include "esphome/core/version.h"

namespace esphome {{
const uint32_t ESPHOME_CONFIG_HASH = 0x{config_hash:08x}U;  // NOLINT
// Folded at compile time, so the version string is not kept in RAM
static constexpr uint32_t CONFIG_VERSION_HASH = fnv1a_hash_extend(0x{config_hash:08x}U, ESPHOME_VERSION);
const uint32_t ESPHOME_CONFIG_VERSION_HASH = CONFIG_VERSION_HASH;  // NOLINT
const time_t ESPHOME_BUILD_TIME = {build_time};  // NOLINT
const size_t ESPHOME_COMMENT_SIZE = {comment_size};  // NOLINT
#ifdef USE_ESP8266
const char ESPHOME_BUILD_TIME_STR[] PROGMEM = "{build_time_str}";
const char ESPHOME_COMMENT_STR[] PROGMEM = "{escaped_comment}";
#else
const char ESPHOME_BUILD_TIME_STR[] = "{build_time_str}";
const char ESPHOME_COMMENT_STR[] = "{escaped_comment}";
#endif
}}  // namespace esphome
"""


def _reset_line_directives(text: str, path: Path) -> str:
    """Point the code after each lambda back at its own line of *path*.

    A lambda's #line directive points the compiler at the YAML; without a reset
    every later line of main.cpp would be reported against the YAML too.
    """
    if LINE_DIRECTIVE_RESET not in text:
        return text
    document = str(path.absolute())
    lines = text.split("\n")
    for index, line in enumerate(lines):
        if line.endswith(LINE_DIRECTIVE_RESET):
            # The directive numbers the line after it: index + 2, counted from 1
            lines[index] = line.replace(
                LINE_DIRECTIVE_RESET, line_directive(document, index + 2)
            )
    return "\n".join(lines)


def write_cpp(code_s):
    path = CORE.relative_src_path("main.cpp")
    if path.is_file():
        text = read_file(path)
        code_format = find_begin_end(
            text, CPP_AUTO_GENERATE_BEGIN, CPP_AUTO_GENERATE_END
        )
        code_format_ = find_begin_end(
            code_format[0], CPP_INCLUDE_BEGIN, CPP_INCLUDE_END
        )
        code_format = (code_format_[0], code_format_[1], code_format[1])
    else:
        code_format = CPP_BASE_FORMAT

    copy_src_tree()
    # using namespace esphome must precede all variable declarations since
    # codegen types assume this namespace is in scope (esphome_ns = global_ns).
    global_s = '#include "esphome.h"\n'
    global_s += "using namespace esphome;\n"
    global_s += CORE.cpp_global_section

    full_file = f"{code_format[0] + CPP_INCLUDE_BEGIN}\n{global_s}{CPP_INCLUDE_END}"
    full_file += (
        f"{code_format[1] + CPP_AUTO_GENERATE_BEGIN}\n{code_s}{CPP_AUTO_GENERATE_END}"
    )
    full_file += code_format[2]
    write_file_if_changed(path, _reset_line_directives(full_file, path))


def clean_cmake_cache():
    # Drop the CMake cache so a component-set change forces a reconfigure.
    # PlatformIO keeps it under .pioenvs/<name>/; the native ESP-IDF toolchain
    # keeps it under build/ (where espidf's has_outdated_files() treats a
    # missing CMakeCache.txt as stale). Only one exists for a given build.
    cmake_cache_paths = (
        CORE.relative_pioenvs_path(CORE.name, "CMakeCache.txt"),
        CORE.relative_build_path("build", "CMakeCache.txt"),
    )
    for cmake_cache_path in cmake_cache_paths:
        if cmake_cache_path.is_file():
            _LOGGER.info("Deleting %s", cmake_cache_path)
            cmake_cache_path.unlink()


def clean_build(clear_pio_cache: bool = True, *, full: bool = False):
    """Remove build artifacts.

    By default only the compiled outputs are removed (``.pioenvs`` /
    ``.piolibdeps`` / the native ESP-IDF ``build`` and ``managed_components``
    dirs) while the generated ``src/`` and project files are kept. This is what
    in-build callers need: they regenerate a source/sdkconfig and then force a
    rebuild without discarding the sources they just wrote.

    ``full=True`` wipes the entire build directory instead. Used by the
    ``esphome clean`` command and by the pre-build clean in
    ``update_storage_json`` (which runs before sources are regenerated) -- in
    both cases nothing is mid-regeneration, so the next compile rebuilds from
    scratch. It also drops stale project scaffolding the allow-list keeps (e.g. a
    leftover platformio.ini / CMakeLists.txt from the other toolchain), making a
    toolchain switch reliable.
    """
    # Allow skipping cache cleaning for integration tests
    if os.environ.get("ESPHOME_SKIP_CLEAN_BUILD"):
        _LOGGER.warning("Skipping build cleaning (ESPHOME_SKIP_CLEAN_BUILD set)")
        return

    if full:
        if CORE.build_path is not None:
            build_path = Path(CORE.build_path)
            if build_path.is_dir():
                _LOGGER.info("Deleting %s", build_path)
                rmtree(build_path)
    else:
        pioenvs = CORE.relative_pioenvs_path()
        if pioenvs.is_dir():
            _LOGGER.info("Deleting %s", pioenvs)
            rmtree(pioenvs)
        piolibdeps = CORE.relative_piolibdeps_path()
        if piolibdeps.is_dir():
            _LOGGER.info("Deleting %s", piolibdeps)
            rmtree(piolibdeps)
        dependencies_lock = CORE.relative_build_path("dependencies.lock")
        if dependencies_lock.is_file():
            _LOGGER.info("Deleting %s", dependencies_lock)
            dependencies_lock.unlink()
        # Native ESP-IDF toolchain artifacts: the IDF CMake/ninja build dir
        # and the Component Manager's fetched managed components live under
        # the project's build path, not under .pioenvs / .piolibdeps.
        for name in ("build", "managed_components"):
            idf_path = CORE.relative_build_path(name)
            if idf_path.is_dir():
                _LOGGER.info("Deleting %s", idf_path)
                rmtree(idf_path)
        # The PlatformIO pch files live in the project root
        from esphome.build_helpers.pch import PCH_ARTIFACT_DIRS, PCH_ARTIFACT_NAMES

        for name in PCH_ARTIFACT_NAMES:
            CORE.relative_build_path(name).unlink(missing_ok=True)
        for name in PCH_ARTIFACT_DIRS:
            if (pch_dir := CORE.relative_build_path(name)).is_dir():
                rmtree(pch_dir)

    # idedata caches live under the data dir, not the build path; globbed
    # so a future backend suffix cannot drift out of clean-all
    idedata_dir = CORE.relative_internal_path("idedata")
    for idedata_cache in idedata_dir.glob(f"{CORE.name}*.json"):
        _LOGGER.info("Deleting %s", idedata_cache)
        idedata_cache.unlink()

    if not clear_pio_cache:
        return

    # The native ESP-IDF toolchain caches PlatformIO libraries converted to IDF
    # components under <data_dir>/pio_components, shared across builds and keyed
    # by source hash (the analog of PlatformIO's global package cache). Drop it
    # on an explicit clean so a corrupt/stale converted lib is re-fetched.
    pio_components = CORE.relative_internal_path("pio_components")
    if pio_components.is_dir():
        _LOGGER.info("Deleting %s", pio_components)
        rmtree(pio_components)

    # Clean PlatformIO cache to resolve CMake compiler detection issues
    # This helps when toolchain paths change or get corrupted
    try:
        from platformio.project.config import ProjectConfig
    except ImportError:
        # PlatformIO is not available, skip cache cleaning
        pass
    else:
        config = ProjectConfig.get_instance()
        cache_dir = Path(config.get("platformio", "cache_dir"))
        if cache_dir.is_dir():
            _LOGGER.info("Deleting PlatformIO cache %s", cache_dir)
            rmtree(cache_dir)


def _get_custom_build_dir(item: Path, data_dir: Path) -> Path | None:
    """Parse a YAML config to find a custom build directory."""
    from esphome import yaml_util

    try:
        raw = yaml_util.load_yaml(item)
    except (EsphomeError, OSError) as e:
        _LOGGER.debug("Could not parse %s to find build_path: %s", item, e)
        return None
    if not isinstance(raw, dict):
        return None
    esphome_conf = raw.get("esphome", {})
    if not isinstance(esphome_conf, dict):
        return None
    if build_path := esphome_conf.get("build_path"):
        return data_dir / build_path
    return None


def clean_all(configuration: list[str]):
    data_dirs = []
    for config in configuration:
        item = Path(config)
        if item.is_file() and item.suffix in (".yaml", ".yml"):
            data_dir = item.parent / ".esphome"
            data_dirs.append(data_dir)
            if custom := _get_custom_build_dir(item, data_dir):
                data_dirs.append(custom)
        else:
            data_dirs.append(item / ".esphome")
    if is_ha_addon():
        data_dirs.append(Path("/data"))
    if env_data_dir := os.environ.get("ESPHOME_DATA_DIR"):
        data_dirs.append(Path(env_data_dir))
    if env_build_path := os.environ.get("ESPHOME_BUILD_PATH"):
        data_dirs.append(Path(env_build_path))
    if not data_dirs:
        # No config files or known data dirs, check current directory
        cwd_esphome = Path.cwd() / ".esphome"
        if cwd_esphome.is_dir():
            data_dirs.append(cwd_esphome)
        else:
            _LOGGER.warning(
                "No configuration files specified and no .esphome directory found in current directory. "
                "Pass YAML files or a configuration directory to clean build artifacts."
            )

    # Clean build dir
    for dir in data_dirs:
        if dir.is_dir():
            _LOGGER.info("Cleaning %s", dir)
            # Don't remove storage or .json files which are needed by the dashboard
            for item in dir.iterdir():
                if (
                    item.is_file()
                    and not item.name.endswith(".json")
                    and item.name != ".gitkeep"
                ):
                    item.unlink()
                elif item.is_dir() and item.name != "storage":
                    rmtree(item)

    # The native toolchain installs live in a machine-global cache dir that
    # the per-config loop above can't reach. Wipe the default cache root
    # (also catches leftovers from older install layouts), then the resolved
    # install paths for the ESPHOME_*_PREFIX overrides (docker/add-on/CI)
    # that live outside it. Every backend's cache is listed in
    # TOOLS_CACHE_SPECS, so registering one there is the only step.
    import platformdirs

    from esphome.build_helpers.tools_cache import TOOLS_CACHE_SPECS, tools_cache_path

    cache_root = Path(platformdirs.user_cache_dir("esphome", appauthor=False)).resolve()
    install_paths = [cache_root] + [
        tools_cache_path(*spec) for spec in TOOLS_CACHE_SPECS
    ]
    for install_path in install_paths:
        if install_path.is_dir():
            _LOGGER.info("Deleting %s", install_path)
            rmtree(install_path)

    # Clean PlatformIO project files
    from esphome.platformio.toolchain import clean_platformio_cache

    clean_platformio_cache()


GITIGNORE_CONTENT = """# Gitignore settings for ESPHome
# This is an example and may include too much for your use-case.
# You can modify this file to suit your needs.
/.esphome/
/secrets.yaml
"""


def write_gitignore():
    path = CORE.relative_config_path(".gitignore")
    if not path.is_file():
        path.write_text(GITIGNORE_CONTENT, encoding="utf-8")


def check_build_tree_not_tracked() -> None:
    """Warn if the build tree is tracked by git.

    ``write_gitignore`` never touches an existing ``.gitignore``, so a build
    tree that was committed before it was excluded (or on a config predating
    ESPHome's auto-generated ``.gitignore``) stays tracked forever: adding a
    pattern to ``.gitignore`` does not untrack files already in the index.
    Every subsequent build would then keep changing the regenerated files
    under version control.
    """
    if os.environ.get("CI"):
        # CI checkouts build fixture configs, not a user's own repository, so
        # there is nothing meaningful to warn about -- skip the extra process
        # spawn on every single build.
        return
    data_dir = CORE.data_dir
    if (data_dir / ".gitkeep").is_file():
        # The user deliberately placed a .gitkeep file, opting the build
        # directory into version control on purpose.
        return

    try:
        relative_data_dir = data_dir.relative_to(CORE.config_dir)
    except ValueError:
        # Outside the config directory (e.g. the Home Assistant add-on's
        # /data, or ESPHOME_DATA_DIR pointing elsewhere) -- can't be part of
        # this repository.
        return

    # Strip the same repo-scoping variables run_git_command() strips (see
    # esphome/git.py): a git hook or CI wrapper exporting GIT_DIR/GIT_INDEX_FILE
    # would otherwise redirect this read-only query to its own repository.
    env = {k: v for k, v in os.environ.items() if k not in _GIT_REPO_SCOPING_ENV}
    try:
        result = subprocess.run(
            ["git", "ls-files", "-z", "--", str(relative_data_dir)],
            cwd=CORE.config_dir,
            capture_output=True,
            check=False,
            env=env,
            timeout=5,
        )
    except FileNotFoundError:
        # No git installed, so the directory cannot be tracked.
        return
    except (OSError, subprocess.TimeoutExpired) as err:
        # This is a purely advisory check -- an unusable or slow git must
        # never turn into a hard failure of the build itself.
        _LOGGER.debug(
            "Could not check whether %s is tracked by git: %s", relative_data_dir, err
        )
        return
    if result.returncode != 0:
        if result.stderr:
            _LOGGER.debug(
                "git ls-files failed (%d): %s",
                result.returncode,
                result.stderr.decode("utf-8", errors="replace").strip(),
            )
        return
    if not result.stdout:
        return

    tracked_count = sum(1 for name in result.stdout.split(b"\0") if name)
    _LOGGER.warning(
        "%s is tracked by git (%d file%s). This is the ESPHome build "
        "directory; it holds generated files that may contain your secrets "
        "(e.g. Wi-Fi credentials or API keys) in plain text, and should not "
        "be committed. Add it to your .gitignore, then remove it from "
        "version control with: git rm -r --cached %s "
        "(if you really want to keep this directory in git, add a file "
        "named .gitkeep to it to silence this warning)",
        relative_data_dir,
        tracked_count,
        "" if tracked_count == 1 else "s",
        data_dir,
    )
