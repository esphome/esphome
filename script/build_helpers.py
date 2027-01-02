"""Shared helpers for C++ unit test and benchmark build scripts."""

from __future__ import annotations

from collections.abc import Callable
import hashlib
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import traceback

from helpers import (
    BENCHMARK_YAML_FILENAME,
    get_all_dependencies,
    has_cpp_unit_tests,
    root_path as _root_path,
)
import yaml

# Ensure the repo root is on sys.path so that ``tests.testing_helpers`` and
# override ``__init__.py`` modules can ``from tests.testing_helpers import ...``.
if _root_path not in sys.path:
    sys.path.insert(0, _root_path)

from esphome.__main__ import command_compile, parse_args
from esphome.config import validate_config
from esphome.const import CONF_PLATFORM
from esphome.core import CORE
from esphome.host.toolchain import get_elf_path
from esphome.loader import get_component, get_platform
from tests.testing_helpers import ComponentManifestOverride, set_testing_manifest

# This must coincide with the version in /platformio.ini
PLATFORMIO_GOOGLE_TEST_LIB = "google/googletest@^1.15.2"

# Google Benchmark library for PlatformIO
# Format: name=repository_url (see esphome/core/config.py library parsing)
PLATFORMIO_GOOGLE_BENCHMARK_LIB = (
    "benchmark=https://github.com/google/benchmark.git#v1.9.1"
)

# Key names for the base config sections
ESPHOME_KEY = "esphome"
HOST_KEY = "host"
LOGGER_KEY = "logger"

# Exit codes
EXIT_OK = 0
EXIT_SKIPPED = 1
EXIT_COMPILE_ERROR = 2
EXIT_CONFIG_ERROR = 3
EXIT_NO_EXECUTABLE = 4
# A test folder with this name would be synced into src/esphome and swept away with the core tree
CORE_TREE_DIR = "esphome"


def hash_components(components: list[str]) -> str:
    """Create a short hash of component names for unique config naming."""
    key = ",".join(components)
    return hashlib.sha256(key.encode()).hexdigest()[:16]


def populate_dependency_config(
    config: dict,
    component_names: list[str],
    *,
    get_component_fn: Callable[[str], object | None] = get_component,
    register_platform_fn: Callable[[str], None] | None = None,
) -> None:
    """Populate ``config`` with empty entries for transitive dependencies.

    For every name in ``component_names``:

    * ``domain.platform`` form (e.g. ``sensor.gpio``) appends
      ``{platform: <name>}`` to ``config[domain]``, creating the list if needed.
    * Bare components are looked up via ``get_component_fn``. Target-platform
      components (``is_target_platform``, e.g. ``esp32``) are skipped entirely:
      a host build targets ``host``, so a foreign target platform's sources are
      guarded out and its schema must not run here (it would mutate global CORE
      state as a side effect). Platform components (``IS_PLATFORM_COMPONENT``)
      and ``MULTI_CONF`` components are initialised as ``[]`` so the sibling
      ``domain.platform`` branch can ``append`` into them. Everything else is
      populated by running the component's schema with ``{}`` so defaults exist;
      if the schema requires explicit input, an empty ``{}`` is used as a fallback.

    Platform components must always be a list here even when no
    ``domain.platform`` entry follows, because the ``domain.platform`` branch
    does ``config.setdefault(domain, []).append(...)`` and would crash on a
    leftover dict.
    """
    if register_platform_fn is None:
        register_platform_fn = CORE.testing_ensure_platform_registered
    for component_name in component_names:
        if "." in component_name:
            domain, component = component_name.split(".", maxsplit=1)
            domain_list = config.setdefault(domain, [])
            register_platform_fn(domain)
            domain_list.append({CONF_PLATFORM: component})
            continue
        # Skip "core" — it's a pseudo-component handled by the build
        # system, not a real loadable component (get_component returns None)
        component = get_component_fn(component_name)
        if component is None:
            continue
        # Skip target platforms (e.g. esp32): a host build targets `host`, so a
        # foreign target's sources are guarded out, and running its schema with
        # {} leaks global CORE state (esp32 pins CORE.toolchain to ESP-IDF),
        # crashing the host compile. See #17035.
        if component.is_target_platform:
            continue
        if component.multi_conf or component.is_platform_component:
            config.setdefault(component_name, [])
        elif component_name not in config:
            schema = component.config_schema
            try:
                config[component_name] = schema({}) if schema is not None else {}
            except Exception:  # noqa: BLE001
                # Schema requires explicit input we can't synthesize; fall
                # back to an empty mapping so subscripting at least returns
                # KeyError on missing keys rather than crashing on the
                # wrong type.
                config[component_name] = {}


