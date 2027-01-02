"""ESP-IDF direct build generator for ESPHome."""

import json
import logging
from pathlib import Path
import re
import textwrap

from esphome.build_helpers import pch
from esphome.build_helpers.ccache import CCACHE_PCH_MIN_VERSION
from esphome.components.esp32 import (
    ESP_IDF_FRAMEWORK_VERSION_LOOKUP,
    KEY_SRC_CMAKE,
    get_esp32_variant,
    get_excluded_builtin_components,
    get_managed_component_require_names,
    idf_version,
)
import esphome.config_validation as cv
from esphome.const import KEY_ESP32
from esphome.core import CORE
from esphome.espidf import variant_to_idf_target
from esphome.framework_helpers import (
    get_cmake_compile_flags,
    get_cmake_link_flags,
    get_project_cxx_compile_flags,
    lex_cmake_build_flags,
    quote_cmake_args,
)
from esphome.helpers import get_bool_env, mkdir_p, write_file_if_changed

_LOGGER = logging.getLogger(__name__)

# Replaces the IDF default C++ standard (-std=gnu++2b appended to
# CXX_COMPILE_OPTIONS by project.cmake's __build_init) with the one set via
# cg.set_cpp_standard(). Emitted between include(project.cmake) and project(),
# i.e. after IDF appends its default and before the options are consumed, and
# applies project-wide like PlatformIO build_unflags.
CPP_STANDARD_TEMPLATE = """\
idf_build_get_property(esphome_cxx_compile_options CXX_COMPILE_OPTIONS)
list(FILTER esphome_cxx_compile_options EXCLUDE REGEX "^-std=")
list(APPEND esphome_cxx_compile_options "-std={standard}")
idf_build_set_property(CXX_COMPILE_OPTIONS "${{esphome_cxx_compile_options}}")"""

# Drops the app archive from ldgen's inputs so app-only edits skip the
# sections.ld regeneration. Safe: no mapping fragment references it
# (run_compile re-checks each build). Filters only the top-level call;
# the prior definition stays reachable with an underscore prefix.
_LDGEN_OVERRIDE = """\
if(COMMAND __ldgen_get_lib_deps_of_target)
    set_property(GLOBAL PROPERTY ESPHOME_LDGEN_ARMED 1)
    function(__ldgen_get_lib_deps_of_target target out_list_var)
        if(NOT COMMAND ___ldgen_get_lib_deps_of_target)
            message(FATAL_ERROR "ESPHome ldgen override lost the original "
                "implementation; set ESPHOME_LDGEN_FULL_DEPS=1 and rebuild.")
        endif()
        ___ldgen_get_lib_deps_of_target(${target} ${out_list_var})
        if(out_list_var STREQUAL "ldgen_libraries")
            set_property(GLOBAL PROPERTY ESPHOME_LDGEN_FILTERED 1)
            list(LENGTH ${out_list_var} esphome_ldgen_before)
            list(REMOVE_ITEM ${out_list_var} idf::src __idf_src)
            list(LENGTH ${out_list_var} esphome_ldgen_after)
            if(esphome_ldgen_before EQUAL esphome_ldgen_after)
                message(@SEVERITY@ "ESPHome ldgen app archive exclusion matched "
                    "nothing; app edits will regenerate sections.ld.")
            endif()
        endif()
        set(${out_list_var} "${${out_list_var}}" PARENT_SCOPE)
    endfunction()
else()
    message(@MISSING@ "ESPHome ldgen override target not found; "
        "app edits will regenerate sections.ld.")
endif()"""

# lwip sources that compile to empty objects with the option off (their own
# #if guard). (option, regex valid for both Python and CMake); a source is
# only dropped when its option is defined and off, so a renamed option
# keeps it.
LWIP_EMPTY_SOURCES: tuple[tuple[str, str], ...] = (
    ("CONFIG_LWIP_PPP_SUPPORT", "/netif/ppp/"),
    ("CONFIG_LWIP_IPV6", "/core/ipv6/"),
    ("CONFIG_LWIP_AUTOIP", "/core/ipv4/autoip[.]c$"),
    ("CONFIG_LWIP_STATS", "/core/stats[.]c$"),
)
# Drift guard only: keep every lwip source.
LWIP_FULL_SOURCES_ENV = "ESPHOME_LWIP_FULL_SOURCES"

