from __future__ import annotations

import ast
from collections.abc import Callable
from dataclasses import dataclass, field
from functools import cache
import hashlib
import json
import os
import os.path
from pathlib import Path
import re
import subprocess
import sys
import time
from typing import Any

import colorama

root_path = str(Path(__file__).resolve().parent.parent)
basepath = str(Path(root_path) / "esphome")
temp_folder = str(Path(root_path) / ".temp")
temp_header_file = str(Path(temp_folder) / "all-include.cpp")

# C++ file extensions used for clang-tidy and clang-format checks
CPP_FILE_EXTENSIONS = (".cpp", ".h", ".hpp", ".cc", ".cxx", ".c", ".tcc")

# Python file extensions
PYTHON_FILE_EXTENSIONS = (".py", ".pyi")

# Combined C++ and Python file extensions for convenience
CPP_AND_PYTHON_FILE_EXTENSIONS = (*CPP_FILE_EXTENSIONS, *PYTHON_FILE_EXTENSIONS)

# YAML file extensions
YAML_FILE_EXTENSIONS = (".yaml", ".yml")

# Component path prefix
ESPHOME_COMPONENTS_PATH = "esphome/components/"

# Test components path prefix
ESPHOME_TESTS_COMPONENTS_PATH = "tests/components/"

# Tuple of component and test paths for efficient startswith checks
COMPONENT_AND_TESTS_PATHS = (ESPHOME_COMPONENTS_PATH, ESPHOME_TESTS_COMPONENTS_PATH)

# Integration tests path prefix
INTEGRATION_TESTS_PATH = "tests/integration/"

# Per-file integration test durations from CI junit output; shared by the
# reader (determine-jobs) and writer (update_integration_test_durations)
INTEGRATION_TEST_DURATIONS_FILE = "tests/integration/integration_test_durations.json"

# Per-component YAML file that the C++ unit test and benchmark builds load
BENCHMARK_YAML_FILENAME = "benchmark.yaml"


def all_integration_test_files() -> list[str]:
    """Return all integration test file paths, sorted, relative to repo root."""
    return sorted(
        p.relative_to(root_path).as_posix()
        for p in (Path(root_path) / "tests" / "integration").glob("test_*.py")
    )


def load_integration_durations() -> dict[str, float]:
    """Return recorded per-file pytest durations in seconds; empty when unavailable."""
    try:
        raw = json.loads(
            (Path(root_path) / INTEGRATION_TEST_DURATIONS_FILE).read_text()
        )
        if not isinstance(raw, dict):
            print(
                f"integration durations unavailable: expected an object, "
                f"got {type(raw).__name__}",
                file=sys.stderr,
            )
            return {}
    except (OSError, ValueError) as err:
        # The file ships in the repo; degrade to unweighted bucketing, loudly
        print(f"integration durations unavailable: {err}", file=sys.stderr)
        return {}
    durations = {
        key: seconds
        for key, value in raw.items()
        if isinstance(value, (int, float)) and (seconds := float(value)) > 0
    }
    if len(durations) != len(raw):
        # One bad entry must not discard the whole recording
        print(
            f"dropped {len(raw) - len(durations)} invalid duration entries",
            file=sys.stderr,
        )
    return durations


# Base bus components - these ARE the bus implementations and should not
# be flagged as needing migration since they are the platform/base components
BASE_BUS_COMPONENTS = {
    "i2c",
    "spi",
    "uart",
    "modbus",
    "canbus",
    "remote_transmitter",
    "remote_receiver",
    "i2s_audio",
}

# Cache version for components graph
# Increment this when the cache format or graph building logic changes
COMPONENTS_GRAPH_CACHE_VERSION = 1


def parse_list_components_output(output: str) -> list[str]:
    """Parse the output from list-components.py script.

    The script outputs one component name per line.

    Args:
        output: The stdout from list-components.py

    Returns:
        List of component names, or empty list if no output
    """
    if not output or not output.strip():
        return []
    return [c.strip() for c in output.strip().split("\n") if c.strip()]


def parse_test_filename(test_file: Path) -> tuple[str, str]:
    """Parse test filename to extract test name and platform.

    Test files follow the naming pattern: test.<platform>.yaml or test-<variant>.<platform>.yaml

    Args:
        test_file: Path to test file

    Returns:
        Tuple of (test_name, platform)
    """
    parts = test_file.stem.split(".")
    if len(parts) == 2:
        return parts[0], parts[1]  # test, platform
    return parts[0], "all"


def get_component_from_path(file_path: str) -> str | None:
    """Extract component name from a file path.

    Args:
        file_path: Path to a file (e.g., "esphome/components/wifi/wifi.cpp"
                                or "tests/components/uart/test.esp32-idf.yaml")

    Returns:
        Component name if path is in components or tests directory, None otherwise
    """
    if file_path.startswith((ESPHOME_COMPONENTS_PATH, ESPHOME_TESTS_COMPONENTS_PATH)):
        parts = file_path.split("/")
        if len(parts) >= 3 and parts[2]:
            # Verify that parts[2] is actually a component directory, not a file
            # like .gitignore or README.md in the components directory itself
            component_name = parts[2]
            if "." not in component_name:
                return component_name
    return None


def get_component_test_files(
    component: str, *, all_variants: bool = False, include_validate: bool = False
) -> list[Path]:
    """Get test files for a component.

    Args:
        component: Component name (e.g., "wifi")
        all_variants: If True, returns all test files including variants (test-*.yaml).
                     If False, returns only base test files (test.*.yaml).
                     Default is False.
        include_validate: If True, also returns config-only files (validate.*.yaml,
                     and validate-*.yaml when all_variants is True). These files
                     are validated with `esphome config` but never compiled.
                     Default is False.

    Returns:
        List of test file paths for the component, or empty list if none exist
    """
    tests_dir = Path(root_path) / "tests" / "components" / component
    if not tests_dir.exists():
        return []

    if all_variants:
        # Match both test.*.yaml and test-*.yaml patterns
        files = list(tests_dir.glob("test[.-]*.yaml"))
        if include_validate:
            files.extend(tests_dir.glob("validate[.-]*.yaml"))
        return files
    # Match only test.*.yaml (base tests)
    files = list(tests_dir.glob("test.*.yaml"))
    if include_validate:
        files.extend(tests_dir.glob("validate.*.yaml"))
    return files


