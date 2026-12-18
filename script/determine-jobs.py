#!/usr/bin/env python3
"""Determine which CI jobs should run based on changed files.

This script is a centralized way to determine which CI jobs need to run based on
what files have changed. It outputs JSON with the following structure:

{
  "core_ci": true/false,
  "board_lists": true/false,
  "integration_tests": true/false,
  "integration_test_buckets": [{"name": "1/3", "tests": ["tests/integration/test_foo.py", ...]}, ...],
  "clang_tidy": true/false,
  "clang_format": true/false,
  "python_linters": true/false,
  "device_builder": true/false,
  "changed_components": ["component1", "component2", ...],
  "component_test_count": 5,
  "memory_impact": {
    "should_run": "true/false",
    "components": ["component1", "component2", ...],
    "platform": "esp32-idf",
    "use_merged_config": "true"
  }
}

The CI workflow uses this information to:
- Gate the unconditional jobs (ci-custom, pytest, lint-format) via core_ci;
  false when a pull_request only touches CI-irrelevant meta paths (other workflow
  files, .github/actions/build-image/*, .yamllint, .github/dependabot.yml, docker/**)
  so workflow-only PRs satisfy the required CI Status check without running the
  unconditional jobs. Always true on non-pull_request events and under --force-all.
- Skip or run integration tests
- Skip or run clang-tidy (and whether to do a full scan)
- Skip or run clang-format
- Skip or run pylint and ty
- Skip or run downstream esphome/device-builder tests against the PR's Python code
- Determine which components to test individually
- Decide how to split component tests (if there are many)
- Identify directly-changed components whose only edits are validate.*.yaml files,
  so CI can skip the compile stage for them and run config validation only
- Run memory impact analysis whenever there are changed components (merged config), and also for core-only changes

Usage:
  python script/determine-jobs.py [-b BRANCH]

Options:
  -b, --branch BRANCH  Branch to compare against (default: dev)
"""

from __future__ import annotations

import argparse
import ast
from collections import Counter
from collections.abc import Callable
from enum import StrEnum
from functools import cache
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
from typing import Any

from clang_tidy_hash import (
    CLANG_TIDY_GLOBAL_FILES,
    ESP_IDF_INFRA_TRIGGER_FILES,
    ESP_IDF_INFRA_TRIGGER_PATH_PREFIXES,
    SDKCONFIG_DEFAULTS_PREFIX,
)
from helpers import (
    CPP_FILE_EXTENSIONS,
    ESPHOME_COMPONENTS_PATH,
    ESPHOME_TESTS_COMPONENTS_PATH,
    INTEGRATION_TEST_DURATIONS_FILE,
    INTEGRATION_TESTS_PATH,
    PYTHON_FILE_EXTENSIONS,
    all_integration_test_files,
    base_python_changed,
    changed_files,
    core_changed,
    filter_component_and_test_files,
    get_changed_components,
    get_component_from_path,
    get_component_test_files,
    get_component_test_platforms,
    get_components_with_dependencies,
    get_cpp_changed_components,
    get_fixture_to_test_files,
    get_integration_test_files_for_components,
    get_target_branch,
    git_ls_files,
    is_validate_only_file,
    load_integration_durations,
    lpt_partition,
    root_path,
)
from split_components_for_ci import create_intelligent_batches

# Threshold for splitting clang-tidy jobs
# For small PRs (< 65 files), use nosplit for faster CI
# For large PRs (>= 65 files), use split for better parallelization
CLANG_TIDY_SPLIT_THRESHOLD = 65

# Above the threshold, fan out across up to this many jobs, balanced by the
# recorded per-file durations. The target is serial junit-time weight per
# bucket, not wall time (calibrated with the conftest compile cap); it
# sizes the bucket count for small subsets.
INTEGRATION_TESTS_SPLIT_THRESHOLD = 10
# Full-run buckets, each saving one integration ccache slice
INTEGRATION_TESTS_SPLIT_BUCKETS = 5
INTEGRATION_TESTS_TARGET_BUCKET_WEIGHT = 360.0

# aioesphomeapi (requirements.txt), the pytest stack (requirements_test.txt)
# and the native host build backend every test compiles with; a change to
# any runs the full matrix
INTEGRATION_TESTS_TRIGGER_FILES = frozenset(
    {
        "requirements.txt",
        "requirements_test.txt",
        "esphome/arduino/library.py",
        "esphome/build_gen/build_tool.py",
        "esphome/build_gen/host.py",
        "esphome/build_helpers/ccache.py",
        "esphome/build_helpers/idedata.py",
        "esphome/build_helpers/native.py",
        "esphome/build_helpers/ninja.py",
        "esphome/build_helpers/ninja_gen.py",
        "esphome/build_helpers/tools_cache.py",
        "esphome/framework_helpers.py",
        "esphome/host/toolchain.py",
        "esphome/platformio/library.py",
        # Moves tests between ccache slices; the full run saves the new layout
        INTEGRATION_TEST_DURATIONS_FILE,
    }
)


def _full_run_layout(
    files: list[str], weights: dict[str, float], recorded: set[str]
) -> list[list[str]]:
    """The full run's buckets; bucket i saves ccache slice i.

    Recorded files go first, so a test file a pull request adds cannot move
    them to another slice; recorded files a pull request deletes stay in as
    placeholders for the same reason.
    """
    total = sum(weights[f] for f in files)
    count = max(
        1,
        min(
            INTEGRATION_TESTS_SPLIT_BUCKETS,
            math.ceil(total / INTEGRATION_TESTS_TARGET_BUCKET_WEIGHT),
        ),
    )
    parts = lpt_partition([f for f in files if f in recorded], weights, count)
    parts = lpt_partition(
        [f for f in files if f not in recorded], weights, count, groups=parts
    )
    return [sorted(part) for part in parts]


def _compute_integration_test_buckets(
    integration_run_all: bool,
    integration_test_files: list[str],
) -> tuple[bool, list[dict[str, Any]]]:
    """Compute (run_integration, buckets) from the determine_integration_tests result.

    Pure function for unit testing — no I/O beyond reading the integration test
    files and their recorded durations.

    `buckets` is a list of `{name, tests, slice}` dicts. `tests` is a JSON-friendly
    list of file paths so the workflow can build a bash array via jq, avoiding
    shell word-splitting / glob hazards. `slice` is the full-run bucket whose
    ccache slice the job restores.
    """
    all_files = all_integration_test_files()
    files = all_files if integration_run_all else sorted(integration_test_files)

    # Empty list (e.g. run_all expansion with no files on disk) would otherwise
    # cause the workflow to invoke pytest with no path argument and collect
    # tests outside tests/integration/. Suppress the run instead.
    if not files:
        return False, []

    durations = load_integration_durations()
    # Unrecorded files weigh the recording's median; with no recording a file
    # weighs a whole bucket, which keeps the full fan-out
    default = (
        statistics.median(durations.values())
        if durations
        else INTEGRATION_TESTS_TARGET_BUCKET_WEIGHT
    )
    weights = {f: durations.get(f, default) for f in {*all_files, *durations}}
    layout = _full_run_layout(sorted(weights), weights, set(durations))
    slice_of = {f: i for i, part in enumerate(layout) for f in part}
    by_slice: dict[int, list[str]] = {}
    for f in files:
        by_slice.setdefault(slice_of[f], []).append(f)

    if not integration_run_all and len(files) <= INTEGRATION_TESTS_SPLIT_THRESHOLD:
        # One job, restoring the slice that holds most of its test time
        heaviest = max(
            sorted(by_slice), key=lambda i: sum(weights[f] for f in by_slice[i])
        )
        groups = [(heaviest, files)]
    else:
        # A subset of a full-run bucket is never heavier than the bucket
        groups = sorted(by_slice.items())
    return True, [
        {"name": f"{n + 1}/{len(groups)}", "tests": tests, "slice": slice_index}
        for n, (slice_index, tests) in enumerate(groups)
    ]


class Platform(StrEnum):
    """Platform identifiers for memory impact analysis."""

    ESP8266_ARD = "esp8266-ard"
    ESP32_IDF = "esp32-idf"
    ESP32_C3_IDF = "esp32-c3-idf"
    ESP32_C6_IDF = "esp32-c6-idf"
    ESP32_S2_IDF = "esp32-s2-idf"
    ESP32_S3_IDF = "esp32-s3-idf"
    BK72XX_ARD = "bk72xx-ard"  # LibreTiny BK7231N
    RTL87XX_ARD = "rtl87xx-ard"  # LibreTiny RTL8720x
    LN882X_ARD = "ln882x-ard"  # LibreTiny LN882x
    RP2040_ARD = "rp2040-ard"  # RP2 family, RP2040 chip (Pico / Pico W)
    RP2350_ARD = "rp2350-ard"  # RP2 family, RP2350 chip (Pico 2 / Pico 2 W)
    NRF52_ZEPHYR = "nrf52-adafruit"  # Nordic nRF52 (Zephyr)