# Opt-out: build lwIP's own tcp_out.c, without the TX pbuf fix.
LWIP_STOCK_TCP_OUT_ENV = "ESPHOME_LWIP_STOCK_TCP_OUT"

# esp-lwip PR 104 (espressif/esp-idf#19706): with LWIP_NETIF_TX_SINGLE_PBUF every tcp_write() takes a full-MSS
# pbuf, so a few bytes hold about 1.5 KB until acknowledged. A copy of tcp_out.c in the build directory sizes the
# pbuf to the write, as lwIP does without the option; the IDF install is not touched.
_LWIP_TCP_OUT_HEURISTIC = """  if (length < max_length) {
    /* Should we allocate an oversized pbuf, or just the minimum
     * length required? If tcp_write is going to be called again
     * before this segment is transmitted, we want the oversized
     * buffer. If the segment will be transmitted immediately, we can
     * save memory by allocating only length. We use a simple
     * heuristic based on the following information:
     *
     * Did the user set TCP_WRITE_FLAG_MORE?
     *
     * Will the Nagle algorithm defer transmission of this segment?"""
LWIP_TCP_OUT_OLD = f"""#if LWIP_NETIF_TX_SINGLE_PBUF
  LWIP_UNUSED_ARG(max_length);
  LWIP_UNUSED_ARG(pcb);
  LWIP_UNUSED_ARG(apiflags);
  LWIP_UNUSED_ARG(first_seg);
  alloc = max_length;
#else /* LWIP_NETIF_TX_SINGLE_PBUF */
{_LWIP_TCP_OUT_HEURISTIC}
     */
    if ((apiflags & TCP_WRITE_FLAG_MORE) ||
        (!(pcb->flags & TF_NODELAY) &&
         (!first_seg ||
          pcb->unsent != NULL ||
          pcb->unacked != NULL))) {{
      alloc = LWIP_MIN(max_length, LWIP_MEM_ALIGN_SIZE(TCP_OVERSIZE_CALC_LENGTH(length)));
    }}
  }}
#endif /* LWIP_NETIF_TX_SINGLE_PBUF */"""
# Also how a tcp_out.c that already has the fix is recognised
LWIP_TCP_OUT_FIXED_MARKER = (
    "(LWIP_NETIF_TX_SINGLE_PBUF &&\n"
    "         (!first_seg || pcb->unsent != NULL || pcb == tcp_input_pcb))"
)
LWIP_TCP_OUT_NEW = f"""{_LWIP_TCP_OUT_HEURISTIC}
     *
     * With LWIP_NETIF_TX_SINGLE_PBUF, is data already queued, is this a
     * later segment of the same write, or are we in a callback of this
     * pcb, where tcp_output waits until the callback returns? Then more
     * writes can come before this segment is sent, and as tcp_write cannot
     * chain a pbuf onto a queued segment (phase 2), only its oversize can
     * take them.
     */
    if ((apiflags & TCP_WRITE_FLAG_MORE) ||
        (!(pcb->flags & TF_NODELAY) &&
         (!first_seg ||
          pcb->unsent != NULL ||
          pcb->unacked != NULL)) ||
        {LWIP_TCP_OUT_FIXED_MARKER}) {{
      alloc = LWIP_MIN(max_length, LWIP_MEM_ALIGN_SIZE(TCP_OVERSIZE_CALC_LENGTH(length)));
    }}
  }}"""