def filter_components_with_files(components: list[str], tests_dir: Path) -> list[str]:
    """Filter out components that do not have .cpp or .h files in the tests dir.

    Args:
        components: List of component names to check
        tests_dir: Base directory containing component test/benchmark folders

    Returns:
        Filtered list of components that have test files
    """
    filtered_components: list[str] = []
    for component in components:
        if has_cpp_unit_tests(component, tests_dir):
            filtered_components.append(component)
        else:
            print(
                f"WARNING: No files found for component '{component}' in {tests_dir / component}, skipping.",
                file=sys.stderr,
            )
    return filtered_components


def get_platform_components(components: list[str], tests_dir: Path) -> list[str]:
    """Discover platform sub-components referenced by test directory structure.

    For each component, any sub-directory named after a platform domain
    (e.g. ``sensor``, ``binary_sensor``) is treated as a request to include
    that ``<domain>.<component>`` platform in the build.

    Args:
        components: List of component names to scan
        tests_dir: Base directory containing component test/benchmark folders

    Returns:
        List of ``"domain.component"`` strings
    """
    platform_components: list[str] = []
    for component in components:
        test_dir = tests_dir / component
        if not test_dir.is_dir():
            continue
        for domain_dir in test_dir.iterdir():
            if not domain_dir.is_dir():
                continue
            domain = domain_dir.name
            # "components" holds external components for the component's YAML tests
            if domain.startswith("__") or domain == "components":
                continue
            domain_module = get_component(domain)
            if domain_module is None or not domain_module.is_platform_component:
                raise ValueError(
                    f"Component '{component}' references non-existing or invalid domain '{domain}'"
                    f" in its directory structure. See ({tests_dir / component / domain})."
                )
            platform_components.append(f"{domain}.{component}")
    return platform_components


def load_component_yaml_configs(components: list[str], tests_dir: Path) -> dict:
    """Load and merge benchmark.yaml files from component directories.

    Each component directory may contain a ``benchmark.yaml`` file that
    declares additional ESPHome components needed for the build (e.g.
    ``api:``, ``sensor:``). These get merged into the base config before
    validation so that dependencies are properly resolved with defaults.

    The ``esphome:`` key is special: its sub-keys are merged into the
    existing esphome config (e.g. to add ``areas:`` or ``devices:``).
    A list, such as the entries of a platform component, is extended, so
    several directories can each add their own entries to one key.
    Keys already present in the base config (e.g. ``host:``, ``logger:``)
    are protected by ``setdefault`` in the caller.

    Args:
        components: List of component directory names
        tests_dir: Base directory containing component folders

    Returns:
        Merged dict of component configs to add to the base config
    """
    merged: dict = {}
    for component in components:
        yaml_path = tests_dir / component / BENCHMARK_YAML_FILENAME
        if not yaml_path.is_file():
            continue
        with yaml_path.open() as f:
            component_config = yaml.safe_load(f)
        if component_config and isinstance(component_config, dict):
            for key, value in component_config.items():
                if key == ESPHOME_KEY and isinstance(value, dict):
                    # Merge esphome sub-keys rather than replacing
                    esphome_extra = merged.setdefault(ESPHOME_KEY, {})
                    for sub_key, sub_value in value.items():
                        esphome_extra.setdefault(sub_key, sub_value)
                    continue
                if isinstance(value, list) and isinstance(merged.get(key), list):
                    merged[key] = merged[key] + value
                    continue
                merged.setdefault(key, value)
    return merged


def create_host_config(
    config_name: str,
    friendly_name: str,
    libraries: str | list[str],
    includes: list[str],
    build_flags: list[str],
) -> dict:
    """Create an ESPHome host configuration for C++ builds.

    Args:
        config_name: Unique name for this configuration
        friendly_name: Human-readable name
        libraries: PlatformIO library specification(s)
        includes: List of include folders for the build
        build_flags: Compiler/linker flags for the build

    Returns:
        Configuration dict for ESPHome
    """
    return {
        ESPHOME_KEY: {
            "name": config_name,
            "friendly_name": friendly_name,
            "libraries": libraries,
            "build_flags": build_flags,
            "includes": includes,
        },
        HOST_KEY: {},
        LOGGER_KEY: {"level": "DEBUG"},
    }


def _wrap_manifest(
    comp_name: str,
) -> ComponentManifestOverride | None:
    """Wrap a component manifest in a ComponentManifestOverride with to_code suppressed.

    If the manifest is already wrapped or not found, returns None.
    Otherwise returns the newly created override after installing it.
    """
    if "." in comp_name:
        domain, component = comp_name.split(".", maxsplit=1)
        manifest = get_platform(domain, component)
        cache_key = f"{component}.{domain}"
    else:
        manifest = get_component(comp_name)
        cache_key = comp_name

    if manifest is None or isinstance(manifest, ComponentManifestOverride):
        return None

    override = ComponentManifestOverride(manifest)
    override.to_code = None  # suppress by default
    set_testing_manifest(cache_key, override)
    return override