def get_component_test_platforms(component: str, *, base_only: bool = True) -> set[str]:
    """Return the set of platforms a component has compilable test files for.

    Uses the same discovery as ``test_build_components.py`` (``get_component_test_files``
    + ``parse_test_filename``) so callers agree with what the build runner would
    actually compile. With ``base_only=True`` (the default, matching the
    memory-impact build's ``--base-only``), only base ``test.<platform>.yaml``
    files are considered; variant ``test-<variant>.<platform>.yaml`` files are
    excluded. The ``"all"`` platform sentinel is excluded.

    Args:
        component: Component name (e.g. "wifi")
        base_only: If True, only consider base test files (default).

    Returns:
        Set of platform identifiers (e.g. {"esp32-idf", "esp8266-ard"}).
    """
    platforms: set[str] = set()
    for test_file in get_component_test_files(component, all_variants=not base_only):
        platform = parse_test_filename(test_file)[1]
        if platform != "all":
            platforms.add(platform)
    return platforms


def is_validate_only_file(test_file: Path) -> bool:
    """Return True if the given path is a config-only validate file.

    Validate files follow the same grammar as test files but with a
    ``validate`` prefix instead of ``test``: ``validate.<platform>.yaml``
    or ``validate-<variant>.<platform>.yaml``. They are exercised with
    ``esphome config`` only and skipped during compile.
    """
    name = test_file.name
    return name.startswith(("validate.", "validate-"))


@dataclass(frozen=True)
class ComponentMetadata:
    """Statically-parsed AUTO_LOAD and CONFLICTS_WITH declarations."""

    auto_load: frozenset[str] = field(default_factory=frozenset)
    conflicts_with: frozenset[str] = field(default_factory=frozenset)


@cache
def parse_component_metadata(name: str) -> ComponentMetadata:
    """Return the AUTO_LOAD / CONFLICTS_WITH declarations for a component.

    Parses the component's ``esphome/components/<name>/__init__.py`` statically.
    Callable forms (``def AUTO_LOAD():``) require runtime imports and are
    reported as empty -- safe for conflict detection since they cannot be
    evaluated without executing the module.
    """
    init_file = Path(root_path) / ESPHOME_COMPONENTS_PATH / name / "__init__.py"
    if not init_file.exists():
        return ComponentMetadata()
    try:
        tree = ast.parse(init_file.read_text(encoding="utf-8"))
    except (OSError, SyntaxError, UnicodeError):
        return ComponentMetadata()
    fields: dict[str, frozenset[str]] = {
        "AUTO_LOAD": frozenset(),
        "CONFLICTS_WITH": frozenset(),
    }
    for node in tree.body:
        if not isinstance(node, ast.Assign) or not isinstance(node.value, ast.List):
            continue
        for target in node.targets:
            if not isinstance(target, ast.Name) or target.id not in fields:
                continue
            fields[target.id] = frozenset(
                e.value
                for e in node.value.elts
                if isinstance(e, ast.Constant) and isinstance(e.value, str)
            )
    return ComponentMetadata(
        auto_load=fields["AUTO_LOAD"],
        conflicts_with=fields["CONFLICTS_WITH"],
    )


@dataclass
class _ConflictWalk:
    loaded: set[str]
    rejects: set[str]


@cache
def _get_test_config_components(component: str, platform: str) -> frozenset[str]:
    """Return the components referenced by a component's test config for a platform.

    Loads ``tests/components/<component>/test.<platform>.yaml`` and extracts the
    top-level component keys (and list ``platform:`` values). This lets the
    conflict splitter see components that are only pulled in via a test config
    (e.g. nRF52 ``network`` tests that also enable ``openthread``), which a
    purely static AUTO_LOAD/CONFLICTS_WITH parse cannot discover -- notably for
    components like ``api`` whose ``AUTO_LOAD`` is a callable.

    Failures (missing file, parse error) are treated as empty so the splitter
    never crashes on a malformed or absent test config.
    """
    from esphome import yaml_util

    test_file = (
        Path(root_path) / "tests" / "components" / component / f"test.{platform}.yaml"
    )
    if not test_file.exists():
        return frozenset()
    try:
        config = yaml_util.load_yaml(test_file)
    except Exception:  # noqa: BLE001 - never let a bad test config crash grouping
        # Matches analyze_component_buses, which loads these same files and
        # silently tolerates parse failures; surfacing it only here would be
        # inconsistent and noisy.
        return frozenset()
    if not isinstance(config, dict):
        return frozenset()
    return frozenset(_extract_components_from_yaml(config))


@cache
def _conflict_walk(comp: str, platform: str) -> _ConflictWalk:
    """Build the platform-aware conflict walk for a single component.

    Seeds the walk with the component itself plus any components pulled in via
    its ``test.<platform>.yaml`` config, then folds in each seed's static
    AUTO_LOAD closure and CONFLICTS_WITH declarations. Cached per
    ``(component, platform)`` since the test-config seeds are platform-specific.
    """
    seeds = {comp} | set(_get_test_config_components(comp, platform))
    walk = _ConflictWalk(loaded=set(seeds), rejects=set())
    stack = list(seeds)
    while stack:
        metadata = parse_component_metadata(stack.pop())
        walk.rejects |= metadata.conflicts_with
        new = metadata.auto_load - walk.loaded
        walk.loaded |= new
        stack.extend(new)
    return walk


def components_conflict(a: str, b: str, platform: str) -> bool:
    """Return True if components ``a`` and ``b`` cannot share a build on ``platform``.

    Uses the same platform-aware conflict walk as :func:`split_conflicting_groups`
    so callers (e.g. the no-bus redistribution in ``test_build_components.py``)
    agree with how groups were originally split. The conflict relation is
    symmetric even when only one side declares CONFLICTS_WITH.
    """
    wa, wb = _conflict_walk(a, platform), _conflict_walk(b, platform)
    return not wa.rejects.isdisjoint(wb.loaded) or not wb.rejects.isdisjoint(wa.loaded)


def split_conflicting_groups(
    grouped_components: dict[tuple[str, str], list[str]],
) -> dict[tuple[str, str], list[str]]:
    """Split groups so components declaring mutual CONFLICTS_WITH end up in separate builds.

    A conflict propagates through AUTO_LOAD: if X declares CONFLICTS_WITH=[Y]
    and Z auto-loads Y, then X and Z conflict (e.g. bme680_bsec vs.
    bme68x_bsec2_i2c which auto-loads bme68x_bsec2). Only components that
    appear in the batch (and their AUTO_LOAD closures) are parsed. The
    conflict relation is treated as symmetric even when only one side
    declares it (e.g. ethernet rejects wifi but wifi does not declare the
    reverse).

    The walk is platform-aware: in addition to the static AUTO_LOAD closure,
    each ``(component, platform)`` walk is seeded with the components found in
    that component's ``test.<platform>.yaml`` config. This catches conflicts
    that only exist on a given platform and are expressed through the test
    config rather than static metadata -- e.g. on nRF52 the ``network``/``api``
    test configs also enable ``openthread``, which ``zigbee`` declares a
    conflict with, so ``api`` and ``zigbee`` end up split there. On ESP32 those
    test configs have no ``openthread``, so the components still group together.
    """
    result: dict[tuple[str, str], list[str]] = {}
    for (platform, signature), components in grouped_components.items():
        buckets: list[list[str]] = []
        for comp in components:
            for bucket in buckets:
                if not any(
                    components_conflict(comp, other, platform) for other in bucket
                ):
                    bucket.append(comp)
                    break
            else:
                buckets.append([comp])
        if len(buckets) == 1:
            result[(platform, signature)] = buckets[0]
            continue
        for index, bucket in enumerate(buckets):
            key = signature if index == 0 else f"{signature}__conflict{index}"
            result[(platform, key)] = bucket
    return result