# Edits the lwip target's sources after project(), once it exists: drops the empty objects and swaps in the
# fixed tcp_out.c. The copy is written only when it changes, so a configure does not rebuild lwIP.
_LWIP_SOURCES_EDIT = f"""\
idf_build_get_property(esphome_build_components BUILD_COMPONENTS)
if(lwip IN_LIST esphome_build_components)
    idf_component_get_property(esphome_lwip_lib lwip COMPONENT_LIB)
    get_target_property(esphome_lwip_srcs ${{esphome_lwip_lib}} SOURCES)
endif()
# CONFIG_LWIP_ENABLE=n leaves the target without sources (NOTFOUND), so there is nothing to edit
if(esphome_lwip_srcs)
    if(NOT DEFINED ENV{{{LWIP_FULL_SOURCES_ENV}}})
@FILTERS@
    endif()
    set(esphome_tcp_out_src ${{esphome_lwip_srcs}})
    list(FILTER esphome_tcp_out_src INCLUDE REGEX "/core/tcp_out[.]c$")
    if(NOT @STOCK_TCP_OUT@)
        # A moved tcp_out.c reads as empty, which matches neither text and reports below
        set(esphome_tcp_out "")
        if(esphome_tcp_out_src)
            # An IDF update changes the source, which reconfigures and makes the copy again
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${{esphome_tcp_out_src}}")
            file(READ "${{esphome_tcp_out_src}}" esphome_tcp_out)
        endif()
        string(FIND "${{esphome_tcp_out}}" [==[@OLD@]==] esphome_tcp_out_at)
        if(esphome_tcp_out_at GREATER -1)
            @REPLACE@
            set(esphome_tcp_out_copy "${{CMAKE_BINARY_DIR}}/esphome_lwip/tcp_out.c")
            set(esphome_tcp_out_prev "")
            if(EXISTS "${{esphome_tcp_out_copy}}")
                file(READ "${{esphome_tcp_out_copy}}" esphome_tcp_out_prev)
            endif()
            if(NOT esphome_tcp_out_prev STREQUAL esphome_tcp_out)
                file(WRITE "${{esphome_tcp_out_copy}}" "${{esphome_tcp_out}}")
            endif()
            list(TRANSFORM esphome_lwip_srcs REPLACE "^.*/core/tcp_out[.]c$" "${{esphome_tcp_out_copy}}")
        else()
            string(FIND "${{esphome_tcp_out}}" [==[{LWIP_TCP_OUT_FIXED_MARKER}]==] esphome_tcp_out_at)
            if(esphome_tcp_out_at EQUAL -1)
                message(@SEVERITY@ "ESPHome: lwIP tcp_out.c does not match the TX pbuf size fix, so each small TCP "
                    "write would hold a full-size buffer. Update the fix in esphome/build_gen/espidf.py for this "
                    "ESP-IDF version, or set {LWIP_STOCK_TCP_OUT_ENV}=1 to build lwIP's own file.")
            endif()
        endif()
    endif()
    set_property(TARGET ${{esphome_lwip_lib}} PROPERTY SOURCES ${{esphome_lwip_srcs}})
endif()"""


def lwip_tcp_out_replace() -> str:
    """The CMake line that applies the fix to the esphome_tcp_out variable."""
    return (
        f"string(REPLACE [==[{LWIP_TCP_OUT_OLD}]==] [==[{LWIP_TCP_OUT_NEW}]==] "
        'esphome_tcp_out "${esphome_tcp_out}")'
    )


def lwip_empty_source_gate(option: str, regex: str) -> str:
    return (
        f"    if(DEFINED {option} AND NOT {option})\n"
        f'        list(FILTER esphome_lwip_srcs EXCLUDE REGEX "{regex}")\n'
        "    endif()"
    )


def _lwip_sources_edit() -> str:
    """A tcp_out.c that does not match fails the build on the pinned IDF, so an IDF bump cannot drop the fix."""
    gates = "\n".join(lwip_empty_source_gate(*entry) for entry in LWIP_EMPTY_SOURCES)
    pinned = idf_version() == ESP_IDF_FRAMEWORK_VERSION_LOOKUP["recommended"]
    return (
        _LWIP_SOURCES_EDIT.replace("@FILTERS@", gates)
        .replace("@OLD@", LWIP_TCP_OUT_OLD)
        .replace("@REPLACE@", lwip_tcp_out_replace())
        .replace("@SEVERITY@", "FATAL_ERROR" if pinned else "WARNING")
        # Read here, so setting it changes the CMakeLists and reconfigures an existing build
        .replace(
            "@STOCK_TCP_OUT@",
            "TRUE" if get_bool_env(LWIP_STOCK_TCP_OUT_ENV) else "FALSE",
        )
    )


# Runs after project() so the walk has happened; catches the remaining
# silent path where the top-level out-var was renamed.
_LDGEN_OVERRIDE_CHECK = """\
get_property(esphome_ldgen_armed GLOBAL PROPERTY ESPHOME_LDGEN_ARMED)
get_property(esphome_ldgen_filtered GLOBAL PROPERTY ESPHOME_LDGEN_FILTERED)
if(esphome_ldgen_armed AND NOT esphome_ldgen_filtered)
    message(@SEVERITY@ "ESPHome ldgen override never filtered the app "
        "archive; app edits will regenerate sections.ld.")
endif()"""