# Memory impact analysis constants
MEMORY_IMPACT_FALLBACK_COMPONENT = "api"  # Representative component for core changes
MEMORY_IMPACT_FALLBACK_PLATFORM = Platform.ESP32_IDF  # Most representative platform
MEMORY_IMPACT_MAX_COMPONENTS = 40  # Max components before results become nonsensical

# Platform preference order for memory impact analysis
# This order is used when no platform-specific hints are detected from filenames
# Priority rationale:
# 1. ESP32-C6 IDF - Newest platform, supports Thread/Zigbee
# 2. ESP8266 Arduino - Most memory constrained (best for detecting memory impact),
#                      fastest build times, most sensitive to code size changes
# 3. ESP32 IDF - Primary ESP32 platform, most representative of modern ESPHome
# 4-6. Other ESP32 variants - Less commonly used but still supported
# 7-9. LibreTiny platforms (BK72XX, RTL87XX, LN882X) - good for detecting LibreTiny-specific changes
# 10. RP2040 - Raspberry Pi Pico platform
# 11. nRF52 - Nordic nRF52 with Zephyr (good for detecting Zephyr-specific changes)
MEMORY_IMPACT_PLATFORM_PREFERENCE = [
    Platform.ESP32_C6_IDF,  # ESP32-C6 IDF (newest, supports Thread/Zigbee)
    Platform.ESP8266_ARD,  # ESP8266 Arduino (most memory constrained, fastest builds)
    Platform.ESP32_IDF,  # ESP32 IDF platform (primary ESP32 platform, most representative)
    Platform.ESP32_C3_IDF,  # ESP32-C3 IDF
    Platform.ESP32_S2_IDF,  # ESP32-S2 IDF
    Platform.ESP32_S3_IDF,  # ESP32-S3 IDF
    Platform.BK72XX_ARD,  # LibreTiny BK7231N
    Platform.RTL87XX_ARD,  # LibreTiny RTL8720x
    Platform.LN882X_ARD,  # LibreTiny LN882x
    Platform.RP2040_ARD,  # Raspberry Pi Pico (RP2040)
    Platform.RP2350_ARD,  # Raspberry Pi Pico 2 (RP2350)
    Platform.NRF52_ZEPHYR,  # Nordic nRF52 (Zephyr)
]


def determine_integration_tests(branch: str | None = None) -> tuple[bool, list[str]]:
    """Determine which integration tests should run based on changed files.

    This function is used by the CI workflow to intelligently skip or filter
    integration tests, saving significant CI time and resources.

    Returns (run_all=True, []) when ANY of the following conditions are met:

    1. Core C++ files changed (esphome/core/*)
       - Any .cpp, .h, .tcc files in the core directory
       - These files contain fundamental functionality used throughout ESPHome

    2. Core Python files changed (esphome/core/*.py)
       - Only .py files in the esphome/core/ directory
       - These are core Python files that affect the entire system

    3. Integration test infrastructure files changed
       - conftest.py, types.py, const.py, entity_utils.py, state_utils.py, etc.

    4. A file in INTEGRATION_TESTS_TRIGGER_FILES changed
       - The dependency pins and the host build backend affect every test

    Returns (run_all=False, [test_files...]) when:

    5. Specific integration test files changed
       - Only those specific test files are returned

    6. Components used by integration tests (or their dependencies) changed
       - Only test files whose fixtures use the changed components are returned

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        Tuple of (run_all, test_files) where:
        - run_all: True if all integration tests should run
        - test_files: List of specific test file paths to run (empty if run_all
          is True, or if no tests need to run)
    """
    files = changed_files(branch)

    if core_changed(files):
        # If any core files changed, run all integration tests
        return (True, [])

    if any(f in INTEGRATION_TESTS_TRIGGER_FILES for f in files):
        return (True, [])

    # If infrastructure Python files changed (conftest, utils, etc.), run all tests
    # Excludes test files (test_*.py), fixtures, and non-Python files (README.md)
    if any(
        f.startswith(INTEGRATION_TESTS_PATH)
        and f.endswith(".py")
        and not f.startswith(f"{INTEGRATION_TESTS_PATH}test_")
        and "/fixtures/" not in f
        for f in files
    ):
        return (True, [])

    # Collect specific test files that need to run
    test_files: set[str] = set()
    fixture_to_test_files = get_fixture_to_test_files()

    for f in files:
        if f.startswith(f"{INTEGRATION_TESTS_PATH}test_") and f.endswith(".py"):
            # A deleted test file is in the diff too; pytest given a missing path
            # collects nothing at all, so it must not reach a bucket
            if (Path(root_path) / f).is_file():
                test_files.add(f)
        elif f.startswith(f"{INTEGRATION_TESTS_PATH}fixtures/"):
            if f.endswith(".yaml"):
                # Fixture YAML changed - add corresponding test file(s)
                test_files.update(fixture_to_test_files.get(Path(f).stem, ()))
            else:
                # Non-YAML fixture file changed (e.g., external_components/)
                # Run all tests since we can't determine which tests are affected
                return (True, [])

    # Find test files whose fixtures use any of the changed components
    changed_component_set = {
        component for file in files if (component := get_component_from_path(file))
    }
    if changed_component_set:
        test_files.update(
            get_integration_test_files_for_components(changed_component_set)
        )

    if test_files:
        return (False, sorted(test_files))

    return (False, [])


@cache
def _is_clang_tidy_full_scan(branch: str | None = None) -> bool:
    """Check if a clang-tidy-relevant config file changed (requires full scan).

    A change to a file that affects clang-tidy globally can surface warnings in
    source files the PR didn't touch, so the entire codebase must be re-scanned.

    Returns:
        True if full scan is needed, False otherwise.
    """
    for file in changed_files(branch):
        if file in CLANG_TIDY_GLOBAL_FILES:
            return True
        # Root-level sdkconfig.defaults and per-target sdkconfig.defaults.<target>
        if "/" not in file and file.startswith(SDKCONFIG_DEFAULTS_PREFIX):
            return True
    return False


def should_run_clang_tidy(branch: str | None = None) -> bool:
    """Determine if clang-tidy should run based on changed files.

    This function is used by the CI workflow to intelligently skip clang-tidy checks when they're
    not needed, saving significant CI time and resources.

    Clang-tidy will run when ANY of the following conditions are met:

    1. A clang-tidy-relevant config file changed (full scan needed)
       - Any file in CLANG_TIDY_GLOBAL_FILES (.clang-tidy, platformio.ini,
         requirements_dev.txt, esphome/idf_component.yml) or a root-level
         sdkconfig.defaults* file
       - These affect clang-tidy results globally, so all code must be re-checked
         to ensure it still complies

    2. Any C++ source files changed
       - Any file with C++ extensions: .cpp, .h, .hpp, .cc, .cxx, .c, .tcc
       - Includes files anywhere in the repository, not just in esphome/
       - This ensures all C++ code is checked, including tests, examples, etc.
       - Examples: esphome/core/component.cpp, tests/custom/my_component.h

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if clang-tidy should run, False otherwise.
    """
    # First check if a clang-tidy-relevant config file changed (full scan needed)
    if _is_clang_tidy_full_scan(branch):
        return True

    return _any_changed_file_endswith(branch, CPP_FILE_EXTENSIONS)


def count_changed_cpp_files(branch: str | None = None) -> int:
    """Count the number of changed C++ files.

    This is used to determine whether to split clang-tidy jobs or run them as a single job.
    For PRs with < 65 changed C++ files, running a single job is faster than splitting.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        Number of changed C++ files.
    """
    files = changed_files(branch)
    return sum(1 for file in files if file.endswith(CPP_FILE_EXTENSIONS))


def should_run_clang_format(branch: str | None = None) -> bool:
    """Determine if clang-format should run based on changed files.

    This function is used by the CI workflow to skip clang-format checks when no C++ files
    have changed, saving CI time and resources.

    Clang-format will run when any C++ source files have changed.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if clang-format should run, False otherwise.
    """
    return _any_changed_file_endswith(branch, CPP_FILE_EXTENSIONS)


# Linter pins, dependencies and linter config can change findings without a .py change.
PYTHON_LINTERS_TRIGGER_FILES = frozenset(
    {
        "requirements.txt",
        "requirements_test.txt",
        "pyproject.toml",
    }
)


def should_run_python_linters(branch: str | None = None) -> bool:
    """Determine if the pylint and ty jobs should run based on changed files.

    The CI workflow skips pylint and ty unless a Python file or a file in
    PYTHON_LINTERS_TRIGGER_FILES has changed. ruff and pyupgrade run in
    lint-format, which this flag does not gate.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if pylint and ty should run, False otherwise.
    """
    return any(
        file.endswith(PYTHON_FILE_EXTENSIONS) or file in PYTHON_LINTERS_TRIGGER_FILES
        for file in changed_files(branch)
    )


# Files outside esphome/**/*.py whose changes can affect `import esphome.__main__`
# cost. requirements.txt / pyproject.toml change the dependency graph pulled in
# by top-level imports; check_import_time.py itself changes the check's behavior.
IMPORT_TIME_TRIGGER_FILES = frozenset(
    {
        "requirements.txt",
        "requirements_dev.txt",
        "requirements_test.txt",
        "pyproject.toml",
        "script/check_import_time.py",
        "script/import_time_budget.json",
    }
)