def styled(color: str | tuple[str, ...], msg: str, reset: bool = True) -> str:
    prefix = "".join(color) if isinstance(color, tuple) else color
    suffix = colorama.Style.RESET_ALL if reset else ""
    return prefix + msg + suffix


def print_error_for_file(file: str | Path, body: str | None) -> None:
    print(
        styled(colorama.Fore.GREEN, "### File ")
        + styled((colorama.Fore.GREEN, colorama.Style.BRIGHT), str(file))
    )
    print()
    if body is not None:
        print(body)
        print()


def build_all_include(header_files: list[str] | None = None) -> None:
    # Build a cpp file that includes header files for clang-tidy to check.
    # If header_files is provided, only include those headers.
    # Otherwise, include all header files in the esphome directory.

    if header_files is None:
        # Use git ls-files to find all .h files in the esphome directory
        # This is much faster than walking the filesystem
        cmd = ["git", "ls-files", "esphome/**/*.h"]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=True)

        # Process git output - git already returns paths relative to repo root
        header_files = [
            line.replace(os.path.sep, "/")
            for line in proc.stdout.strip().split("\n")
            if line
        ]

    from esphome.writer import ESPHOME_H_EXCLUDE

    exclude = {path.as_posix() for path in ESPHOME_H_EXCLUDE}
    headers = [f'#include "{h}"' for h in header_files if h not in exclude]
    headers.sort()
    headers.append("")
    content = "\n".join(headers)
    p = Path(temp_header_file)
    p.parent.mkdir(exist_ok=True)
    p.write_text(content, encoding="utf-8")


def get_output(*args: str) -> str:
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        output, _ = proc.communicate()
    return output.decode("utf-8")


def get_err(*args: str) -> str:
    with subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        _, err = proc.communicate()
    return err.decode("utf-8")


def splitlines_no_ends(string: str) -> list[str]:
    return [s.strip() for s in string.splitlines()]


@cache
def _get_github_event_data() -> dict | None:
    """Read and parse GitHub event file (cached).

    Returns:
        Parsed event data dictionary, or None if not available
    """
    github_event_path = os.environ.get("GITHUB_EVENT_PATH")
    if github_event_path and Path(github_event_path).exists():
        # The event payload is UTF-8 JSON; without an explicit encoding
        # Windows decodes it as cp1252 and any non ASCII byte (an ellipsis in
        # a commit title is enough) raises UnicodeDecodeError.
        with Path(github_event_path).open(encoding="utf-8") as f:
            return json.load(f)
    return None


def _get_pr_number_from_github_env() -> str | None:
    """Extract PR number from GitHub environment variables.

    Returns:
        PR number as string, or None if not found
    """
    # First try parsing GITHUB_REF (fastest)
    github_ref = os.environ.get("GITHUB_REF", "")
    if "/pull/" in github_ref:
        return github_ref.split("/pull/")[1].split("/")[0]

    # Fallback to GitHub event file
    if event_data := _get_github_event_data():
        pr_data = event_data.get("pull_request", {})
        if pr_number := pr_data.get("number"):
            return str(pr_number)

    return None


def get_target_branch() -> str | None:
    """Get the target branch from GitHub environment variables.

    Returns:
        Target branch name (e.g., "dev", "release", "beta"), or None if not in PR context
    """
    # First try GITHUB_BASE_REF (set for pull_request events)
    if base_ref := os.environ.get("GITHUB_BASE_REF"):
        return base_ref

    # Fallback to GitHub event file
    if event_data := _get_github_event_data():
        pr_data = event_data.get("pull_request", {})
        base_data = pr_data.get("base", {})
        if ref := base_data.get("ref"):
            return ref

    return None


# Substrings (matched case-insensitively against gh's stderr) that identify
# transient failures worth retrying: server errors (HTTP 5xx) and dropped or
# failed connections. Permanent failures (bad auth, missing PR, the 300-file
# diff limit) never match so callers see them immediately. Phrases are
# anchored so gh's GraphQL "Could not resolve to a PullRequest" (a missing
# PR) never classifies as a DNS failure.
_TRANSIENT_GH_ERROR_RE = re.compile(
    r"http 5\d\d"
    r"|timed out|timeout"
    r"|connection (?:reset|refused|closed)"
    r"|no such host|could not resolve host"
    # gh intercepts DNS errors and prints its own "error connecting to
    # <host>" text; the Go phrases above are kept as a hedge in case a
    # future gh stops swallowing the underlying error
    r"|error connecting to"
    r"|failed to verify certificate"
    # Go reports a server-closed connection as 'Post "<url>": EOF'; the
    # quote-and-colon anchor keeps a URL or message body containing the
    # letters from matching
    r"|unexpected eof"
    r'|": eof'
    r"|network is unreachable"
    r"|temporary failure"
)

# Same retry policy as esphome/net_retry.py's NETWORK_MAX_ATTEMPTS: 5 attempts
# with 2s/4s/8s/16s backoff.
_GH_MAX_ATTEMPTS = 5


def run_gh_command(
    args: list[str], *, retry: bool = True
) -> subprocess.CompletedProcess[str]:
    """Run a gh CLI command, retrying transient network and server failures.

    Args:
        args: Full command line, including the leading "gh".
        retry: Pass False for commands that are not idempotent (e.g. posting
            a comment), where a retry after a dropped response could repeat
            a write that already succeeded server-side.

    Returns:
        CompletedProcess with captured text output.

    Raises:
        subprocess.CalledProcessError: If the command fails with a permanent
            error, or is still failing after the retries are exhausted.
    """
    attempts = _GH_MAX_ATTEMPTS if retry else 1
    attempt = 0
    while True:
        try:
            return subprocess.run(
                args, check=True, capture_output=True, text=True, close_fds=False
            )
        except subprocess.CalledProcessError as err:
            attempt += 1
            stderr = err.stderr or ""
            if attempt >= attempts or not _TRANSIENT_GH_ERROR_RE.search(stderr.lower()):
                raise
            delay = 2**attempt
            # Only the leading arguments: comment-update calls carry the
            # whole multi-KB comment body in the argument list
            print(
                f"WARNING: {' '.join(args[:3])} failed: {stderr.strip()}; "
                f"retrying in {delay}s (attempt {attempt}/{attempts})",
                file=sys.stderr,
            )
            time.sleep(delay)