def get_available_components() -> list[str] | None:
    """List the built-in ESP-IDF components from ``project_description.json``.

    A component is built in when ``idf_path/components`` has a folder of its
    name, so a built-in that the config overrides with a local path still
    counts (the list is cached per target). Returns ``None`` if the build dir
    or ``project_description.json`` isn't ready yet.
    """
    if CORE.build_path is None:
        return None
    project_desc = Path(CORE.build_path) / "build" / "project_description.json"
    if not project_desc.exists():
        return None

    try:
        with project_desc.open(encoding="utf-8") as f:
            data = json.load(f)
        root = (Path(data["idf_path"]) / "components").resolve()
        result = [
            name
            for name in data.get("build_component_info", {})
            if (root / name).is_dir()
        ]
    except (json.JSONDecodeError, KeyError, OSError) as err:
        _LOGGER.debug("Could not read %s: %s", project_desc, err)
        return None
    if not result:
        _LOGGER.warning("No ESP-IDF components found under %s", root)
    return result


def has_discovered_components() -> bool:
    """Check if a previous configure discovered any built-in components."""
    return bool(get_available_components())


def _cmake_quote(value: str) -> str:
    """Quote a cmake arg value for a set() line. add_cmake_arg rejects
    whitespace, quotes, and '$', so only backslashes need escaping."""
    escaped = value.replace("\\", "\\\\")
    return f'"{escaped}"'


# CONFIG_APP_BUILD_BOOTLOADER is hidden and force-selected, so it can only be
# cleared at the CMake level (the same state IDF's RAM-app build type uses).
# The macro is IDF's __build_process_project_includes plus a few added lines;
# the flag is ignored and the bootloader builds as usual if IDF changes it.
IDF_BOOTLOADER_OVERRIDE = """\
# ESPHome bootloader skip switch; see esphome/espidf/toolchain.py.
if(ESPHOME_SKIP_BOOTLOADER)
    macro(__build_process_project_includes)
        idf_build_get_property(sdkconfig_cmake SDKCONFIG_CMAKE)
        include(${sdkconfig_cmake})
        set(CONFIG_APP_BUILD_BOOTLOADER "")
        # bt's CMakeLists reads the lowercase idf_target that the (now
        # skipped) bootloader project_include leaks; keep it defined, or
        # its empty TARGET_SRC_NAME sends file(GLOB_RECURSE) across /.
        idf_build_get_property(idf_target IDF_TARGET)
        # partition_table's V1 ECDSA signing reads this key, which the
        # skipped bootloader project_include also sets.
        get_filename_component(SECURE_BOOT_SIGNING_KEY "${CONFIG_SECURE_BOOT_SIGNING_KEY}" ABSOLUTE BASE_DIR "${project_dir}")
        idf_build_get_property(build_properties __BUILD_PROPERTIES)
        foreach(build_property ${build_properties})
            idf_build_get_property(val ${build_property})
            set(${build_property} "${val}")
        endforeach()
        idf_build_get_property(build_component_targets __BUILD_COMPONENT_TARGETS)
        foreach(component_target ${build_component_targets})
            __component_get_property(dir ${component_target} COMPONENT_DIR)
            __component_get_property(_name ${component_target} COMPONENT_NAME)
            set(COMPONENT_NAME ${_name})
            set(COMPONENT_DIR ${dir})
            set(COMPONENT_PATH ${dir})
            if(EXISTS ${COMPONENT_DIR}/project_include.cmake)
                include(${COMPONENT_DIR}/project_include.cmake)
            endif()
        endforeach()
    endmacro()
endif()
"""

# The lines the override adds to IDF's macro; idf_macro_matches() below
# strips them before comparing with the live macro.
BOOTLOADER_OVERRIDE_ADDED_LINES = (
    'set(CONFIG_APP_BUILD_BOOTLOADER "")',
    "idf_build_get_property(idf_target IDF_TARGET)",
    (
        "get_filename_component(SECURE_BOOT_SIGNING_KEY"
        ' "${CONFIG_SECURE_BOOT_SIGNING_KEY}" ABSOLUTE BASE_DIR "${project_dir}")'
    ),
)

_MACRO = re.compile(
    r"macro\(__build_process_project_includes\)(.*?)endmacro\(\)", re.DOTALL
)