def load_test_manifest_overrides(
    components: list[str],
    tests_dir: Path,
) -> None:
    """Apply per-component manifest overrides from test ``__init__.py`` files.

    For every component, wraps its manifest and suppresses ``to_code``.
    If the component's test directory contains an ``__init__.py`` that
    defines ``override_manifest(manifest)``, it is called to customise
    the override (e.g. ``manifest.enable_codegen()``).
    """
    wrapped: dict[str, ComponentManifestOverride] = {}
    for comp_name in components:
        # tests/components/core and tests/components/esphome both override the
        # "esphome" core manifest, so they share one wrapper
        manifest_name = ESPHOME_KEY if comp_name == "core" else comp_name
        override = wrapped.get(manifest_name) or _wrap_manifest(manifest_name)
        if override is None:
            continue
        wrapped[manifest_name] = override

        if "." in comp_name:
            domain, component = comp_name.split(".", maxsplit=1)
            cache_key = f"{component}.{domain}"
            test_init = tests_dir / component / domain / "__init__.py"
        else:
            cache_key = comp_name
            test_init = tests_dir / comp_name / "__init__.py"

        if not test_init.is_file():
            continue
        spec = importlib.util.spec_from_file_location(
            f"_test_manifest_override.{cache_key}", test_init
        )
        if spec is None or spec.loader is None:
            continue
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        override_fn = getattr(mod, "override_manifest", None)
        if override_fn is not None:
            override_fn(override)


# Type alias for manifest override loaders
ManifestOverrideLoader = Callable[[list[str]], None]


def resolve_dependencies_with_overrides(
    components: list[str], manifest_override_loader: ManifestOverrideLoader
) -> list[str]:
    """Return the components and all their dependencies, with overrides applied.

    Overrides are applied before each dependency search, so dependencies added by
    any override_manifest(), including one of a component found only as a
    dependency, are included. The loader is called again with components it has
    already seen, so it must apply each override only once.
    """
    resolved = sorted(components)
    while True:
        manifest_override_loader(resolved)
        expanded = sorted(get_all_dependencies(set(resolved)))
        if expanded == resolved:
            return resolved
        resolved = expanded


def compile_and_get_binary(
    config: dict,
    components: list[str],
    tests_dir: Path,
    manifest_override_loader: ManifestOverrideLoader,
    label: str = "build",
    cxx_build_flags: list[str] | None = None,
) -> tuple[int, str | None]:
    """Compile an ESPHome configuration and return the binary path.

    Args:
        config: ESPHome configuration dict (already created via create_host_config)
        components: List of components to include in the build
        tests_dir: Base directory for test files (used as config_path base)
        manifest_override_loader: Callback to apply manifest overrides for components
        label: Label for log messages (e.g. "unit tests", "benchmarks")
        cxx_build_flags: Compiler flags for C++ compiles only

    Returns:
        Tuple of (exit_code, program_path_or_none)
    """
    # Load any benchmark.yaml files from component directories and merge
    # them into the config BEFORE dependency resolution and validation.
    # This allows each benchmark/test dir to declare which ESPHome components
    # it needs (e.g. api:) so they get proper config defaults.
    extra_config = load_component_yaml_configs(components, tests_dir)
    for key, value in extra_config.items():
        if key == ESPHOME_KEY and isinstance(value, dict):
            # Merge esphome sub-keys into existing esphome config.
            # For list values (e.g. libraries), extend rather than replace.
            for sub_key, sub_value in value.items():
                existing = config[ESPHOME_KEY].get(sub_key)
                if existing is not None and isinstance(sub_value, list):
                    # Ensure existing is a list, then extend
                    if not isinstance(existing, list):
                        config[ESPHOME_KEY][sub_key] = [existing]
                    config[ESPHOME_KEY][sub_key].extend(sub_value)
                else:
                    config[ESPHOME_KEY].setdefault(sub_key, sub_value)
        else:
            config.setdefault(key, value)

    # Obtain possible dependencies BEFORE validate_config, because
    # get_all_dependencies calls CORE.reset() which clears build_path.
    components_with_dependencies = resolve_dependencies_with_overrides(
        components, manifest_override_loader
    )

    CORE.config_path = tests_dir / "dummy.yaml"
    CORE.dashboard = None

    # Validate config will expand the above with defaults:
    config = validate_config(config, {})

    # Add remaining components and dependencies to the configuration after
    # validation, so their source files are included in the build.
    populate_dependency_config(config, components_with_dependencies)

    for flag in cxx_build_flags or ():
        CORE.add_cxx_build_flag(flag)

    # Register platforms from the extra config (benchmark.yaml) so
    # USE_SENSOR, USE_LIGHT, etc. defines are emitted without needing
    # real entity instances.
    for key in extra_config:
        if key == ESPHOME_KEY:
            continue
        comp = get_component(key)
        if comp is not None and comp.is_platform_component:
            CORE.testing_ensure_platform_registered(key)

    dependencies = set(components_with_dependencies) - set(components)
    deps_str = ", ".join(dependencies) if dependencies else "None"
    print(f"Building {label}: {', '.join(components)}. Dependencies: {deps_str}")
    CORE.config = config
    args = parse_args(["program", "compile", str(CORE.config_path)])
    try:
        exit_code: int = command_compile(args, config)

        if exit_code != 0:
            print(f"Error compiling {label} for {', '.join(components)}")
            return exit_code, None
    except Exception as e:  # noqa: BLE001
        print(f"Error compiling {label} for {', '.join(components)}: {e!r}")
        traceback.print_exc(file=sys.stdout)
        return EXIT_COMPILE_ERROR, None

    # After a successful compilation, locate the executable:
    program_path = get_elf_path()
    if not program_path.is_file():
        print("Cannot find executable")
        return EXIT_NO_EXECUTABLE, None

    return EXIT_OK, str(program_path)