@cache
def _get_changed_files_github_actions() -> list[str] | None:
    """Get changed files in GitHub Actions environment.

    Returns:
        List of changed files, or None if should fall back to git method
    """
    event_name = os.environ.get("GITHUB_EVENT_NAME")

    # For pull requests
    if event_name == "pull_request":
        pr_number = _get_pr_number_from_github_env()
        if pr_number:
            # Try gh pr diff first (faster for small PRs)
            cmd = ["gh", "pr", "diff", pr_number, "--name-only"]
            try:
                return _get_changed_files_from_command(cmd)
            except Exception as e:
                # If it fails due to a diff limit (300 files or 20000 lines),
                # use the API method which only returns filenames
                if "diff exceeded the maximum" in str(e):
                    cmd = [
                        "gh",
                        "api",
                        f"repos/esphome/esphome/pulls/{pr_number}/files",
                        "--paginate",
                        "--jq",
                        ".[].filename",
                    ]
                    return _get_changed_files_from_command(cmd)
                # Re-raise for other errors
                raise

    # For pushes (including squash-and-merge)
    elif event_name == "push":
        # For push events, we want to check what changed in this commit
        try:
            # Get the changed files in the last commit
            return _get_changed_files_from_command(
                ["git", "diff", "HEAD~1..HEAD", "--name-only"]
            )
        except:  # noqa: E722
            # Fall back to the original method if this fails
            pass

    return None


def changed_files(branch: str | None = None) -> list[str]:
    # In GitHub Actions, we can use the API to get changed files more efficiently
    if os.environ.get("GITHUB_ACTIONS") == "true":
        github_files = _get_changed_files_github_actions()
        if github_files is not None:
            return github_files

    # Original implementation for local development
    if not branch:  # Treat None and empty string the same
        branch = "dev"
    check_remotes = ["upstream", "origin"]
    check_remotes.extend(splitlines_no_ends(get_output("git", "remote")))
    for remote in check_remotes:
        command = ["git", "merge-base", f"refs/remotes/{remote}/{branch}", "HEAD"]
        try:
            merge_base = splitlines_no_ends(get_output(*command))[0]
            break
        # pylint: disable=bare-except
        except:  # noqa: E722
            pass
    else:
        raise ValueError("Git not configured")
    return _get_changed_files_from_command(["git", "diff", merge_base, "--name-only"])


def _get_changed_files_from_command(command: list[str]) -> list[str]:
    """Run a git or gh command to get changed files and return them as a list."""
    if command[0] == "gh":
        try:
            proc = run_gh_command(command)
        except subprocess.CalledProcessError as e:
            raise Exception(
                f"Command failed: {' '.join(command)}\nstderr: {e.stderr}"
            ) from e
    else:
        proc = subprocess.run(
            command, capture_output=True, text=True, check=False, close_fds=False
        )
        if proc.returncode != 0:
            raise Exception(
                f"Command failed: {' '.join(command)}\nstderr: {proc.stderr}"
            )

    changed_files = splitlines_no_ends(proc.stdout)
    cwd = Path.cwd()
    changed_files = [os.path.relpath(f, cwd) for f in changed_files if f]  # noqa: PTH109
    changed_files.sort()
    return changed_files


def get_changed_components() -> list[str] | None:
    """Get list of changed components using list-components.py script.

    This function:
    1. First checks if any core C++/header files (esphome/core/*.{cpp,h,hpp,cc,cxx,c}) changed - if so, returns None
    2. Otherwise delegates to ./script/list-components.py --changed which:
       - Analyzes all changed files
       - Determines which components are affected (including dependencies)
       - Returns a list of component names that need to be checked

    Returns:
        - None: Core C++/header files changed, need full scan
        - Empty list: No components changed (only non-component files changed)
        - List of strings: Names of components that need checking (e.g., ["wifi", "mqtt"])
    """
    # Check if any core C++ or header files changed first
    changed = changed_files()
    core_cpp_changed = any(
        f.startswith("esphome/core/")
        and f.endswith(CPP_FILE_EXTENSIONS[:-1])  # Exclude .tcc for core files
        for f in changed
    )
    if core_cpp_changed:
        print(
            "Core C++/header files changed - will run full clang-tidy scan",
            file=sys.stderr,
        )
        return None

    # Use list-components.py to get changed components
    script_path = str(Path(root_path) / "script" / "list-components.py")
    cmd = [script_path, "--changed"]

    try:
        result = subprocess.run(
            cmd, capture_output=True, text=True, check=True, close_fds=False
        )
        return parse_list_components_output(result.stdout)
    except subprocess.CalledProcessError:
        # If the script fails, fall back to full scan
        print(
            "Could not determine changed components - will run full clang-tidy scan",
            file=sys.stderr,
        )
        return None


def _filter_changed_ci(files: list[str]) -> list[str]:
    """Filter files based on changed components in CI environment.

    This function implements intelligent filtering to reduce CI runtime by only
    checking files that could be affected by the changes. It handles three scenarios:

    1. Core C++/header files changed (returns None from get_changed_components):
       - Triggered when any C++/header file in esphome/core/ is modified
       - Action: Check ALL files (full scan)
       - Reason: Core C++/header files are used throughout the codebase

    2. No components changed (returns empty list from get_changed_components):
       - Triggered when only non-component files changed (e.g., scripts, configs)
       - Action: Check only the specific non-component files that changed
       - Example: If only script/clang-tidy changed, only check that file

    3. Specific components changed (returns list of component names):
       - Component detection done by: ./script/list-components.py --changed
       - That script analyzes which components are affected by the changed files
         INCLUDING their dependencies
       - Action: Check ALL files in each component that list-components.py identifies
       - Example: If wifi.cpp changed, list-components.py might return ["wifi", "network"]
                 if network depends on wifi. We then check ALL files in both
                 esphome/components/wifi/ and esphome/components/network/
       - Reason: Component files often have interdependencies (headers, base classes)

    Args:
        files: List of all files that clang-tidy would normally check

    Returns:
        Filtered list of files to check
    """
    components = get_changed_components()
    if components is None:
        # Scenario 1: Core files changed or couldn't determine components
        # Action: Return all files for full scan
        return files

    if not components:
        # Scenario 2: No components changed - only non-component files changed
        # Action: Check only the specific non-component files that changed
        changed = changed_files()
        files = [
            f
            for f in files
            if f in changed and not f.startswith(ESPHOME_COMPONENTS_PATH)
        ]
        if not files:
            print("No files changed", file=sys.stderr)
        return files

    # Scenario 3: Specific components changed
    # Action: Check ALL files in each changed component
    # Convert component list to set for O(1) lookups
    component_set = set(components)
    print(f"Changed components: {', '.join(sorted(components))}", file=sys.stderr)

    # The 'files' parameter contains ALL files in the codebase that clang-tidy would check.
    # We filter this down to only files in the changed components.
    # We check ALL files in each changed component (not just the changed files)
    # because changes in one file can affect other files in the same component.
    filtered_files = []
    for f in files:
        component = get_component_from_path(f)
        if component and component in component_set:
            filtered_files.append(f)

    return filtered_files