def _normalized_macro(text: str) -> list[str] | None:
    """The macro body as comment-free, whitespace-collapsed lines."""
    if (match := _MACRO.search(text)) is None:
        return None
    return [
        re.sub(r"\s+", " ", line)
        for raw in match.group(1).splitlines()
        if (line := raw.split("#", 1)[0].strip())
    ]


_EXPECTED_MACRO = [
    line
    for line in _normalized_macro(IDF_BOOTLOADER_OVERRIDE)
    if line not in BOOTLOADER_OVERRIDE_ADDED_LINES
]


def idf_macro_matches(idf_path: Path) -> bool:
    """Whether IDF's macro still matches the copy the override replays."""
    build_cmake = idf_path / "tools" / "cmake" / "build.cmake"
    live = _normalized_macro(build_cmake.read_text(encoding="utf-8"))
    return live == _EXPECTED_MACRO


def _cmake_args_for_write(minimal: bool) -> dict[str, str]:
    """The cg.add_cmake_arg() values for one project write.

    The discovery (minimal) write lets every built-in component register so
    the list it finds, cached per target, serves any exclusion set; the full
    write drops the excluded names from that list and passes all of them to
    IDF. Names outside the framework's components directory (managed
    components) stay excluded on the discovery write too, since the list
    only holds built-in ones. A checkout supplied through IDF_PATH caches
    nothing, so its discovery keeps every exclusion.
    """
    from esphome.espidf.toolchain import _esphome_manages_idf, _get_idf_path

    args = dict(CORE.cmake_args)
    if (
        not minimal
        or not _esphome_manages_idf()
        or not (excluded := args.get("EXCLUDE_COMPONENTS"))
    ):
        return args
    root = _get_idf_path() / "components"
    outside = [name for name in excluded.split(";") if not (root / name).is_dir()]
    if outside:
        args["EXCLUDE_COMPONENTS"] = ";".join(outside)
    else:
        del args["EXCLUDE_COMPONENTS"]
    return args