def should_run_import_time(branch: str | None = None) -> bool:
    """Determine if the `import esphome.__main__` time regression check should run.

    Runs when any Python file under `esphome/` changes (those modules are
    loaded transitively from `esphome.__main__`), when dependency
    declarations change, or when the check script/budget itself changes.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if the import-time check should run, False otherwise.
    """
    for file in changed_files(branch):
        if file.startswith("esphome/") and file.endswith(PYTHON_FILE_EXTENSIONS):
            return True
        if file in IMPORT_TIME_TRIGGER_FILES:
            return True
    return False


# Inputs of the generated ESP32 and RP2 board lists
BOARD_LIST_TRIGGER_FILES = frozenset(
    {
        "script/generate-esp32-boards.py",
        "script/generate-rp2-boards.py",
    }
)
BOARD_LIST_TRIGGER_PREFIXES = (
    "esphome/components/esp32/",
    "esphome/components/rp2/",
)


def should_run_board_lists(branch: str | None = None) -> bool:
    """Determine if the generated ESP32 and RP2 board lists should be checked.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if the board list checks should run, False otherwise.
    """
    return _path_or_file_trigger(
        changed_files(branch), BOARD_LIST_TRIGGER_FILES, BOARD_LIST_TRIGGER_PREFIXES
    )


# Files outside esphome/**/*.py whose changes can affect the downstream
# device-builder build. requirements.txt / pyproject.toml change the runtime
# dependency graph that device-builder picks up when it installs esphome.
DEVICE_BUILDER_TRIGGER_FILES = frozenset(
    {
        "requirements.txt",
        "pyproject.toml",
    }
)


def should_run_device_builder(branch: str | None = None) -> bool:
    """Determine if downstream esphome/device-builder tests should run.

    device-builder imports esphome as a library, so whenever the importable
    Python surface, the runtime dependencies, or any non-C++ file packaged
    with esphome (pyproject.toml has ``include-package-data = true``, so
    things like esphome/idf_component.yml ship and can affect installs)
    changes we re-run its test suite against the PR's code to catch
    breakage we'd otherwise only see after a release.

    Skipped on beta/release branches: those branches typically lag behind
    device-builder@main, so a new device-builder API dependency would
    falsely fail the run without reflecting any problem in the PR itself.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if the device-builder downstream tests should run, False otherwise.
    """
    target_branch = get_target_branch()
    if target_branch and (target_branch.startswith(("release", "beta"))):
        return False

    for file in changed_files(branch):
        if file in DEVICE_BUILDER_TRIGGER_FILES:
            return True
        # Anything under esphome/ that isn't C++ source can change the
        # importable / packaged surface device-builder consumes
        # (Python sources, packaged YAML/JSON like idf_component.yml,
        # etc.). C++ files only affect compiled firmware, not the
        # Python install device-builder pulls in.
        if file.startswith("esphome/") and not file.endswith(CPP_FILE_EXTENSIONS):
            return True
    return False


# Components tested by the PlatformIO compile-test job. This is the
# single source of truth: the workflow reads the comma-joined list from the
# `esp32-platformio-components` output of `determine-jobs` and uses it as the
# `TEST_COMPONENTS` env on the `test-esp32-platformio` job.
ESP32_PLATFORMIO_TEST_COMPONENTS = frozenset(
    {
        "esp32",
        "api",
        "heatpumpir",
        "bme280_i2c",
        "bh1750",
        "aht10",
        "esp32_ble",
        "esp32_ble_beacon",
        "esp32_ble_client",
        "esp32_ble_server",
        "esp32_ble_tracker",
        "ble_client",
        "ble_presence",
        "ble_rssi",
        "ble_scanner",
    }
)

# Shared by every toolchain smoke-test job: the base config and the bus
# packages each generated build includes
_SMOKE_HARNESS_TRIGGER_PATH_PREFIXES = ("tests/test_build_components/",)

# Path prefixes whose changes always trigger the PlatformIO compile tests
# (the esp32 job and the Windows legs): anything under esphome/platformio/,
# the PlatformIO runner / toolchain that drives every PlatformIO build. The
# esp32 platform component is already in ESP32_PLATFORMIO_TEST_COMPONENTS, so
# its changes are covered by the normal component-narrowing path.
PLATFORMIO_TRIGGER_PATH_PREFIXES = (
    "esphome/platformio/",
    *_SMOKE_HARNESS_TRIGGER_PATH_PREFIXES,
)

# Shared by every toolchain smoke-test job: the harness it invokes and the
# workflow that defines it
_SMOKE_HARNESS_TRIGGER_FILES = frozenset(
    {
        "script/test_build_components.py",
        ".github/workflows/ci.yml",
    }
)

# Standalone files that, when changed, trigger the PlatformIO compile tests
PLATFORMIO_TRIGGER_FILES = _SMOKE_HARNESS_TRIGGER_FILES | {
    # The PlatformIO build generator
    "esphome/build_gen/platformio.py",
    # Decides which platforms take the pch script in esphome/platformio/,
    # and the module that parses its switch and the ccache settings
    "esphome/build_helpers/pch.py",
    "esphome/build_helpers/ccache.py",
}


def _path_or_file_trigger(
    files: list[str],
    trigger_files: frozenset[str],
    trigger_prefixes: tuple[str, ...],
) -> bool:
    """Whether any changed file matches the given infrastructure triggers."""
    return any(
        file in trigger_files or file.startswith(trigger_prefixes) for file in files
    )


@cache
def _cached_components_closure(files: tuple[str, ...]) -> frozenset[str]:
    """Dependency closure of the changed components; cached because the
    walk is expensive and every smoke-test job asks for the same list."""
    component_files = [f for f in files if filter_component_and_test_files(f)]
    return frozenset(get_components_with_dependencies(component_files, True))


def _esp32_platformio_path_or_file_trigger(files: list[str]) -> bool:
    """Whether any changed file is a PlatformIO infrastructure / harness trigger."""
    return _path_or_file_trigger(
        files, PLATFORMIO_TRIGGER_FILES, PLATFORMIO_TRIGGER_PATH_PREFIXES
    )


# Checks the native ESP-IDF build in CI but does not shape it, so it is kept
# out of ESP_IDF_INFRA_TRIGGER_FILES (hashed into the clang-tidy cache key).
_ESP_IDF_CHECK_TRIGGER_FILES = frozenset({"script/check_idf_py_equivalence.py"})


def _esp_idf_infra_changed(files: list[str]) -> bool:
    """Whether any changed file is ESP-IDF build/runner infrastructure."""
    return _path_or_file_trigger(
        files,
        ESP_IDF_INFRA_TRIGGER_FILES | _ESP_IDF_CHECK_TRIGGER_FILES,
        ESP_IDF_INFRA_TRIGGER_PATH_PREFIXES,
    )


def esp32_platformio_components_to_test(branch: str | None = None) -> list[str]:
    """Subset of ``ESP32_PLATFORMIO_TEST_COMPONENTS`` the job needs to compile.

    The job builds components with the PlatformIO toolchain. When only a
    specific component (or something it depends on) changed, there's no
    value in re-building every other unrelated component in the test list --
    the regular ``component-test`` matrix already covers them via the
    default toolchain. So we narrow to the intersection of
    ``ESP32_PLATFORMIO_TEST_COMPONENTS`` and the changed-component dependency
    closure.

    Returns the full list (sorted) when we can't safely narrow:

    1. Core C++/Python files changed (``esphome/core/*``).
    2. PlatformIO infrastructure changed (``esphome/platformio/*`` or
       ``esphome/build_gen/platformio.py``).
    3. The test harness or workflow itself changed
       (``script/test_build_components.py``, ``.github/workflows/ci.yml``).

    Otherwise returns the intersection (sorted), which may be empty -- an
    empty list signals the job should be skipped.

    The dependency closure is derived from ``files`` via
    ``get_components_with_dependencies()`` (the same primitive ``main()``
    uses) so the result honors ``branch``. ``get_changed_components()``
    is deliberately not used here: it re-invokes ``changed_files()`` with
    its own default branch, which would silently ignore our ``branch``
    argument.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        Sorted list of component names to compile.
    """
    return _toolchain_components_to_test(
        branch, ESP32_PLATFORMIO_TEST_COMPONENTS, _esp32_platformio_path_or_file_trigger
    )


def _toolchain_components_to_test(
    branch: str | None,
    test_set: frozenset[str],
    infra_trigger: Callable[[list[str]], bool],
) -> list[str]:
    """The shared narrowing rule for the per-toolchain smoke-test jobs."""
    files = changed_files(branch)

    if core_changed(files) or infra_trigger(files):
        return sorted(test_set)

    return sorted(test_set & _cached_components_closure(tuple(files)))


def should_run_esp32_platformio(branch: str | None = None) -> bool:
    """Determine if the `test-esp32-platformio` compile-test job should run.

    Runs whenever ``esp32_platformio_components_to_test()`` returns a non-empty
    list. Skipping the job on unrelated Python-only PRs avoids ~5 min of
    CI per PR (worse on cold caches). The regular ``component-test``
    matrix still exercises the same components through the default
    toolchain when those components change.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if the PlatformIO compile test should run, False otherwise.
    """
    return bool(esp32_platformio_components_to_test(branch))