def _filter_changed_local(files: list[str]) -> list[str]:
    """Filter files based on git changes for local development.

    Args:
        files: List of all files to filter

    Returns:
        Filtered list of files to check
    """
    # For local development, just check changed files directly
    changed = changed_files()
    return [f for f in files if f in changed]


def filter_changed(files: list[str]) -> list[str]:
    """Filter files to only those that changed or are in changed components.

    Args:
        files: List of files to filter
    """
    # When running from CI, use component-based filtering
    if os.environ.get("GITHUB_ACTIONS") == "true":
        files = _filter_changed_ci(files)
    else:
        files = _filter_changed_local(files)

    print_file_list(files, "Files to check after filtering:")
    return files


def filter_grep(files: list[str], value: list[str]) -> list[str]:
    matched = []
    for file in files:
        with Path(file).open(encoding="utf-8") as handle:
            contents = handle.read()
        if any(v in contents for v in value):
            matched.append(file)
    return matched


def git_ls_files(patterns: list[str] | None = None) -> dict[str, int]:
    command = ["git", "ls-files", "-s"]
    if patterns is not None:
        command.extend(patterns)
    with subprocess.Popen(command, stdout=subprocess.PIPE) as proc:
        output, _ = proc.communicate()
    lines = [x.split() for x in output.decode("utf-8").splitlines()]
    return {s[3].strip(): int(s[0]) for s in lines}


def load_idedata(environment: str) -> dict[str, Any]:
    start_time = time.time()
    print(f"Loading IDE data for environment '{environment}'...")

    # Content hash of the idedata inputs (data files and the generator code); a
    # content hash, unlike mtimes, stays correct across git checkouts.
    from clang_tidy_hash import idedata_cache_hash

    temp_idedata = Path(temp_folder) / f"idedata-{environment}.json"
    temp_hash = Path(temp_folder) / f"idedata-{environment}.hash"

    cache_key = idedata_cache_hash(environment)
    changed = (
        not temp_idedata.is_file()
        or not temp_hash.is_file()
        or temp_hash.read_text().strip() != cache_key
    )

    if not changed:
        data = json.loads(temp_idedata.read_text())
        elapsed = time.time() - start_time
        print(f"IDE data loaded from cache in {elapsed:.2f} seconds")
        return data

    # ensure temp directory exists before running pio, as it writes sdkconfig to it
    Path(temp_folder).mkdir(exist_ok=True)

    platformio_ini = Path(root_path) / "platformio.ini"
    if "esp32" in environment:
        from esphome.espidf.clang_tidy import load_idedata as idf_load_idedata

        data = idf_load_idedata(environment, temp_folder, platformio_ini)
    elif "nrf" in environment:
        from helpers_zephyr import load_idedata as zephyr_load_idedata

        data = zephyr_load_idedata(environment, temp_folder, platformio_ini)
    else:
        stdout = subprocess.check_output(
            ["pio", "run", "-t", "idedata", "-e", environment]
        )
        match = re.search(r'{\s*".*}', stdout.decode("utf-8"))
        data = json.loads(match.group())
    temp_idedata.write_text(json.dumps(data, indent=2) + "\n")
    temp_hash.write_text(cache_key + "\n")

    elapsed = time.time() - start_time
    print(f"IDE data generated and cached in {elapsed:.2f} seconds")
    return data


def get_binary(name: str, version: str) -> str:
    binary_file = f"{name}-{version}"
    try:
        result = subprocess.check_output([binary_file, "-version"])
        return binary_file
    except FileNotFoundError:
        pass
    binary_file = name
    try:
        result = subprocess.run(
            [binary_file, "-version"], text=True, capture_output=True, check=False
        )
        if result.returncode == 0 and (f"version {version}") in result.stdout:
            return binary_file
        raise FileNotFoundError(f"{name} not found")

    except FileNotFoundError:
        print(
            f"""
            Oops. It looks like {name} is not installed. It should be available under venv/bin
            and in PATH after running in turn:
              script/setup
              source venv/bin/activate.

            Please confirm you can run "{name} -version" or "{name}-{version} -version"
            in your terminal and install
            {name} (v{version}) if necessary.

            Note you can also upload your code as a pull request on GitHub and see the CI check
            output to apply {name}
            """
        )
        raise


def print_file_list(
    files: list[str], title: str = "Files:", max_files: int = 20
) -> None:
    """Print a list of files with optional truncation for large lists.

    Args:
        files: List of file paths to print
        title: Title to print before the list
        max_files: Maximum number of files to show before truncating (default: 20)
    """
    print(title)
    if not files:
        print("    No files to check!")
    elif len(files) <= max_files:
        for f in sorted(files):
            print(f"    {f}")
    else:
        sorted_files = sorted(files)
        for f in sorted_files[:10]:
            print(f"    {f}")
        print(f"    ... and {len(files) - 10} more files")


def get_usable_cpu_count() -> int:
    """Return the number of CPUs that can be used for processes.

    On Python 3.13+ this is the number of CPUs that can be used for processes.
    On older Python versions this is the number of CPUs.
    """
    return (
        os.process_cpu_count() if hasattr(os, "process_cpu_count") else os.cpu_count()
    )


def get_all_dependencies(
    component_names: set[str],
) -> set[str]:
    """Get all dependencies for a set of components.

    Args:
        component_names: Set of component names to get dependencies for

    Returns:
        Set of all components including dependencies and auto-loaded components
    """
    from esphome.const import (
        KEY_CORE,
        KEY_TARGET_FRAMEWORK,
        KEY_TARGET_PLATFORM,
        PLATFORM_HOST,
    )
    from esphome.core import CORE
    from esphome.loader import get_component, get_platform

    all_components: set[str] = set(component_names)

    # Reset CORE to ensure clean state
    CORE.reset()

    # Set up fake config path for component loading
    root = Path(__file__).parent.parent
    CORE.config_path = root
    CORE.data[KEY_CORE] = {
        KEY_TARGET_PLATFORM: PLATFORM_HOST,
        KEY_TARGET_FRAMEWORK: "host-native",
    }

    # Keep finding dependencies until no new ones are found
    while True:
        new_components: set[str] = set()

        for comp_name in all_components:
            if "." in comp_name:
                domain, platform = comp_name.split(".", maxsplit=1)
                comp = get_platform(domain, platform)
            else:
                comp = get_component(comp_name)
            if not comp:
                continue

            # Add dependencies (extract component name before '.')
            new_components.update(dep.split(".")[0] for dep in comp.dependencies)

            # Add auto_load components
            auto_load = comp.auto_load
            if callable(auto_load):
                import inspect

                if inspect.signature(auto_load).parameters:
                    auto_load = auto_load(None)
                else:
                    auto_load = auto_load()

            new_components.update(auto_load)

        # Check if we found any new components
        new_components -= all_components
        if not new_components:
            break

        all_components.update(new_components)

    return all_components