def get_project_cmakelists(
    minimal: bool = False, builtin_components: list[str] | None = None
) -> str:
    """Generate the top-level CMakeLists.txt for ESP-IDF project.

    When ``minimal`` is true, omit ``ESPHOME_PROJECT_BUILTIN_COMPONENTS``
    since ``project_description.json`` may be stale on the first write.
    ``builtin_components`` supplies the discovered list (from the cache)
    instead of reading it from ``project_description.json``.
    """
    idf_target = variant_to_idf_target(get_esp32_variant())

    # esp_idf_size 2.x (IDF >=6.0) made NG the default and removed --ng;
    # 1.x (IDF 5.5) needs --ng for --format=json2. 1.x json2 also lacks
    # total_size, hence the ELF fallback in espidf/size_summary.py; both
    # go away together when 1.x support is dropped.
    size_ng_flag = "--ng" if idf_version() < cv.Version(6, 0, 0) else ""

    # Project-wide compile options: -D defines and -W warning flags (skip
    # -Wl, linker flags — those go on the src component via
    # target_link_options below). Emitted via idf_build_set_property so the
    # flags propagate to every IDF component (including managed ones like
    # esphome__micro-mp3) rather than just src/. Required so suppressions
    # like ``-Wno-error=maybe-uninitialized`` actually silence warnings in
    # third-party components we don't author.
    extra_compile_options = "\n".join(
        f"idf_build_set_property(COMPILE_OPTIONS {flag} APPEND)"
        for flag in quote_cmake_args(
            get_cmake_compile_flags(lex_cmake_build_flags("ESP-IDF"))
        )
    )

    # Flags registered via cg.add_cxx_build_flag() go on CXX_COMPILE_OPTIONS
    # (not COMPILE_OPTIONS) because GCC warns when a C++-only flag such as
    # -Wno-volatile is passed on a C compile.
    cxx_compile_options = "\n".join(
        f"idf_build_set_property(CXX_COMPILE_OPTIONS {flag} APPEND)"
        for flag in quote_cmake_args(get_project_cxx_compile_flags())
    )

    cpp_standard_options = (
        CPP_STANDARD_TEMPLATE.format(standard=CORE.cpp_standard)
        if CORE.cpp_standard
        else ""
    )

    # Stops the ~3s sections.ld regeneration on app-only edits; see
    # _LDGEN_OVERRIDE. ESPHOME_LDGEN_FULL_DEPS=1 restores stock behavior;
    # ESPHOME_LDGEN_STRICT=1 (CI) fails the configure when an IDF bump
    # breaks the override instead of degrading to stock deps, or leaves the
    # Wi-Fi settings table in RAM (see the esp32_wifi component).
    if get_bool_env("ESPHOME_LDGEN_FULL_DEPS"):
        ldgen_override = ""
        ldgen_override_check = ""
    else:
        strict = get_bool_env("ESPHOME_LDGEN_STRICT")
        severity = "FATAL_ERROR" if strict else "WARNING"
        missing = "FATAL_ERROR" if strict else "STATUS"
        ldgen_override = _LDGEN_OVERRIDE.replace("@SEVERITY@", severity).replace(
            "@MISSING@", missing
        )
        ldgen_override_check = _LDGEN_OVERRIDE_CHECK.replace("@SEVERITY@", severity)

    # CMake variables registered via cg.add_cmake_arg(). Emitted before
    # include(project.cmake) so values like EXCLUDE_COMPONENTS are already
    # set when project.cmake seeds the component list.
    cmake_args = "\n".join(
        f"set({name} {_cmake_quote(value)})"
        for name, value in sorted(_cmake_args_for_write(minimal).items())
    )

    # Per-project list exposed as a CMake variable so converted PIO libs
    # can reference ${ESPHOME_PROJECT_MANAGED_COMPONENTS} without baking
    # project-specific names into their cached CMakeLists.
    #
    # Emit via idf_build_set_property (not plain set()) so the value is
    # serialised into build_properties.temp.cmake and visible to IDF's
    # early requirements-expansion pass (component_get_requirements.cmake
    # runs as a separate CMake script invocation that doesn't load the
    # project's top-level CMakeLists; without this, ${ESPHOME_PROJECT_
    # MANAGED_COMPONENTS} in a converted-lib REQUIRES expands to empty).
    managed_components_property = "\n".join(
        f"idf_build_set_property(ESPHOME_PROJECT_MANAGED_COMPONENTS {name} APPEND)"
        for name in get_managed_component_require_names()
    )

    # Built-in IDF components exposed via our own property (not IDF's
    # __COMPONENT_REQUIRES_COMMON, which would append them to every
    # component's REQUIRES including real IDF components). Referenced by
    # src/CMakeLists and by each converted PIO lib's CMakeLists. Skipped
    # on minimal writes because project_description.json may be stale.
    # Excluded components are dropped here as well: the discovery list
    # (cached per target) still holds them, and requiring an excluded
    # component pulls it back into the build (IDF requirement expansion
    # overrides EXCLUDE_COMPONENTS).
    # Derived from the EXCLUDE_COMPONENTS cmake arg emitted above so the
    # two can never disagree within one generated file.
    builtin_components_property = (
        ""
        if minimal
        else "\n".join(
            f"idf_build_set_property(ESPHOME_PROJECT_BUILTIN_COMPONENTS {name} APPEND)"
            for name in sorted(
                set(
                    builtin_components
                    if builtin_components is not None
                    else get_available_components() or []
                ).difference(CORE.cmake_args.get("EXCLUDE_COMPONENTS", "").split(";"))
            )
        )
    )

    return f"""\
# Auto-generated by ESPHome
cmake_minimum_required(VERSION 3.16)

# On Windows, Ninja can fail with:
#   "CreateProcess: The parameter is incorrect (is the command line too long?)"
# when compiler/linker command lines exceed the OS length limit.
#
# The following settings force CMake/Ninja to use *response files* (@file.rsp)
# to pass long lists of includes, objects, and other arguments indirectly,
# avoiding command-line length limits and fixing the build failure.
#
# This is especially useful for large ESP-IDF / ESPHome projects with many
# source files or include directories.
set(CMAKE_C_USE_RESPONSE_FILE_FOR_INCLUDES 1)
set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_INCLUDES 1)
set(CMAKE_C_USE_RESPONSE_FILE_FOR_OBJECTS 1)
set(CMAKE_CXX_USE_RESPONSE_FILE_FOR_OBJECTS 1)
set(CMAKE_NINJA_FORCE_RESPONSE_FILE 1)

set(IDF_TARGET {idf_target})
set(EXTRA_COMPONENT_DIRS ${{CMAKE_SOURCE_DIR}}/src)

{cmake_args}

include($ENV{{IDF_PATH}}/tools/cmake/project.cmake)

{IDF_BOOTLOADER_OVERRIDE}
{ldgen_override}

{cpp_standard_options}

{cxx_compile_options}

{extra_compile_options}

{managed_components_property}

{builtin_components_property}

project({CORE.name})

{ldgen_override_check}

{_lwip_sources_edit()}

# Emit per-memory-type JSON size data for ESPHome to read post-build.
# json2 stays small; raw dumps every symbol (~2s on a large map) and
# this command runs inside the link edge, blocking everything downstream.
# IDF's size target depends on the map, so ninja has to know the link
# writes it for size to build in the same run as all. IDF declares the
# map itself since espressif/esp-idf#19201 (and in cmakev2), and ninja
# rejects two rules for one output, so declare it here only when IDF has
# not. add_custom_command(OUTPUT) marks its outputs GENERATED.
get_source_file_property(esphome_map_declared
    ${{CMAKE_BINARY_DIR}}/${{CMAKE_PROJECT_NAME}}.map GENERATED)
if(esphome_map_declared)
    set(esphome_map_byproducts)
else()
    set(esphome_map_byproducts BYPRODUCTS ${{CMAKE_BINARY_DIR}}/${{CMAKE_PROJECT_NAME}}.map)
endif()
add_custom_command(
    TARGET ${{CMAKE_PROJECT_NAME}}.elf POST_BUILD
    COMMAND ${{PYTHON}} -m esp_idf_size {size_ng_flag} --format=json2
            -o ${{CMAKE_BINARY_DIR}}/esp_idf_size.json
            ${{CMAKE_PROJECT_NAME}}.map
    ${{esphome_map_byproducts}}
    WORKING_DIRECTORY ${{CMAKE_BINARY_DIR}}
    VERBATIM
)
"""