def build_and_run(
    selected_components: list[str],
    tests_dir: Path,
    manifest_override_loader: ManifestOverrideLoader,
    config_prefix: str,
    friendly_name: str,
    libraries: str | list[str],
    build_flags: list[str],
    main_entry: str,
    label: str = "build",
    build_only: bool = False,
    extra_run_args: list[str] | None = None,
    extra_include_dirs: list[Path] | None = None,
    cxx_build_flags: list[str] | None = None,
) -> int:
    """Build and optionally run a C++ test/benchmark binary.

    This is the main orchestration function shared between unit tests
    and benchmarks.

    Args:
        selected_components: Components to include (directory names in tests_dir)
        tests_dir: Directory containing test/benchmark files
        manifest_override_loader: Callback to apply manifest overrides for components
        config_prefix: Prefix for the config name (e.g. "cpptests", "cppbench")
        friendly_name: Human-readable name for the config
        libraries: PlatformIO library specification(s)
        build_flags: Compiler/linker flags for the build
        main_entry: Name of the main entry file (e.g. "main.cpp")
        label: Label for log messages
        build_only: If True, print binary path and return without running
        extra_run_args: Extra arguments to pass to the binary
        extra_include_dirs: Additional directories whose .cpp files
            should be compiled (resolved relative to tests_dir if possible)
        cxx_build_flags: Compiler flags for C++ compiles only

    Returns:
        Exit code
    """
    # Skip on Windows
    if os.name == "nt":
        print(f"Skipping {label} on Windows", file=sys.stderr)
        return EXIT_SKIPPED

    # Remove components that do not have files
    components = filter_components_with_files(selected_components, tests_dir)

    if len(components) == 0:
        print(
            f"No components specified or no files found for {label}.",
            file=sys.stderr,
        )
        return EXIT_OK

    components = sorted(components)

    # Build include list: main entry point + the shared test headers beside it + component
    # folders + extra dirs. The core tree folder is listed file by file, nested files included,
    # since a folder include would land in src/esphome (see CORE_TREE_DIR)
    includes: list[str] = [main_entry] + [
        path.name for path in sorted(tests_dir.glob("*.h"))
    ]
    for component in components:
        if component != CORE_TREE_DIR:
            includes.append(component)
            continue
        includes.extend(
            str(path.relative_to(tests_dir))
            for path in sorted((tests_dir / component).rglob("*"))
            if path.suffix in (".cpp", ".h")
        )
    if extra_include_dirs:
        for d in extra_include_dirs:
            if d.is_dir() and (any(d.glob("*.cpp")) or any(d.glob("*.h"))):
                # ESPHome includes are relative to the config directory (tests_dir)
                rel = os.path.relpath(d, tests_dir)
                includes.append(rel)

    # Discover platform sub-components
    try:
        platform_components = get_platform_components(components, tests_dir)
    except ValueError as e:
        print(f"Error obtaining platform components: {e}")
        return EXIT_CONFIG_ERROR

    components = sorted(components + platform_components)

    # Create unique config name
    config_name: str = f"{config_prefix}-" + hash_components(components)

    config = create_host_config(
        config_name, friendly_name, libraries, includes, build_flags
    )

    exit_code, program_path = compile_and_get_binary(
        config,
        components,
        tests_dir,
        manifest_override_loader,
        label,
        cxx_build_flags=cxx_build_flags,
    )

    if exit_code != EXIT_OK or program_path is None:
        return exit_code

    if build_only:
        print(f"BUILD_BINARY={program_path}")
        return EXIT_OK

    # Run the binary
    run_cmd: list[str] = [program_path]
    if extra_run_args:
        run_cmd.extend(extra_run_args)
    run_proc = subprocess.run(run_cmd, check=False)
    return run_proc.returncode