def _extract_components_from_yaml(config: dict) -> set[str]:
    """Extract component names from a parsed YAML config.

    Args:
        config: Parsed YAML configuration dictionary

    Returns:
        Set of component names found in the config
    """
    components: set[str] = set()

    # Add all top-level component keys (skip YAML anchor keys starting with '.')
    components.update(k for k in config if isinstance(k, str) and not k.startswith("."))

    # Add platform values from list entries (e.g., sensor -> platform: template adds "template")
    for value in config.values():
        if isinstance(value, list):
            components.update(
                item["platform"]
                for item in value
                if isinstance(item, dict) and "platform" in item
            )

    return components


def get_components_from_integration_fixtures() -> set[str]:
    """Extract all components used in integration test fixtures.

    Returns:
        Set of component names used in integration test fixtures
    """
    return {
        comp
        for components in get_components_per_integration_fixture().values()
        for comp in components
    }


@cache
def get_components_per_integration_fixture() -> dict[str, set[str]]:
    """Extract components used in each integration test fixture.

    Returns:
        Dictionary mapping fixture name (stem) to set of component names
    """
    from esphome import yaml_util

    result: dict[str, set[str]] = {}
    fixtures_dir = Path(__file__).parent.parent / "tests" / "integration" / "fixtures"

    for yaml_file in fixtures_dir.glob("*.yaml"):
        config: dict[str, Any] | None = yaml_util.load_yaml(yaml_file)
        if not config:
            continue

        result[yaml_file.stem] = _extract_components_from_yaml(config)

    return result


_TEST_FUNC_RE = re.compile(r"async def (test_\w+)")
# Any usage form (decorator, pytestmark assignment or list element); only
# test_*.py files are scanned, so the marker docs elsewhere cannot false-hit
_SHARED_YAML_USE_RE = re.compile(r"\bmark\.shared_yaml")
_SHARED_YAML_ARG_RE = re.compile(r"\(\s*[\"'](\w+)[\"']\s*\)")


@cache
def get_fixture_to_test_files() -> dict[str, frozenset[str]]:
    """Map integration test fixture names to the test files that use them.

    Returns:
        Dictionary mapping fixture name to frozenset of test file paths
        (relative to repo root)
    """
    integration_dir = Path(__file__).parent.parent / "tests" / "integration"
    result: dict[str, set[str]] = {}

    for test_file in integration_dir.glob("test_*.py"):
        content = test_file.read_text(encoding="utf-8")
        rel_path = test_file.relative_to(Path(__file__).parent.parent).as_posix()
        for func in _TEST_FUNC_RE.findall(content):
            base_name = func.replace("test_", "").partition("[")[0]
            result.setdefault(base_name, set()).add(rel_path)
        # Shared fixtures are named by marker, not by a test function; each
        # decorator must carry a string literal or its fixture would silently
        # map to no tests
        for use in _SHARED_YAML_USE_RE.finditer(content):
            arg = _SHARED_YAML_ARG_RE.match(content, use.end())
            if arg is None:
                line = content.count("\n", 0, use.start()) + 1
                raise ValueError(
                    f"{rel_path}:{line}: shared_yaml marker must take a "
                    "single-line string literal so CI test selection can map "
                    "its fixture"
                )
            result.setdefault(arg.group(1), set()).add(rel_path)

    return {k: frozenset(v) for k, v in result.items()}


@cache
def _get_component_to_integration_test_files() -> dict[str, frozenset[str]]:
    """Build index mapping each component to the test files that depend on it.

    Resolves full dependency trees once per fixture, then inverts the mapping
    so lookups are O(1) per component.

    Returns:
        Dictionary mapping component name to frozenset of test file paths
    """
    fixture_components = get_components_per_integration_fixture()
    fixture_to_test_files = get_fixture_to_test_files()

    result: dict[str, set[str]] = {}
    for fixture_name, components in fixture_components.items():
        test_files = fixture_to_test_files.get(fixture_name)
        if not test_files:
            continue
        # Get full dependency tree for this fixture's components
        all_deps = get_all_dependencies(components)
        for dep in all_deps:
            result.setdefault(dep, set()).update(test_files)

    return {k: frozenset(v) for k, v in result.items()}


def get_integration_test_files_for_components(
    changed_components: set[str],
) -> list[str]:
    """Get integration test file paths that use any of the given components.

    Uses a precomputed component → test files index for O(C) lookup
    where C is the number of changed components.

    Args:
        changed_components: Set of component names that have changed

    Returns:
        Sorted list of test file paths relative to repo root
        (e.g., ["tests/integration/test_api.py", ...])
    """
    component_to_tests = _get_component_to_integration_test_files()

    return sorted(
        {
            test_file
            for component in changed_components
            for test_file in component_to_tests.get(component, ())
        }
    )


def filter_component_and_test_files(file_path: str) -> bool:
    """Check if a file path is a component or test file.

    Args:
        file_path: Path to check

    Returns:
        True if the file is in a component or test directory
    """
    return file_path.startswith(COMPONENT_AND_TESTS_PATHS) or (
        file_path.startswith(ESPHOME_TESTS_COMPONENTS_PATH)
        and file_path.endswith(YAML_FILE_EXTENSIONS)
    )


def filter_cpp_unit_test_files(file_path: str) -> bool:
    """Check if a file can affect a component's C++ unit test build.

    Besides C++ sources, a component's Python code (defines, source file
    filters, libraries) and the ``__init__.py`` manifest overrides under
    ``tests/components/<component>/`` decide what the host test binary
    compiles and links. Other Python files under ``tests/components/``
    (pytest conftest.py, fixtures) do not.

    Args:
        file_path: Path to check

    Returns:
        True if the file is a C++ or Python file in a component directory, or
        a C++ file or ``__init__.py`` in a component test directory
    """
    if file_path.startswith(ESPHOME_COMPONENTS_PATH):
        return file_path.endswith(CPP_AND_PYTHON_FILE_EXTENSIONS)
    if file_path.startswith(ESPHOME_TESTS_COMPONENTS_PATH):
        return file_path.endswith(CPP_FILE_EXTENSIONS) or file_path.endswith(
            "/__init__.py"
        )
    return False