def get_component_cmakelists() -> str:
    """Generate the main component CMakeLists.txt.

    REQUIRES pulls in the discovered built-in IDF components via the
    project-level variables set in the top-level CMakeLists.
    """
    # Extract linker options (-Wl, flags). Compile flags (-D, -W) are
    # emitted project-wide via idf_build_set_property in
    # get_project_cmakelists so they reach every component, not just src/.
    link_opts = quote_cmake_args(get_cmake_link_flags(lex_cmake_build_flags("ESP-IDF")))
    link_opts_str = "\n    ".join(link_opts) if link_opts else ""
    src_cmake = "\n".join(CORE.data[KEY_ESP32].get(KEY_SRC_CMAKE, []))

    return f"""\
# Auto-generated by ESPHome
# CONFIGURE_DEPENDS asks CMake to re-check the glob each build so test
# runs that reuse the build dir don't compile stale source paths. It's
# invalid in script mode (cmake -P), which is how IDF's
# component_get_requirements.cmake includes us, so skip it there.
if(CMAKE_SCRIPT_MODE_FILE)
    file(GLOB_RECURSE app_sources
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cpp"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cc"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cxx"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.c++"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.c"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cpp"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cc"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cxx"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.c++"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.c"
    )
else()
    file(GLOB_RECURSE app_sources CONFIGURE_DEPENDS
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cpp"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cc"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.cxx"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.c++"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/*.c"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cpp"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cc"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.cxx"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.c++"
        "${{CMAKE_CURRENT_SOURCE_DIR}}/esphome/*.c"
    )
endif()

idf_component_register(
    SRCS ${{app_sources}}
    INCLUDE_DIRS "." "esphome"
    REQUIRES ${{ESPHOME_PROJECT_BUILTIN_COMPONENTS}}
)

# ESPHome linker options
target_link_options(${{COMPONENT_LIB}} PUBLIC
    {link_opts_str}
)
{src_cmake}
{_pch_cmake_block()}"""


# Where CMake puts the .gch of the src component; ccache reads the checksum
# next to it in place of the .gch
_PCH_SUM_PATH = "build/esp-idf/src/CMakeFiles/__idf_src.dir/cmake_pch.hxx.gch.sum"
# Where the CMake gate records its choice
_PCH_CHOICE_VAR = "ESPHOME_PCH"