# The `--toolchain arduino` smoke-test set: covers the core, the bundled and
# converted registry libraries, and the waveform path.
ESP8266_NATIVE_TEST_COMPONENTS = frozenset(
    {
        "esp8266",
        "api",
        "web_server",
        "captive_portal",
        "mqtt",
        "esp8266_pwm",
        "neopixelbus",
        "bme280_i2c",
        "uart",
    }
)

# Infrastructure whose changes always trigger the native ESP8266
# compile test
ESP8266_NATIVE_TRIGGER_PATH_PREFIXES = (
    "esphome/arduino8266/",
    "esphome/arduino/",
    "esphome/build_helpers/",
    *_SMOKE_HARNESS_TRIGGER_PATH_PREFIXES,
)
# Shared library-conversion modules every native build imports; espidf-only
# infra (build_gen/espidf.py) deliberately stays out of the esp8266 set.
_NATIVE_SHARED_TRIGGER_FILES = frozenset(
    {
        "esphome/framework_helpers.py",
        "esphome/platformio/library.py",
        "esphome/platformio/extra_script.py",
    }
)
# Tripwire: the shared modules must stay in the ESP-IDF trigger set too
# (now defined in clang_tidy_hash), or its smoke test silently skips them
assert _NATIVE_SHARED_TRIGGER_FILES <= ESP_IDF_INFRA_TRIGGER_FILES
ESP8266_NATIVE_TRIGGER_FILES = (
    _NATIVE_SHARED_TRIGGER_FILES
    | _SMOKE_HARNESS_TRIGGER_FILES
    | {
        "esphome/build_gen/arduino8266.py",
        "esphome/build_gen/build_tool.py",
        "esphome/components/esp8266/build_surgery.py",
        "esphome/components/esp8266/boards.py",
        "esphome/platformio/registry.py",
        # esp8266/__init__.py imports copy_ccache_script from it
        "esphome/platformio/toolchain.py",
        ".github/actions/cache-arduino8266/action.yml",
    }
)


def _esp8266_native_path_or_file_trigger(files: list[str]) -> bool:
    """Whether any changed file is native-ESP8266 infrastructure / harness."""
    # base_python_changed covers the top-level esphome/*.py modules the
    # native backend imports directly (framework_helpers, helpers, writer,
    # __main__); without it a change there would silently skip this job.
    # base_python_changed is deliberately broad (any top-level esphome/*.py)
    # as belt-and-braces while the backend is new; narrow it to the modules
    # the backend imports once the toolchain has soaked a few releases
    return base_python_changed(files) or _path_or_file_trigger(
        files, ESP8266_NATIVE_TRIGGER_FILES, ESP8266_NATIVE_TRIGGER_PATH_PREFIXES
    )


def esp8266_native_components_to_test(branch: str | None = None) -> list[str]:
    """The smoke set on a native-build change, nothing otherwise.

    Unlike the esp32 PlatformIO job, this one does not narrow to the changed
    components: the component matrix already compiles every esp8266 fixture
    with this toolchain, so the only gap left is a change to the native build
    itself that brings no component along.
    """
    files = changed_files(branch)
    if core_changed(files) or _esp8266_native_path_or_file_trigger(files):
        return sorted(ESP8266_NATIVE_TEST_COMPONENTS)
    return []


# The Windows compile legs: one base config per build path ESPHome ships on
# Windows, each compiled on a windows-latest runner. "trigger" names the
# change that schedules the leg (core changes schedule every leg). Every leg
# runs with the ccache ESPHome Desktop bundles on PATH; "also_without_ccache"
# adds a second run without one, as a pip install has it. ci.yml reads the
# other fields: idf_target narrows the ESP-IDF toolchain install to one chip.
WINDOWS_BUILD_LEGS: tuple[dict[str, str | bool], ...] = (
    {
        "target": "esp8266-ard",
        "toolchain": "arduino",
        "component": "web_server",
        "trigger": "esp8266",
        "also_without_ccache": True,
    },
    {
        "target": "esp32-idf",
        "toolchain": "esp-idf",
        "component": "web_server",
        "idf_target": "esp32",
        "trigger": "esp32",
        "also_without_ccache": True,
    },
    {
        "target": "esp32-c3-idf",
        "toolchain": "esp-idf",
        "component": "uart",
        "idf_target": "esp32c3",
        "trigger": "esp32",
        "also_without_ccache": False,
    },
    {
        "target": "rp2040-ard",
        "toolchain": "platformio",
        "component": "api",
        "trigger": "platformio",
        "also_without_ccache": False,
    },
    {
        "target": "bk72xx-ard",
        "toolchain": "platformio",
        "component": "wifi",
        "trigger": "platformio",
        "also_without_ccache": False,
    },
    {
        "target": "nrf52-xiao-ble",
        "toolchain": "sdk-nrf",
        "component": "zephyr_ble_server",
        "trigger": "nrf52",
        "also_without_ccache": False,
    },
)

# The esp32 platform component drives the native ESP-IDF build, on top of
# the ESP-IDF infrastructure (ESP_IDF_INFRA_TRIGGER_PATH_PREFIXES)
WINDOWS_ESP32_TRIGGER_PATH_PREFIXES = (
    "esphome/components/esp32/",
    *_SMOKE_HARNESS_TRIGGER_PATH_PREFIXES,
)
# Platform code the PlatformIO legs build through, on top of the PlatformIO
# runner itself
WINDOWS_PLATFORMIO_TRIGGER_PATH_PREFIXES = (
    "esphome/components/rp2/",
    "esphome/components/libretiny/",
    "esphome/components/bk72xx/",
    *PLATFORMIO_TRIGGER_PATH_PREFIXES,
)
WINDOWS_NRF52_TRIGGER_PATH_PREFIXES = (
    "esphome/components/nrf52/",
    "esphome/components/zephyr/",
    "esphome/build_helpers/",
    *_SMOKE_HARNESS_TRIGGER_PATH_PREFIXES,
)
WINDOWS_NRF52_TRIGGER_FILES = (
    _NATIVE_SHARED_TRIGGER_FILES | _SMOKE_HARNESS_TRIGGER_FILES
)
# The PlatformIO runner places its ccache store through tools_cache.py
WINDOWS_PLATFORMIO_TRIGGER_FILES = PLATFORMIO_TRIGGER_FILES | {
    "esphome/build_helpers/tools_cache.py"
}
# The esp8266 platform component drives the native Arduino build; the Linux
# native job leaves it to the component matrix, which has no Windows leg
WINDOWS_ESP8266_TRIGGER_PATH_PREFIXES = ("esphome/components/esp8266/",)
# Shared by every build path on Windows: the modules that dispatch a build,
# the pinned dependencies (platformio among them), the action that sets up
# the job's Python, the leg list itself and the harness's own helpers. A
# change here runs every leg.
WINDOWS_ALL_LEGS_TRIGGER_FILES = frozenset(
    {
        "script/determine-jobs.py",
        "script/helpers.py",
        "script/analyze_component_buses.py",
        "script/merge_component_configs.py",
        "requirements.txt",
        "esphome/__main__.py",
        "esphome/writer.py",
        "esphome/helpers.py",
        "esphome/framework_helpers.py",
        ".github/actions/restore-python/action.yml",
    }
)


def _windows_leg_triggers(files: list[str]) -> set[str]:
    """The trigger names the changed files fire (see WINDOWS_BUILD_LEGS)."""
    triggers: set[str] = set()
    # Without the Linux job's base_python_changed: a top-level esphome/*.py
    # change runs every leg only through WINDOWS_ALL_LEGS_TRIGGER_FILES, so
    # the esp8266 legs follow the same rule as the others
    if _path_or_file_trigger(
        files, ESP8266_NATIVE_TRIGGER_FILES, ESP8266_NATIVE_TRIGGER_PATH_PREFIXES
    ) or _path_or_file_trigger(
        files, frozenset(), WINDOWS_ESP8266_TRIGGER_PATH_PREFIXES
    ):
        triggers.add("esp8266")
    if _esp_idf_infra_changed(files) or _path_or_file_trigger(
        files, _SMOKE_HARNESS_TRIGGER_FILES, WINDOWS_ESP32_TRIGGER_PATH_PREFIXES
    ):
        triggers.add("esp32")
    if _path_or_file_trigger(
        files,
        WINDOWS_PLATFORMIO_TRIGGER_FILES,
        WINDOWS_PLATFORMIO_TRIGGER_PATH_PREFIXES,
    ):
        triggers.add("platformio")
    if _path_or_file_trigger(
        files, WINDOWS_NRF52_TRIGGER_FILES, WINDOWS_NRF52_TRIGGER_PATH_PREFIXES
    ):
        triggers.add("nrf52")
    return triggers