def has_cpp_unit_tests(component: str, tests_dir: Path) -> bool:
    """Check if a component has C++ test or benchmark sources in ``tests_dir``.

    Shared by CI job selection and the build itself
    (``build_helpers.filter_components_with_files``) so both agree on
    which components have something to build.
    """
    component_dir = tests_dir / component
    return component_dir.is_dir() and (
        any(component_dir.glob("*.cpp")) or any(component_dir.glob("*.h"))
    )


def extract_component_names_from_files(files: list[str]) -> list[str]:
    """Extract unique component names from a list of file paths.

    Args:
        files: List of file paths

    Returns:
        List of unique component names (preserves order)
    """
    return list(
        dict.fromkeys(comp for file in files if (comp := get_component_from_path(file)))
    )


def add_item_to_components_graph(
    components_graph: dict[str, list[str]], parent: str, child: str
) -> None:
    """Add a dependency relationship to the components graph.

    Args:
        components_graph: Graph mapping parent components to their children
        parent: Parent component name
        child: Child component name (dependent)
    """
    if not parent.startswith("__") and parent != child:
        if parent not in components_graph:
            components_graph[parent] = []
        if child not in components_graph[parent]:
            components_graph[parent].append(child)


def resolve_auto_load(
    auto_load: list[str] | Callable[[], list[str]] | Callable[[dict | None], list[str]],
    config: dict | None = None,
) -> list[str]:
    """Resolve AUTO_LOAD to a list, handling callables with or without config parameter.

    Args:
        auto_load: The AUTO_LOAD value (list or callable)
        config: Optional config to pass to callable AUTO_LOAD functions

    Returns:
        List of component names to auto-load
    """
    if not callable(auto_load):
        return auto_load

    import inspect

    if inspect.signature(auto_load).parameters:
        return auto_load(config)
    return auto_load()


@cache
def get_components_graph_cache_key() -> str:
    """Generate cache key based on all component Python file hashes.

    Uses git ls-files with sha1 hashes to generate a stable cache key that works
    across different machines and CI runs. This is faster and more reliable than
    reading file contents or using modification times.

    Returns:
        SHA256 hex string uniquely identifying the current component state
    """

    # Use git ls-files -s to get sha1 hashes of all component Python files
    # Format: <mode> <sha1> <stage> <path>
    # This is fast and works consistently across CI and local dev
    # We hash all .py files because AUTO_LOAD, DEPENDENCIES, etc. can be defined
    # in any Python file, not just __init__.py
    cmd = ["git", "ls-files", "-s", "esphome/components/**/*.py"]
    result = subprocess.run(
        cmd, capture_output=True, text=True, check=True, cwd=root_path, close_fds=False
    )

    # Hash the git output (includes file paths and their sha1 hashes)
    # This changes only when component Python files actually change
    hasher = hashlib.sha256()
    hasher.update(result.stdout.encode())

    return hasher.hexdigest()


def create_components_graph() -> dict[str, list[str]]:
    """Create a graph of component dependencies (cached).

    This function is expensive (5-6 seconds) because it imports all ESPHome components
    to extract their DEPENDENCIES and AUTO_LOAD metadata. The result is cached based
    on component file modification times, so unchanged components don't trigger a rebuild.

    Returns:
        Dictionary mapping parent components to their children (dependencies)
    """
    # Check cache first - use fixed filename since GitHub Actions cache doesn't support wildcards
    cache_file = Path(temp_folder) / "components_graph.json"

    if cache_file.exists():
        try:
            cached_data = json.loads(cache_file.read_text())
        except (OSError, json.JSONDecodeError):
            # Cache file corrupted or unreadable, rebuild
            pass
        else:
            # Verify cache version matches
            if cached_data.get("_version") == COMPONENTS_GRAPH_CACHE_VERSION:
                # Verify cache is for current component state
                cache_key = get_components_graph_cache_key()
                if cached_data.get("_cache_key") == cache_key:
                    return cached_data.get("graph", {})
                # Cache key mismatch - stale cache, rebuild
            # Cache version mismatch - incompatible format, rebuild

    from esphome import const
    from esphome.core import CORE
    from esphome.loader import ComponentManifest, get_component, get_platform

    # The root directory of the repo
    root = Path(root_path)
    components_dir = root / ESPHOME_COMPONENTS_PATH
    # Fake some directory so that get_component works
    CORE.config_path = root
    # Various configuration to capture different outcomes used by `AUTO_LOAD` function.
    KEY_CORE = const.KEY_CORE
    KEY_TARGET_FRAMEWORK = const.KEY_TARGET_FRAMEWORK
    KEY_TARGET_PLATFORM = const.KEY_TARGET_PLATFORM
    PLATFORM_ESP32 = const.PLATFORM_ESP32
    PLATFORM_ESP8266 = const.PLATFORM_ESP8266

    TARGET_CONFIGURATIONS = [
        {KEY_TARGET_FRAMEWORK: None, KEY_TARGET_PLATFORM: None},
        {KEY_TARGET_FRAMEWORK: "arduino", KEY_TARGET_PLATFORM: None},
        {KEY_TARGET_FRAMEWORK: "esp-idf", KEY_TARGET_PLATFORM: None},
        {KEY_TARGET_FRAMEWORK: None, KEY_TARGET_PLATFORM: PLATFORM_ESP32},
        {KEY_TARGET_FRAMEWORK: None, KEY_TARGET_PLATFORM: PLATFORM_ESP8266},
    ]
    CORE.data[KEY_CORE] = TARGET_CONFIGURATIONS[0]

    components_graph = {}
    platforms = []
    components: list[tuple[ComponentManifest, str, Path]] = []

    for path in components_dir.iterdir():
        if not path.is_dir():
            continue
        if not (path / "__init__.py").is_file():
            continue
        name = path.name
        comp = get_component(name)
        if comp is None:
            raise RuntimeError(
                f"Cannot find component {name}. Make sure current path is pip installed ESPHome"
            )

        components.append((comp, name, path))
        if comp.is_platform_component:
            platforms.append(name)

    platforms = set(platforms)

    for comp, name, path in components:
        for dependency in comp.dependencies:
            add_item_to_components_graph(
                components_graph, dependency.split(".")[0], name
            )

        for target_config in TARGET_CONFIGURATIONS:
            CORE.data[KEY_CORE] = target_config
            for item in resolve_auto_load(comp.auto_load, config=None):
                add_item_to_components_graph(components_graph, item, name)
        # restore config
        CORE.data[KEY_CORE] = TARGET_CONFIGURATIONS[0]

        for platform_path in path.iterdir():
            platform_name = platform_path.stem
            if platform_name == name or platform_name not in platforms:
                continue
            platform = get_platform(platform_name, name)
            if platform is None:
                continue

            add_item_to_components_graph(components_graph, platform_name, name)

            for dependency in platform.dependencies:
                add_item_to_components_graph(
                    components_graph, dependency.split(".")[0], name
                )

            for target_config in TARGET_CONFIGURATIONS:
                CORE.data[KEY_CORE] = target_config
                for item in resolve_auto_load(platform.auto_load, config={}):
                    add_item_to_components_graph(components_graph, item, name)
            # restore config
            CORE.data[KEY_CORE] = TARGET_CONFIGURATIONS[0]

    # Save to cache with version and cache key for validation
    cache_data = {
        "_version": COMPONENTS_GRAPH_CACHE_VERSION,
        "_cache_key": get_components_graph_cache_key(),
        "graph": components_graph,
    }
    cache_file.parent.mkdir(exist_ok=True)
    cache_file.write_text(json.dumps(cache_data))

    return components_graph