def _pch_cmake_block() -> str:
    """The CMake block that precompiles the core headers for the C++ sources
    of the src component; empty when disabled."""
    if not pch.pch_enabled():
        return ""
    headers = "\n".join(
        f'    "$<$<COMPILE_LANGUAGE:CXX>:${{CMAKE_CURRENT_SOURCE_DIR}}/{header}>"'
        for header in pch.PCH_DEFAULT_HEADERS
    )
    block = f"""target_precompile_headers(${{COMPONENT_LIB}} PRIVATE
{headers}
)"""
    if pch.pch_forced():
        return f"\n# ESPHome precompiled header\n{block}\n"
    # Only CMake knows the compiler version before the first configure, and
    # the ccache IDF found is the one the build runs
    gcc_gate = ""
    if pch.pch_needs_gcc_check():
        gcc_gate = f"""if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND ({pch.PCH_WINDOWS_CMAKE_OLD_GCC}))
  message(STATUS "ESPHome: GCC ${{CMAKE_CXX_COMPILER_VERSION}} cannot load a precompiled header on Windows; compiling without it")
  set(_esphome_pch OFF)
endif()
"""
    min_ccache = ".".join(map(str, CCACHE_PCH_MIN_VERSION))
    return f"""
# ESPHome precompiled header, unless a check below rules it out
set(_esphome_pch ON)
{gcc_gate}if(CCACHE_ENABLE AND CCACHE_FOUND)
  execute_process(COMMAND "${{CCACHE_FOUND}}" --version OUTPUT_VARIABLE _esphome_ccache ERROR_QUIET)
  if(_esphome_ccache MATCHES "ccache version ([0-9.]+)")
    if(CMAKE_MATCH_1 VERSION_LESS {min_ccache})
      message(STATUS "ESPHome: ccache ${{CMAKE_MATCH_1}} can reuse stale objects with a precompiled header; compiling without it (upgrade ccache to {min_ccache} or newer, or set ESPHOME_PCH_ENABLE=1 to force)")
      set(_esphome_pch OFF)
    endif()
  endif()
endif()
set({_PCH_CHOICE_VAR} ${{_esphome_pch}} CACHE BOOL "ESPHome precompiled header in use" FORCE)
if(_esphome_pch)
{textwrap.indent(block, "  ")}
endif()
"""


def _read_if_exists(path: Path) -> str:
    return path.read_text(encoding="utf-8") if path.is_file() else ""


def write_pch_checksum() -> None:
    """Write the checksum ccache uses in place of the .gch: the core headers,
    the framework version, the sdkconfig and the managed component versions."""
    from esphome.espidf.toolchain import get_cmake_cache_value

    if not pch.pch_enabled():
        return
    # Written whatever the gate chose last time: a build tree without that
    # choice, or a reconfigure that turns the pch on, must not see a stale sum
    if pch.pch_forced() or get_cmake_cache_value(_PCH_CHOICE_VAR) == "ON":
        pch.log_pch_in_use()
    checksum = pch.pch_checksum(
        CORE.relative_src_path(),
        pch.PCH_DEFAULT_HEADERS,
        (
            str(idf_version()),
            _read_if_exists(CORE.relative_build_path(f"sdkconfig.{CORE.name}")),
            _read_if_exists(CORE.relative_build_path("dependencies.lock")),
        ),
    )
    path = CORE.relative_build_path(_PCH_SUM_PATH)
    path.parent.mkdir(parents=True, exist_ok=True)
    write_file_if_changed(path, checksum + "\n")


def write_project(
    minimal: bool = False, builtin_components: list[str] | None = None
) -> None:
    """Write ESP-IDF project files."""
    mkdir_p(CORE.build_path)
    mkdir_p(CORE.relative_src_path())

    # Write top-level CMakeLists.txt
    write_file_if_changed(
        CORE.relative_build_path("CMakeLists.txt"),
        get_project_cmakelists(minimal=minimal, builtin_components=builtin_components),
    )

    # Write component CMakeLists.txt in src/
    write_file_if_changed(
        CORE.relative_src_path("CMakeLists.txt"),
        get_component_cmakelists(),
    )

    # Snapshot the exclusion set so has_outdated_files() can trigger a
    # reconfigure when it changes. The ESPHOME_PROJECT_BUILTIN_COMPONENTS
    # property drops excluded names, so re-including one (e.g. a config
    # gains mqtt) needs a reconfigure to rebuild it from the discovery list.
    write_file_if_changed(
        CORE.relative_build_path("exclude_components.esphomeinternal"),
        ";".join(get_excluded_builtin_components()),
    )