def _windows_leg_entries(leg: dict[str, str | bool]) -> list[dict[str, str]]:
    """The matrix entries one leg expands to (two when it runs with and without ccache)."""
    base = {k: v for k, v in leg.items() if k not in ("trigger", "also_without_ccache")}
    ccache_values = ("1", "0") if leg["also_without_ccache"] else ("1",)
    return [{**base, "ccache": ccache} for ccache in ccache_values]


def windows_build_matrix(
    branch: str | None = None, force_all: bool = False
) -> list[dict[str, str]]:
    """The Windows compile legs this change needs, as ci.yml matrix entries.

    Like the other toolchain smoke tests this does not narrow to changed
    components: the component matrix compiles every fixture on Linux, and
    these legs only check that each build path still works on Windows. A
    leg runs when the build path it covers changed; a core change, or a
    change to what every build path shares, runs every leg.
    """
    if force_all:
        triggers = {str(leg["trigger"]) for leg in WINDOWS_BUILD_LEGS}
    else:
        files = changed_files(branch)
        if core_changed(files) or _path_or_file_trigger(
            files, WINDOWS_ALL_LEGS_TRIGGER_FILES, ()
        ):
            triggers = {str(leg["trigger"]) for leg in WINDOWS_BUILD_LEGS}
        else:
            triggers = _windows_leg_triggers(files)
    return [
        entry
        for leg in WINDOWS_BUILD_LEGS
        if leg["trigger"] in triggers
        for entry in _windows_leg_entries(leg)
    ]


# Files every C++ unit test build uses, besides esphome/core
CPP_UNIT_TEST_INFRASTRUCTURE_FILES = frozenset(
    {
        "script/build_helpers.py",
        "script/cpp_unit_test.py",
        "tests/components/main.cpp",
    }
)


def _cpp_unit_test_infra_changed(files: list[str]) -> bool:
    # A header directly in tests/components goes into every test build
    return any(
        f in CPP_UNIT_TEST_INFRASTRUCTURE_FILES
        or (
            f.startswith("tests/components/") and f.count("/") == 2 and f.endswith(".h")
        )
        for f in files
    )


def determine_cpp_unit_tests(
    branch: str | None = None,
) -> tuple[bool, list[str]]:
    """Determine if C++ unit tests should run based on changed files.

    This function is used by the CI workflow to skip C++ unit tests when
    no relevant files have changed, saving CI time and resources.

    C++ unit tests will run when any of the following conditions are met:

    1. Any core C++ or Python files changed (esphome/core/*), or the test
       build itself (build_helpers.py, cpp_unit_test.py, main.cpp or a shared
       header directly in tests/components/), in which case all cpp unit
       tests run.
    2. A test file for a component changed, which triggers tests for that
       component.
    3. The code for a component changed, which triggers tests for that
       component and all components that depend on it. Python files count
       too: a component's Python decides which sources and defines go into
       the host test build, so a Python-only change can break the link.

    Components without C++ test sources are dropped from the list, so the
    job is only scheduled when there is something to build.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        Tuple of (run_all, components) where:
        - run_all: True if all tests should run, False otherwise
        - components: List of specific components to test (empty if run_all)
    """
    files = changed_files(branch)
    if core_changed(files) or _cpp_unit_test_infra_changed(files):
        return (True, [])

    return (False, get_cpp_changed_components(files))


# Paths within tests/benchmarks/ that contain component benchmark files
BENCHMARKS_COMPONENTS_PATH = "tests/benchmarks/components"

# The Python benchmark that imports components; its COMPONENTS tuple says which ones
PYTHON_IMPORT_BENCHMARK_FILE = "tests/benchmarks/python/test_component_import_bench.py"

# Files that, when changed, should trigger benchmark runs
BENCHMARK_INFRASTRUCTURE_FILES = frozenset(
    {
        "script/cpp_benchmark.py",
        "script/build_helpers.py",
        "script/setup_codspeed_lib.py",
    }
)


def _benchmark_components_tuple(path: Path) -> frozenset[str]:
    """Return the benchmark file's ``COMPONENTS`` tuple.

    Raises when the file has none, so renaming it fails CI instead of quietly
    turning the trigger off.
    """
    for node in ast.parse(path.read_text(encoding="utf-8")).body:
        if isinstance(node, ast.Assign) and any(
            isinstance(t, ast.Name) and t.id == "COMPONENTS" for t in node.targets
        ):
            return frozenset(ast.literal_eval(node.value))
    raise RuntimeError(f"{PYTHON_IMPORT_BENCHMARK_FILE} has no COMPONENTS tuple")


# Imports the given components and prints every component whose module got loaded
_IMPORT_PROBE = (
    "import importlib, sys\n"
    "for c in sys.argv[1:]: importlib.import_module('esphome.components.' + c)\n"
    "print(*{n.split('.')[2] for n in sys.modules if n.startswith('esphome.components.')})"
)