def find_children_of_component(
    components_graph: dict[str, list[str]], component_name: str, depth: int = 0
) -> list[str]:
    """Find all components that depend on the given component (recursively).

    Args:
        components_graph: Graph mapping parent components to their children
        component_name: Component name to find children for
        depth: Current recursion depth (max 10)

    Returns:
        List of all dependent component names (may contain duplicates removed at end)
    """
    if component_name not in components_graph:
        return []

    children = []

    for child in components_graph[component_name]:
        children.append(child)
        if depth < 10:
            children.extend(
                find_children_of_component(components_graph, child, depth + 1)
            )
    # Remove duplicate values
    return list(set(children))


def get_components_with_dependencies(
    files: list[str], get_dependencies: bool = False
) -> list[str]:
    """Get component names from files, optionally including their dependencies.

    Args:
        files: List of file paths
        get_dependencies: If True, include all dependent components

    Returns:
        Sorted list of component names
    """
    components = extract_component_names_from_files(files)

    if get_dependencies:
        components_graph = create_components_graph()

        all_components = components.copy()
        for c in components:
            all_components.extend(find_children_of_component(components_graph, c))
        # Remove duplicate values
        all_changed_components = list(set(all_components))

        return sorted(all_changed_components)

    return sorted(components)


def get_all_component_files() -> list[str]:
    """Get all component and test files from git.

    Returns:
        List of all component and test file paths
    """
    files = git_ls_files()
    return list(filter(filter_component_and_test_files, files))


def get_all_components() -> list[str]:
    """Get all component names.

    This function uses git to find all component files and extracts the component names.
    It returns the same list as calling list-components.py without arguments.

    Returns:
        List of all component names
    """
    return get_components_with_dependencies(get_all_component_files(), False)


def core_changed(files: list[str]) -> bool:
    """Check if any core C++ or Python files have changed.

    Args:
        files: List of file paths to check

    Returns:
        True if any core C++ or Python files have changed
    """
    return any(
        f.startswith("esphome/core/") and f.endswith(CPP_AND_PYTHON_FILE_EXTENSIONS)
        for f in files
    )


def base_python_changed(files: list[str]) -> bool:
    """Check if any Python file directly in esphome/ has changed.

    Matches top-level modules and stubs (.py and .pyi) like esphome/config.py
    and esphome/yaml_util.py but not files in subdirectories such as
    esphome/components/ or esphome/dashboard/.

    Args:
        files: List of file paths to check

    Returns:
        True if any top-level esphome Python file has changed
    """
    return any(
        f.startswith("esphome/")
        and f.endswith(PYTHON_FILE_EXTENSIONS)
        and "/" not in f.removeprefix("esphome/")
        for f in files
    )


# Shared C++ unit test SDK directories and the component test suites that consume them.
# Test suites whose manifest override depends on speaker also belong in this list.
CPP_UNIT_TEST_SHARED_SDK_CONSUMERS = {
    "tests/components/speaker_source/__sdk/": (
        "audio_http",
        "loopback",
        "ring_buffer",
        "rtttl",
        "speaker",
        "speaker_source",
    ),
}


def get_cpp_changed_components(files: list[str]) -> list[str]:
    """Get components whose C++ unit tests are affected by changed files.

    This function analyzes a list of changed files and determines which components
    are affected. It handles two scenarios:

    1. Test files changed (tests/components/<component>/*.cpp or __init__.py):
       - Adds the component to the affected list
       - Only that component needs to be tested

    2. Component files changed (esphome/components/<component>/*.cpp or *.py):
       - Adds the component to the affected list
       - Also adds all components that depend on this component (recursively)
       - This ensures that changes propagate to dependent components

    Python files count because a component's Python code decides which
    sources and defines end up in the host test build. Components without
    C++ test sources are dropped so CI does not schedule the job for nothing.

    Args:
        files: List of changed file paths; irrelevant ones are ignored

    Returns:
        Sorted list of component names that need C++ unit tests run
    """
    components_graph = create_components_graph()
    tests_dir = Path(root_path) / ESPHOME_TESTS_COMPONENTS_PATH
    affected: set[str] = set()
    for file in files:
        if not filter_cpp_unit_test_files(file):
            continue
        shared_consumers = next(
            (
                consumers
                for prefix, consumers in CPP_UNIT_TEST_SHARED_SDK_CONSUMERS.items()
                if file.startswith(prefix)
            ),
            None,
        )
        if shared_consumers is not None:
            affected.update(shared_consumers)
            continue
        parts = file.split("/")
        if len(parts) < 4:
            continue
        component = parts[2]
        affected.add(component)
        if file.startswith(ESPHOME_COMPONENTS_PATH):
            affected.update(find_children_of_component(components_graph, component))
    return sorted(c for c in affected if has_cpp_unit_tests(c, tests_dir))


def lpt_partition(
    items: list[str],
    weights: dict[str, float],
    count: int,
    groups: list[list[str]] | None = None,
) -> list[list[str]]:
    """Partition items into `count` weight-balanced groups (LPT greedy).

    Heaviest item first into the lightest group. Ties keep input order, so
    pass pre-sorted items for deterministic output. `groups` continues an
    earlier partition instead of starting empty, and then sets the group count.
    script/clang-tidy's split_list is the unweighted sibling that deals files
    out in turn.
    """
    groups = [list(g) for g in groups] if groups else [[] for _ in range(count)]
    group_weights = [sum(weights[i] for i in g) for g in groups]
    for item in sorted(items, key=lambda i: -weights[i]):
        lightest = min(range(len(groups)), key=group_weights.__getitem__)
        groups[lightest].append(item)
        group_weights[lightest] += weights[item]
    return groups