def python_import_benchmarked_components() -> frozenset[str] | None:
    """Return the components loaded by importing the benchmark's ``COMPONENTS``.

    Imported in a fresh interpreter from the checkout, so the set is exactly what
    the benchmark times. None when the import fails.
    """
    path = Path(root_path) / PYTHON_IMPORT_BENCHMARK_FILE
    if not path.is_file():
        return frozenset()
    result = subprocess.run(
        [sys.executable, "-c", _IMPORT_PROBE, *_benchmark_components_tuple(path)],
        cwd=root_path,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        print(
            f"Benchmark import probe failed, running benchmarks:\n{result.stderr}",
            file=sys.stderr,
        )
        return None
    return frozenset(result.stdout.split())


def should_run_benchmarks(branch: str | None = None) -> bool:
    """Determine if benchmarks (C++ and Python) should run based on changed files.

    Benchmarks run when any of the following conditions are met:

    1. Core files changed (esphome/core/*, C++ or Python)
    2. Top-level Python files changed (esphome/*.py and esphome/*.pyi) —
       the Python benchmarks exercise config loading (config.py,
       yaml_util.py, ...), so a slowdown there is invisible unless the
       benchmarks job runs
    3. The host platform or logger changed (esphome/components/host/*,
       esphome/components/logger/*) — benchmarks are built and run on the host
       platform, so its ``millis()``/``micros()``/etc. affect every benchmark,
       and the core logger benchmarks run through logger
    4. A directly changed component has benchmark files (no dependency expansion)
    5. Benchmark infrastructure changed (tests/benchmarks/*, script/cpp_benchmark.py,
       script/build_helpers.py, script/setup_codspeed_lib.py)
    6. A Python file changed in a component that importing the Python import
       benchmark's ``COMPONENTS`` loads, even if it has no C++ benchmark

    Unlike unit tests, benchmarks do NOT expand to dependent components.
    Changing ``sensor`` does not trigger ``api`` benchmarks just because
    api depends on sensor.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if benchmarks should run, False otherwise.
    """
    files = changed_files(branch)
    if core_changed(files):
        return True

    # Top-level esphome/*.py modules are what the Python benchmarks in
    # tests/benchmarks/python/ exercise
    if base_python_changed(files):
        return True

    # Host platform supplies the runtime that benchmarks execute on, and the core
    # logger benchmarks (tests/benchmarks/core/bench_logger.cpp) run through logger
    if any(
        f.startswith(("esphome/components/host/", "esphome/components/logger/"))
        for f in files
    ):
        return True

    # Check if benchmark infrastructure changed
    if any(
        f.startswith("tests/benchmarks/") or f in BENCHMARK_INFRASTRUCTURE_FILES
        for f in files
    ):
        return True

    # The Python import benchmark times importing its components and what they pull
    # in, so their Python sources move its numbers even without a C++ benchmark.
    # A failed import runs the benchmarks rather than risk skipping them.
    changed_python = {
        get_component_from_path(f)
        for f in files
        if f.startswith(ESPHOME_COMPONENTS_PATH) and f.endswith(PYTHON_FILE_EXTENSIONS)
    }
    if changed_python:
        loaded = python_import_benchmarked_components()
        if loaded is None or changed_python & loaded:
            return True

    # Check if any directly changed component has benchmarks
    benchmarks_dir = Path(root_path) / BENCHMARKS_COMPONENTS_PATH
    if not benchmarks_dir.is_dir():
        return False
    benchmarked_components = {
        d.name
        for d in benchmarks_dir.iterdir()
        if d.is_dir() and (any(d.glob("*.cpp")) or any(d.glob("*.h")))
    }
    # Only direct changes — no dependency expansion
    return any(get_component_from_path(f) in benchmarked_components for f in files)


# Files / path patterns whose changes alone don't warrant running the
# unconditional CI jobs (`ci-custom`, `pytest`, `lint-format`).
# Single source of truth for what we treat as "CI-irrelevant" on
# pull_request events; ci.yml used to encode this in its own
# `pull_request.paths` filter, but that hid the required `CI Status`
# check on PRs that only touched these files (dependabot Action bumps,
# dependabot.yml edits, docker/ changes, etc.) and forced admin
# force-merges.
#
# ci.yml itself is deliberately *not* ignored — editing the CI workflow
# must still run CI. Workflows that have their own dedicated triggers
# (codeql.yml, ci-docker.yml, ...) are matched via the
# `.github/workflows/*.yml` prefix below and exclude ci.yml explicitly.
CI_IRRELEVANT_EXACT_FILES = frozenset(
    {
        ".yamllint",
        ".github/dependabot.yml",
    }
)


def _is_ci_irrelevant_path(path: str) -> bool:
    """Whether a single changed path is irrelevant to the unconditional CI jobs."""
    if path in CI_IRRELEVANT_EXACT_FILES:
        return True
    # docker/** — all descendants
    if path.startswith("docker/"):
        return True
    # .github/workflows/*.yml — top-level workflow files other than ci.yml
    # (ci.yml itself must still trigger full CI when edited).
    if path.startswith(".github/workflows/") and path.endswith(".yml"):
        if path == ".github/workflows/ci.yml":
            return False
        if "/" not in path[len(".github/workflows/") :]:
            return True
    # .github/actions/build-image/* — direct children only, matches the
    # single-star glob the workflow used to encode.
    if path.startswith(".github/actions/build-image/"):
        rest = path[len(".github/actions/build-image/") :]
        if rest and "/" not in rest:
            return True
    return False


def should_run_core_ci(branch: str | None = None) -> bool:
    """Determine if the unconditional CI jobs (ci-custom/pytest/lint-format) should run.

    Returns False only when every changed file is in the CI-irrelevant set
    above (see ``_is_ci_irrelevant_path``). Empty diffs return True so we
    never accidentally skip CI when the diff probe fails.

    Args:
        branch: Branch to compare against. If None, uses default.

    Returns:
        True if the unconditional CI jobs should run, False otherwise.
    """
    files = changed_files(branch)
    if not files:
        return True
    return any(not _is_ci_irrelevant_path(f) for f in files)


def _any_changed_file_endswith(branch: str | None, extensions: tuple[str, ...]) -> bool:
    """Check if a changed file ends with any of the specified extensions."""
    return any(file.endswith(extensions) for file in changed_files(branch))


@cache
def _component_has_tests(component: str) -> bool:
    """Check if a component has test files.

    Cached to avoid repeated filesystem operations for the same component.
    Validate files (validate.*.yaml) count -- they exercise schema validation
    in CI even though they are never compiled.

    Args:
        component: Component name to check

    Returns:
        True if the component has test or validate YAML files
    """
    return bool(
        get_component_test_files(component, all_variants=True, include_validate=True)
    )


def _component_change_is_validate_only(component: str, changed: list[str]) -> bool:
    """Return True if every changed file for this component is a validate.*.yaml.

    Used to decide whether a directly-changed component can skip the compile
    stage in CI. A component qualifies when:
    - at least one file under ``tests/components/<component>/`` changed, AND
    - no source file under ``esphome/components/<component>/`` changed, AND
    - every changed test file is a ``validate.*.yaml`` or
      ``validate-*.yaml`` (i.e. no regular ``test.*.yaml`` was touched).
    """
    test_prefix = f"tests/components/{component}/"
    src_prefix = f"esphome/components/{component}/"
    test_changes: list[Path] = []
    for path in changed:
        if path.startswith(src_prefix):
            return False
        if path.startswith(test_prefix):
            test_changes.append(Path(path))
    if not test_changes:
        return False
    return all(is_validate_only_file(p) for p in test_changes)


def _select_platform_by_preference(
    platforms: list[Platform] | set[Platform],
) -> Platform:
    """Select the most preferred platform from a list/set based on MEMORY_IMPACT_PLATFORM_PREFERENCE.

    Args:
        platforms: List or set of platforms to choose from

    Returns:
        The most preferred platform (earliest in MEMORY_IMPACT_PLATFORM_PREFERENCE)
    """
    return min(platforms, key=MEMORY_IMPACT_PLATFORM_PREFERENCE.index)


def _select_platform_by_count(
    platform_counts: Counter[Platform],
) -> Platform:
    """Select platform by count, using MEMORY_IMPACT_PLATFORM_PREFERENCE as tiebreaker.

    Args:
        platform_counts: Counter mapping platforms to their counts

    Returns:
        Platform with highest count, breaking ties by preference order
    """
    return min(
        platform_counts.keys(),
        key=lambda p: (
            -platform_counts[p],  # Negative to prefer higher counts
            MEMORY_IMPACT_PLATFORM_PREFERENCE.index(p),
        ),
    )


def _detect_platform_hint_from_filename(filename: str) -> Platform | None:
    """Detect platform hint from filename patterns.

    Detects platform-specific files using patterns like:
    - wifi_component_esp_idf.cpp, *_idf.h -> ESP32 IDF variants
    - wifi_component_esp8266.cpp, *_esp8266.h -> ESP8266_ARD
    - *_esp32*.cpp -> ESP32 IDF (generic)
    - *_libretiny.cpp, *_bk72*.* -> BK72XX (LibreTiny)
    - *_rtl87*.* -> RTL87XX (LibreTiny Realtek)
    - *_ln882*.* -> LN882X (LibreTiny Lightning)
    - *_rp2350*.*, *_pico2*.* -> RP2350_ARD (RP2 family, RP2350 chip)
    - *_rp2040*.*, *_pico*.* -> RP2040_ARD (RP2 family, RP2040 chip)

    Args:
        filename: File path to check

    Returns:
        Platform enum if a specific platform is detected, None otherwise
    """
    filename_lower = filename.lower()

    # ESP-IDF platforms (check specific variants first)
    if "esp_idf" in filename_lower or "_idf" in filename_lower:
        # Check for specific ESP32 variants
        if "c6" in filename_lower or "esp32c6" in filename_lower:
            return Platform.ESP32_C6_IDF
        if "c3" in filename_lower or "esp32c3" in filename_lower:
            return Platform.ESP32_C3_IDF
        if "s2" in filename_lower or "esp32s2" in filename_lower:
            return Platform.ESP32_S2_IDF
        if "s3" in filename_lower or "esp32s3" in filename_lower:
            return Platform.ESP32_S3_IDF
        # Default to ESP32 IDF for generic esp_idf files
        return Platform.ESP32_IDF

    # ESP8266 Arduino
    if "esp8266" in filename_lower:
        return Platform.ESP8266_ARD

    # Generic ESP32 (without _idf suffix, could be Arduino or shared code)
    # Prefer IDF as it's the modern platform
    if "esp32" in filename_lower:
        return Platform.ESP32_IDF

    # LibreTiny platforms (check specific variants before generic libretiny)
    # Check specific variants first to handle paths like libretiny/wifi_rtl87xx.cpp
    if "rtl87" in filename_lower:
        return Platform.RTL87XX_ARD
    if "ln882" in filename_lower:
        return Platform.LN882X_ARD
    if "libretiny" in filename_lower or "bk72" in filename_lower:
        return Platform.BK72XX_ARD

    # RP2 family (Raspberry Pi Pico): explicit chip names only. Family-
    # wide files (named ``_rp2.*``) are shared between RP2040 and RP2350
    # and intentionally don't preferentially route to either chip.
    # Check the RP2350 patterns first since ``pico2`` substring-matches
    # ``pico``.
    if "rp2350" in filename_lower or "pico2" in filename_lower:
        return Platform.RP2350_ARD
    if "rp2040" in filename_lower or "pico" in filename_lower:
        return Platform.RP2040_ARD

    # nRF52 / Zephyr
    if "nrf52" in filename_lower or "zephyr" in filename_lower:
        return Platform.NRF52_ZEPHYR

    return None


def detect_memory_impact_config(
    branch: str | None = None,
) -> dict[str, Any]:
    """Determine memory impact analysis configuration.

    Always runs memory impact analysis when there are changed components,
    building a merged configuration with all changed components (like
    test_build_components.py does) to get comprehensive memory analysis.

    When platform-specific files are detected (e.g., wifi_component_esp_idf.cpp),
    prefers that platform for testing to ensure the most relevant memory analysis.

    For core C++ file changes without component changes, runs a fallback
    analysis using a representative component to measure the impact.

    Args:
        branch: Branch to compare against

    Returns:
        Dictionary with memory impact analysis parameters:
        - should_run: "true" or "false"
        - components: list of component names to analyze
        - platform: platform name for the merged build
        - use_merged_config: "true" (always use merged config)
    """
    # Skip memory impact analysis for release* or beta* branches
    # These branches typically contain many merged changes from dev, and building
    # all components at once would produce nonsensical memory impact results.
    # Memory impact analysis is most useful for focused PRs targeting dev.
    target_branch = get_target_branch()
    if target_branch and (target_branch.startswith(("release", "beta"))):
        print(
            f"Memory impact: Skipping analysis for target branch {target_branch} "
            f"(would try to build all components at once, giving nonsensical results)",
            file=sys.stderr,
        )
        return {"should_run": "false"}

    # Get actually changed files (not dependencies)
    files = changed_files(branch)

    # Find all changed components (excluding core)
    # Also collect platform hints from platform-specific filenames
    changed_component_set: set[str] = set()
    has_core_cpp_changes = False
    platform_hints: list[Platform] = []

    for file in files:
        component = get_component_from_path(file)
        if component:
            # Add all changed components, including base bus components
            # Base bus components (uart, i2c, spi, etc.) should still be analyzed
            # when directly changed, even though they're also used as dependencies
            changed_component_set.add(component)
            # Check if this is a platform-specific file
            if platform_hint := _detect_platform_hint_from_filename(file):
                platform_hints.append(platform_hint)
        elif file.startswith("esphome/") and file.endswith(CPP_FILE_EXTENSIONS):
            # Core ESPHome C++ files changed (not component-specific)
            # Only C++ files affect memory usage
            has_core_cpp_changes = True

    # If no components changed but core C++ changed, test representative component
    force_fallback_platform = False
    if not changed_component_set and has_core_cpp_changes:
        print(
            f"Memory impact: No components changed, but core C++ files changed. "
            f"Testing {MEMORY_IMPACT_FALLBACK_COMPONENT} component on {MEMORY_IMPACT_FALLBACK_PLATFORM}.",
            file=sys.stderr,
        )
        changed_component_set.add(MEMORY_IMPACT_FALLBACK_COMPONENT)
        force_fallback_platform = True  # Use fallback platform (most representative)
    elif not changed_component_set:
        # No components and no core C++ changes
        return {"should_run": "false"}

    # Find components that have tests and collect their supported platforms
    components_with_tests: list[str] = []
    component_platforms_map: dict[
        str, set[Platform]
    ] = {}  # Track which platforms each component supports

    for component in sorted(changed_component_set):
        # Discover the platforms this component has BASE tests for, using the
        # same logic as the build runner (get_component_test_platforms wraps the
        # shared get_component_test_files + parse_test_filename helpers). Base
        # tests only: the memory impact CI build runs test_build_components.py
        # with --base-only, which compiles base test.<platform>.yaml files but
        # never variant test-<variant>.<platform>.yaml files. Counting
        # variant-only platforms here would let us select a platform the build
        # then has nothing to compile for, producing no memory output.
        available_platforms = {
            Platform(platform)
            for platform in get_component_test_platforms(component)
            if platform in MEMORY_IMPACT_PLATFORM_PREFERENCE
        }

        if not available_platforms:
            continue

        component_platforms_map[component] = available_platforms
        components_with_tests.append(component)

    # If no components have tests, don't run memory impact
    if not components_with_tests:
        return {"should_run": "false"}

    # Skip memory impact analysis if too many components changed
    # Building 40+ components at once produces nonsensical memory impact results
    # This typically happens with large refactorings or batch updates
    if len(components_with_tests) > MEMORY_IMPACT_MAX_COMPONENTS:
        print(
            f"Memory impact: Skipping analysis for {len(components_with_tests)} components "
            f"(limit is {MEMORY_IMPACT_MAX_COMPONENTS}, would give nonsensical results)",
            file=sys.stderr,
        )
        return {"should_run": "false"}

    # Find common platforms supported by ALL components
    # This ensures we can build all components together in a merged config
    common_platforms = set(MEMORY_IMPACT_PLATFORM_PREFERENCE)
    for platforms in component_platforms_map.values():
        common_platforms &= platforms

    # Select the most preferred platform from the common set
    # Priority order:
    # 1. Platform hints from filenames (e.g., wifi_component_esp_idf.cpp suggests ESP32_IDF)
    # 2. Core changes use fallback platform (most representative of codebase)
    # 3. Common platforms supported by all components
    # 4. Most commonly supported platform
    if platform_hints:
        # Use most common platform hint that's also supported by all components
        hint_counts = Counter(platform_hints)
        # Filter to only hints that are in common_platforms (if any common platforms exist)
        valid_hints = (
            [h for h in hint_counts if h in common_platforms]
            if common_platforms
            else list(hint_counts.keys())
        )
        if valid_hints:
            platform = _select_platform_by_count(
                Counter({p: hint_counts[p] for p in valid_hints})
            )
        elif common_platforms:
            # Hints exist but none match common platforms, use common platform logic
            platform = _select_platform_by_preference(common_platforms)
        else:
            # Use the most common hint even if it's not in common platforms
            platform = _select_platform_by_count(hint_counts)
    elif force_fallback_platform:
        platform = MEMORY_IMPACT_FALLBACK_PLATFORM
    elif common_platforms:
        # Pick the most preferred platform that all components support
        platform = _select_platform_by_preference(common_platforms)
    else:
        # No common platform - pick the most commonly supported platform
        # Count how many components support each platform
        platform_counts = Counter(
            p for platforms in component_platforms_map.values() for p in platforms
        )
        platform = _select_platform_by_count(platform_counts)

    # Keep only components that have a base test on the selected platform.
    # The merged build runs test_build_components.py -t <platform> --base-only,
    # so a component without a base test.<platform>.yaml compiles nothing and
    # contributes no memory output. This also covers platform-specific
    # components (esp32, esp8266, etc.), which only have tests on their own
    # platform. When components don't share a common platform we build the
    # largest subset that does, dropping the rest.
    def components_supporting(target: Platform) -> list[str]:
        return [
            component
            for component in components_with_tests
            if target in component_platforms_map.get(component, set())
        ]

    compatible_components = components_supporting(platform)

    # A platform hint (or no-common-platform fallback) can pick a platform that
    # no changed component actually has a base test for, leaving nothing to
    # build. In that case fall back to the platform supported by the most
    # components. component_platforms_map is non-empty (guarded above) and every
    # value is a non-empty platform set (components with no supported platform
    # are skipped at discovery), so this always yields a buildable platform with
    # at least one compatible component.
    if not compatible_components:
        platform = _select_platform_by_count(
            Counter(
                p for platforms in component_platforms_map.values() for p in platforms
            )
        )
        compatible_components = components_supporting(platform)

    # Defensive backstop: unreachable given the invariant above, but guards
    # against a future regression in platform selection silently passing an
    # empty component list to the build.
    if not compatible_components:
        return {"should_run": "false"}

    # Log components dropped because they lack a base test on the selected
    # platform so partial-subset builds are visible in CI logs.
    dropped_components = [
        component
        for component in components_with_tests
        if component not in compatible_components
    ]
    if dropped_components:
        print(
            f"Memory impact: Dropping components without a base test on "
            f"{platform}: {dropped_components}",
            file=sys.stderr,
        )

    # Debug output
    print("Memory impact analysis:", file=sys.stderr)
    print(f"  Changed components: {sorted(changed_component_set)}", file=sys.stderr)
    print(f"  Components with tests: {components_with_tests}", file=sys.stderr)
    print(
        f"  Component platforms: {dict(sorted(component_platforms_map.items()))}",
        file=sys.stderr,
    )
    print(f"  Platform hints from filenames: {platform_hints}", file=sys.stderr)
    print(f"  Common platforms: {sorted(common_platforms)}", file=sys.stderr)
    print(f"  Selected platform: {platform}", file=sys.stderr)
    print(f"  Compatible components: {compatible_components}", file=sys.stderr)

    return {
        "should_run": "true",
        "components": compatible_components,
        "platform": platform,
        "use_merged_config": "true",
        "needs_arduino8266": platform.startswith("esp8266"),
    }


def main() -> None:
    """Main function that determines which CI jobs to run."""
    parser = argparse.ArgumentParser(
        description="Determine which CI jobs should run based on changed files"
    )
    parser.add_argument(
        "-b", "--branch", help="Branch to compare changed files against"
    )
    parser.add_argument(
        "--force-all",
        action="store_true",
        help=(
            "Force every job to run regardless of what changed. Used by CI "
            "when the ci-run-all label is applied to a PR (escape hatch for "
            "changes that need full-matrix validation but don't touch enough "
            "files to trigger it organically)."
        ),
    )
    args = parser.parse_args()

    # Determine what should run
    # core_ci gates the unconditional jobs in ci.yml (ci-custom, pytest,
    # lint-format). Non-pull_request events (push to dev/beta/release
    # and merge_group) always run them and the board list checks so behavior
    # like venv-cache saves on push to dev is preserved.
    event_name = os.environ.get("GITHUB_EVENT_NAME", "")
    run_all_ci = args.force_all or event_name != "pull_request"
    run_core_ci = run_all_ci or should_run_core_ci(args.branch)
    run_board_lists = run_all_ci or should_run_board_lists(args.branch)
    if args.force_all:
        integration_run_all, integration_test_files = True, []
        run_clang_tidy = True
        run_clang_format = True
        run_python_linters = True
        run_import_time = True
        run_device_builder = True
        esp32_platformio_components = sorted(ESP32_PLATFORMIO_TEST_COMPONENTS)
        run_esp32_platformio = True
        esp8266_native_components = sorted(ESP8266_NATIVE_TEST_COMPONENTS)
        run_esp8266_native = True
    else:
        integration_run_all, integration_test_files = determine_integration_tests(
            args.branch
        )
        run_clang_tidy = should_run_clang_tidy(args.branch)
        run_clang_format = should_run_clang_format(args.branch)
        run_python_linters = should_run_python_linters(args.branch)
        run_import_time = should_run_import_time(args.branch)
        run_device_builder = should_run_device_builder(args.branch)
        esp32_platformio_components = esp32_platformio_components_to_test(args.branch)
        run_esp32_platformio = bool(esp32_platformio_components)
        esp8266_native_components = esp8266_native_components_to_test(args.branch)
        run_esp8266_native = bool(esp8266_native_components)
    windows_build = windows_build_matrix(args.branch, force_all=args.force_all)
    run_integration, integration_test_buckets = _compute_integration_test_buckets(
        integration_run_all, integration_test_files
    )
    changed_cpp_file_count = count_changed_cpp_files(args.branch)

    # Get changed components
    # get_changed_components() returns:
    #   None: Core files changed (need full scan)
    #   []: No components changed
    #   [list]: Changed components (already includes dependencies)
    changed_components_result = get_changed_components()

    # Always analyze component files, even if core files changed
    # This is needed for component testing and memory impact analysis
    changed = changed_files(args.branch)
    component_files = [f for f in changed if filter_component_and_test_files(f)]

    directly_changed_components = get_components_with_dependencies(
        component_files, False
    )

    if changed_components_result is None:
        # Core files changed - will trigger full clang-tidy scan
        # But we still need to track changed components for testing and memory analysis
        changed_components = get_components_with_dependencies(component_files, True)
        is_core_change = True
    else:
        # Use the result from get_changed_components() which includes dependencies
        changed_components = changed_components_result
        is_core_change = False

    if args.force_all:
        # Force every component with tests into the CI matrix. Each disk entry
        # under tests/components/<name> is treated as a component; filtered
        # below by _component_has_tests so components without YAML tests are
        # still excluded.
        tests_root = Path(root_path) / ESPHOME_TESTS_COMPONENTS_PATH
        all_components = sorted(d.name for d in tests_root.iterdir() if d.is_dir())
        changed_components_with_tests = [
            component for component in all_components if _component_has_tests(component)
        ]
        # Treat as a core change so downstream logic (clang-tidy full scan,
        # dep expansion) sees the same world as when esphome/core/ changes.
        is_core_change = True
    else:
        # Filter to only components that have test files
        # Components without tests shouldn't generate CI test jobs
        changed_components_with_tests = [
            component
            for component in changed_components
            if _component_has_tests(component)
        ]

    # ESP-IDF build-gen/runner changed but no component pulled esp32 in: fold the
    # `esp32` component into the matrix so the default native-IDF build path is
    # still compiled on an infra-only PR. force_all/core already test everything,
    # so skip there. Runs grouped (not added to directly-changed).
    if (
        not is_core_change
        and _esp_idf_infra_changed(changed)
        and "esp32" not in changed_components_with_tests
        and _component_has_tests("esp32")
    ):
        changed_components_with_tests.append("esp32")

    # Get directly changed components with tests (for isolated testing)
    # These will be tested WITHOUT --testing-mode in CI to enable full validation
    # (pin conflicts, etc.) since they contain the actual changes being reviewed
    directly_changed_with_tests = {
        component
        for component in directly_changed_components
        if _component_has_tests(component)
    }

    # Get dependency-only components (for grouped testing)
    dependency_only_components = [
        component
        for component in changed_components_with_tests
        if component not in directly_changed_components
    ]

    # Components whose only changes are validate.*.yaml files can skip the
    # compile stage in CI -- their source and test fixtures didn't move, so
    # rebuilding firmware adds no signal. Only directly-changed components
    # qualify: a component pulled in transitively (because a dependency
    # changed) still needs the compile to catch regressions.
    validate_only_components = sorted(
        component
        for component in directly_changed_with_tests
        if _component_change_is_validate_only(component, changed)
    )

    # Detect components for memory impact analysis (merged config)
    memory_impact = detect_memory_impact_config(args.branch)

    # Determine clang-tidy mode based on actual files that will be checked
    is_full_scan = False
    if run_clang_tidy:
        # Full scan needed if: a clang-tidy-relevant config file changed OR
        # core files changed (is_core_change is forced True under --force-all)
        is_full_scan = _is_clang_tidy_full_scan(args.branch) or is_core_change

        if is_full_scan:
            # Full scan checks all files - always use split mode for efficiency
            clang_tidy_mode = "split"
            files_to_check_count = -1  # Sentinel value for "all files"
        else:
            # Targeted scan - calculate actual files that will be checked
            # This accounts for component dependencies, not just directly changed files
            if changed_components:
                # Count C++ files in all changed components (including dependencies)
                all_cpp_files = list(git_ls_files(["*.cpp"]).keys())
                component_set = set(changed_components)
                files_to_check_count = sum(
                    1
                    for f in all_cpp_files
                    if get_component_from_path(f) in component_set
                )
            else:
                # If no components changed, use the simple count of changed C++ files
                files_to_check_count = changed_cpp_file_count

            if files_to_check_count < CLANG_TIDY_SPLIT_THRESHOLD:
                clang_tidy_mode = "nosplit"
            else:
                clang_tidy_mode = "split"
    else:
        clang_tidy_mode = "disabled"
        files_to_check_count = 0

    # Build output
    # Determine which C++ unit tests to run
    if args.force_all:
        cpp_run_all, cpp_components = True, []
        run_benchmarks = True
    else:
        cpp_run_all, cpp_components = determine_cpp_unit_tests(args.branch)
        run_benchmarks = should_run_benchmarks(args.branch)

    # Split components into batches for CI testing
    # This intelligently groups components with similar bus configurations
    component_test_batches: list[dict[str, Any]] = []
    if changed_components_with_tests:
        tests_dir = Path(root_path) / ESPHOME_TESTS_COMPONENTS_PATH

        # For beta/release branches, group all components for faster CI
        # (no isolation, all components are groupable)
        target_branch = get_target_branch()
        is_release_branch = target_branch and (
            target_branch.startswith(("release", "beta"))
        )

        if is_release_branch:
            # For beta/release: Don't isolate any components - group everything
            # This allows components to be merged into single builds
            batch_directly_changed = set()  # Empty set - no isolation
        else:
            # Normal PR: only directly changed components are isolated
            batch_directly_changed = directly_changed_with_tests

        batches, _ = create_intelligent_batches(
            components=changed_components_with_tests,
            tests_dir=tests_dir,
            directly_changed=batch_directly_changed,
        )
        # Convert batches to CI matrix entries: the component list plus which
        # native toolchain installs the batch's test platforms need, so the
        # workflow only restores the matching multi-GB toolchain caches.
        # The idf.py check does not depend on the components, so it runs once
        # per workflow, in the first batch that compiles an esp32 test (a
        # validate-only component is never compiled).
        idf_py_check_assigned = False
        skip_compile = set(validate_only_components)
        for batch in batches:
            platforms: set[str] = set()
            compiled_platforms: set[str] = set()
            for component in batch:
                # Variants included: the compile stage builds them, so a
                # component tested only by test-<variant>.<platform>.yaml
                # still needs that platform's toolchain
                component_platforms = get_component_test_platforms(
                    component, base_only=False
                )
                platforms.update(component_platforms)
                if component not in skip_compile:
                    compiled_platforms.update(component_platforms)
            needs_idf = any(p.startswith("esp32") for p in platforms)
            check_idf_py = not idf_py_check_assigned and any(
                p.startswith("esp32") for p in compiled_platforms
            )
            idf_py_check_assigned |= check_idf_py
            component_test_batches.append(
                {
                    "components": " ".join(batch),
                    "needs_idf": needs_idf,
                    "check_idf_py": check_idf_py,
                    "needs_nrf": any(p.startswith("nrf52") for p in platforms),
                    "needs_arduino8266": any(
                        p.startswith("esp8266") for p in platforms
                    ),
                }
            )

    output: dict[str, Any] = {
        "core_ci": run_core_ci,
        "board_lists": run_board_lists,
        "integration_tests": run_integration,
        "integration_run_all": integration_run_all,
        "integration_test_buckets": integration_test_buckets,
        "clang_tidy": run_clang_tidy,
        "clang_tidy_mode": clang_tidy_mode,
        "clang_tidy_full_scan": is_full_scan,
        "clang_format": run_clang_format,
        "python_linters": run_python_linters,
        "import_time": run_import_time,
        "device_builder": run_device_builder,
        "esp32_platformio": run_esp32_platformio,
        "esp32_platformio_components": ",".join(esp32_platformio_components),
        "esp8266_native": run_esp8266_native,
        "esp8266_native_components": ",".join(esp8266_native_components),
        "windows_build_matrix": windows_build,
        "changed_components": changed_components,
        "changed_components_with_tests": changed_components_with_tests,
        "directly_changed_components_with_tests": list(directly_changed_with_tests),
        "dependency_only_components_with_tests": dependency_only_components,
        "component_test_count": len(changed_components_with_tests),
        "directly_changed_count": len(directly_changed_with_tests),
        "dependency_only_count": len(dependency_only_components),
        "changed_cpp_file_count": changed_cpp_file_count,
        "memory_impact": memory_impact,
        "cpp_unit_tests_run_all": cpp_run_all,
        "cpp_unit_tests_components": cpp_components,
        "component_test_batches": component_test_batches,
        "validate_only_components": validate_only_components,
        "benchmarks": run_benchmarks,
    }

    # Output as JSON
    print(json.dumps(output))


if __name__ == "__main__":
    main()
