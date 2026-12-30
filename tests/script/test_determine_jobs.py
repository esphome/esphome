"""Unit tests for script/determine-jobs.py module."""

from collections.abc import Generator
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
from unittest.mock import Mock, patch

import pytest
import yaml

# Add the script directory to Python path so we can import the module
script_dir = str((Path(__file__).parent / ".." / ".." / "script").resolve())
sys.path.insert(0, script_dir)

# Import helpers module for patching
import helpers  # noqa: E402

import script.helpers  # noqa: E402

spec = importlib.util.spec_from_file_location(
    "determine_jobs", str(Path(script_dir) / "determine-jobs.py")
)
determine_jobs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(determine_jobs)


@pytest.fixture
def mock_determine_integration_tests() -> Generator[Mock, None, None]:
    """Mock determine_integration_tests."""
    with patch.object(determine_jobs, "determine_integration_tests") as mock:
        yield mock


@pytest.fixture
def mock_should_run_clang_tidy() -> Generator[Mock, None, None]:
    """Mock should_run_clang_tidy from helpers."""
    with patch.object(determine_jobs, "should_run_clang_tidy") as mock:
        yield mock


@pytest.fixture
def mock_should_run_clang_format() -> Generator[Mock, None, None]:
    """Mock should_run_clang_format from helpers."""
    with patch.object(determine_jobs, "should_run_clang_format") as mock:
        yield mock


@pytest.fixture
def mock_should_run_python_linters() -> Generator[Mock, None, None]:
    """Mock should_run_python_linters from helpers."""
    with patch.object(determine_jobs, "should_run_python_linters") as mock:
        yield mock


@pytest.fixture
def mock_should_run_import_time() -> Generator[Mock, None, None]:
    """Mock should_run_import_time from determine_jobs."""
    with patch.object(determine_jobs, "should_run_import_time") as mock:
        yield mock


@pytest.fixture
def mock_should_run_device_builder() -> Generator[Mock, None, None]:
    """Mock should_run_device_builder from determine_jobs."""
    with patch.object(determine_jobs, "should_run_device_builder") as mock:
        yield mock


@pytest.fixture
def mock_esp32_platformio_components_to_test() -> Generator[Mock, None, None]:
    """Mock esp32_platformio_components_to_test from determine_jobs.

    main() drives both the ``esp32_platformio`` boolean output and the
    ``esp32_platformio_components`` CSV from this one function.
    """
    with patch.object(determine_jobs, "esp32_platformio_components_to_test") as mock:
        yield mock


@pytest.fixture
def mock_esp8266_native_components_to_test() -> Generator[Mock, None, None]:
    """Mock esp8266_native_components_to_test from determine_jobs.

    main() drives both the ``esp8266_native`` boolean output and the
    ``esp8266_native_components`` CSV from this one function.
    """
    with patch.object(determine_jobs, "esp8266_native_components_to_test") as mock:
        yield mock


@pytest.fixture
def mock_windows_build_matrix() -> Generator[Mock, None, None]:
    """Mock windows_build_matrix from determine_jobs (the ``windows_build_matrix`` output)."""
    with patch.object(determine_jobs, "windows_build_matrix") as mock:
        yield mock


@pytest.fixture
def mock_determine_cpp_unit_tests() -> Generator[Mock, None, None]:
    """Mock determine_cpp_unit_tests from helpers."""
    with patch.object(determine_jobs, "determine_cpp_unit_tests") as mock:
        yield mock


@pytest.fixture
def mock_changed_files() -> Generator[Mock, None, None]:
    """Mock changed_files for memory impact detection."""
    with patch.object(determine_jobs, "changed_files") as mock:
        # Default to empty list
        mock.return_value = []
        yield mock


@pytest.fixture
def mock_target_branch_dev() -> Generator[Mock, None, None]:
    """Mock get_target_branch to return 'dev' for memory impact tests."""
    with patch.object(determine_jobs, "get_target_branch", return_value="dev") as mock:
        yield mock


@pytest.fixture(autouse=True)
def clear_determine_jobs_caches() -> None:
    """Clear all cached functions before each test."""
    determine_jobs._is_clang_tidy_full_scan.cache_clear()
    determine_jobs._component_has_tests.cache_clear()
    determine_jobs._cached_components_closure.cache_clear()


def test_main_all_tests_should_run(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_esp8266_native_components_to_test: Mock,
    mock_windows_build_matrix: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test when all tests should run."""
    # Ensure we're not in GITHUB_ACTIONS mode for this test
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (True, [])
    mock_should_run_clang_tidy.return_value = True
    mock_should_run_clang_format.return_value = True
    mock_should_run_python_linters.return_value = True
    mock_should_run_import_time.return_value = True
    mock_should_run_device_builder.return_value = True
    mock_esp32_platformio_components_to_test.return_value = ["api", "esp32"]
    mock_esp8266_native_components_to_test.return_value = ["api", "logger"]
    mock_windows_build_matrix.return_value = [{"target": "esp8266-ard"}]
    mock_determine_cpp_unit_tests.return_value = (False, ["wifi", "api", "sensor"])

    # Mock changed_files to return non-component files (to avoid memory impact)
    # Memory impact only runs when component C++ files change
    mock_changed_files.return_value = [
        "esphome/config.py",
        "esphome/helpers.py",
    ]

    # Stable, deterministic stand-in for the tests/integration/ glob so the
    # bucket assertions don't drift with the real test count.
    fake_test_files = [f"tests/integration/test_{i:03d}.py" for i in range(15)]

    # Run main function with mocked argv
    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(
            determine_jobs,
            "all_integration_test_files",
            return_value=fake_test_files,
        ),
        patch.object(
            determine_jobs,
            "load_integration_durations",
            return_value=dict.fromkeys(fake_test_files, 200.0),
        ),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=["wifi", "api", "sensor"],
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: (
                ["wifi", "api"] if not deps else ["wifi", "api", "sensor"]
            ),
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["wifi", "api", "sensor"]], {}),
        ),
    ):
        determine_jobs.main()

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    assert output["integration_tests"] is True
    assert output["integration_run_all"] is True
    # run_all=True expands to the full glob; balance and naming are pinned
    # by the unit tests, main() only needs to round-trip the structure
    assert isinstance(output["integration_test_buckets"], list)
    bucket_files = [f for b in output["integration_test_buckets"] for f in b["tests"]]
    assert sorted(bucket_files) == fake_test_files
    assert output["clang_tidy"] is True
    assert output["clang_tidy_mode"] in ["nosplit", "split"]
    assert output["clang_format"] is True
    assert output["python_linters"] is True
    assert output["import_time"] is True
    assert output["device_builder"] is True
    assert output["esp32_platformio"] is True
    assert output["esp32_platformio_components"] == "api,esp32"
    assert output["esp8266_native"] is True
    assert output["esp8266_native_components"] == "api,logger"
    assert output["windows_build_matrix"] == [{"target": "esp8266-ard"}]
    assert output["changed_components"] == ["wifi", "api", "sensor"]
    # changed_components_with_tests will only include components that actually have test files
    assert "changed_components_with_tests" in output
    assert isinstance(output["changed_components_with_tests"], list)
    # component_test_count matches number of components with tests
    assert output["component_test_count"] == len(
        output["changed_components_with_tests"]
    )
    # changed_cpp_file_count should be present
    assert "changed_cpp_file_count" in output
    assert isinstance(output["changed_cpp_file_count"], int)
    # memory_impact should be false (no component C++ files changed)
    assert "memory_impact" in output
    assert output["memory_impact"]["should_run"] == "false"
    assert output["cpp_unit_tests_run_all"] is False
    assert output["cpp_unit_tests_components"] == ["wifi", "api", "sensor"]
    # component_test_batches should be a list of matrix entries carrying the
    # space-separated component list and the toolchain-need flags
    assert "component_test_batches" in output
    assert isinstance(output["component_test_batches"], list)
    for batch in output["component_test_batches"]:
        assert isinstance(batch, dict)
        # Should contain at least one component (no empty batches)
        assert len(batch["components"]) > 0
        assert isinstance(batch["needs_idf"], bool)
        assert isinstance(batch["check_idf_py"], bool)
        assert isinstance(batch["needs_nrf"], bool)
        assert isinstance(batch["needs_arduino8266"], bool)


def _batch(components: str, idf: bool, check: bool, a8266: bool) -> dict:
    return {
        "components": components,
        "needs_idf": idf,
        "check_idf_py": check,
        "needs_nrf": False,
        "needs_arduino8266": a8266,
    }


@pytest.mark.parametrize(
    ("batches", "component_platforms", "validate_only", "expected"),
    [
        # The compile stage builds test-<variant>.<platform>.yaml too, so a
        # component tested on esp8266 only by a variant still needs the toolchain.
        (
            [["safe_mode"]],
            {"safe_mode": {"esp8266-ard"}},
            set(),
            [_batch("safe_mode", idf=False, check=False, a8266=True)],
        ),
        # Only the first esp32 batch runs the idf.py equivalence check.
        (
            [["a"], ["b"], ["c"]],
            {"a": {"esp8266-ard"}, "b": {"esp32-idf"}, "c": {"esp32-c3-idf"}},
            set(),
            [
                _batch("a", idf=False, check=False, a8266=True),
                _batch("b", idf=True, check=True, a8266=False),
                _batch("c", idf=True, check=False, a8266=False),
            ],
        ),
        # A validate-only batch never compiles, so the next esp32 batch runs it.
        (
            [["b"], ["c"]],
            {"b": {"esp32-idf"}, "c": {"esp32-c3-idf"}},
            {"b"},
            [
                _batch("b", idf=True, check=False, a8266=False),
                _batch("c", idf=True, check=True, a8266=False),
            ],
        ),
    ],
    ids=["variant", "idf-check-once", "idf-check-skips-validate-only"],
)
def test_main_batch_flags(
    batches: list[list[str]],
    component_platforms: dict[str, set[str]],
    validate_only: set[str],
    expected: list[dict],
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_esp8266_native_components_to_test: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Each batch carries the toolchain flags its test platforms need."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_esp8266_native_components_to_test.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])
    mock_changed_files.return_value = ["esphome/components/safe_mode/__init__.py"]

    def platforms(component: str, *, base_only: bool = True) -> set[str]:
        return set() if base_only else component_platforms[component]

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=[c for batch in batches for c in batch],
        ),
        patch.object(
            determine_jobs,
            "_component_change_is_validate_only",
            side_effect=lambda component, changed: component in validate_only,
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            return_value=[c for batch in batches for c in batch],
        ),
        patch.object(determine_jobs, "_component_has_tests", return_value=True),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs, "create_intelligent_batches", return_value=(batches, {})
        ),
        patch.object(
            determine_jobs, "get_component_test_platforms", side_effect=platforms
        ),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)
    assert output["component_test_batches"] == expected


def test_main_no_tests_should_run(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_esp8266_native_components_to_test: Mock,
    mock_windows_build_matrix: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test when no tests should run."""
    # Ensure we're not in GITHUB_ACTIONS mode for this test
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_esp8266_native_components_to_test.return_value = []
    mock_windows_build_matrix.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # Mock changed_files to return no component files
    mock_changed_files.return_value = []

    # Run main function with mocked argv
    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([], {}),
        ),
    ):
        determine_jobs.main()

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    assert output["integration_tests"] is False
    assert output["integration_test_buckets"] == []
    assert output["clang_tidy"] is False
    assert output["clang_tidy_mode"] == "disabled"
    assert output["clang_format"] is False
    assert output["python_linters"] is False
    assert output["import_time"] is False
    assert output["device_builder"] is False
    assert output["esp32_platformio"] is False
    assert output["esp32_platformio_components"] == ""
    assert output["esp8266_native"] is False
    assert output["esp8266_native_components"] == ""
    assert output["windows_build_matrix"] == []
    assert output["changed_components"] == []
    assert output["changed_components_with_tests"] == []
    assert output["component_test_count"] == 0
    # changed_cpp_file_count should be 0
    assert output["changed_cpp_file_count"] == 0
    # memory_impact should be present
    assert "memory_impact" in output
    assert output["memory_impact"]["should_run"] == "false"
    assert output["cpp_unit_tests_run_all"] is False
    assert output["cpp_unit_tests_components"] == []
    # component_test_batches should be empty list
    assert "component_test_batches" in output
    assert output["component_test_batches"] == []


def test_main_esp_idf_infra_change_folds_esp32(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """An ESP-IDF infra-only change folds the `esp32` component into the matrix,
    so the default native-IDF build path is still compiled."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # IDF build generator changed; no component changed.
    mock_changed_files.return_value = ["esphome/build_gen/espidf.py"]

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
        # esp32 has tests on disk, but pin it so the fold-in isn't coupled to layout.
        patch.object(determine_jobs, "_component_has_tests", return_value=True),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs, "create_intelligent_batches", return_value=([], {})
        ),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)
    # Only `esp32` is folded in (not the whole representative set), and it's
    # grouped, not isolated (infra changed, not the component).
    assert output["changed_components_with_tests"] == ["esp32"]
    assert output["directly_changed_components_with_tests"] == []
    assert output["component_test_count"] == 1


def test_main_with_branch_argument(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test with branch argument."""
    # Ensure we're not in GITHUB_ACTIONS mode for this test
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = True
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = True
    mock_should_run_import_time.return_value = True
    mock_should_run_device_builder.return_value = True
    mock_esp32_platformio_components_to_test.return_value = ["esp32"]
    mock_determine_cpp_unit_tests.return_value = (False, ["mqtt"])

    # Mock changed_files to return non-component files (to avoid memory impact)
    # Memory impact only runs when component C++ files change
    mock_changed_files.return_value = ["esphome/config.py"]

    with (
        patch("sys.argv", ["script.py", "-b", "main"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(determine_jobs, "get_changed_components", return_value=["mqtt"]),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=["mqtt"]
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["mqtt"]], {}),
        ),
    ):
        determine_jobs.main()

    # Check that functions were called with branch
    mock_determine_integration_tests.assert_called_once_with("main")
    mock_should_run_clang_tidy.assert_called_once_with("main")
    mock_should_run_clang_format.assert_called_once_with("main")
    mock_should_run_python_linters.assert_called_once_with("main")
    mock_should_run_import_time.assert_called_once_with("main")
    mock_should_run_device_builder.assert_called_once_with("main")
    mock_esp32_platformio_components_to_test.assert_called_once_with("main")

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    assert output["integration_tests"] is False
    assert output["integration_test_buckets"] == []
    assert output["clang_tidy"] is True
    assert output["clang_tidy_mode"] in ["nosplit", "split"]
    assert output["clang_format"] is False
    assert output["python_linters"] is True
    assert output["import_time"] is True
    assert output["device_builder"] is True
    assert output["esp32_platformio"] is True
    assert output["esp32_platformio_components"] == "esp32"
    assert output["changed_components"] == ["mqtt"]
    # changed_components_with_tests will only include components that actually have test files
    assert "changed_components_with_tests" in output
    assert isinstance(output["changed_components_with_tests"], list)
    # component_test_count matches number of components with tests
    assert output["component_test_count"] == len(
        output["changed_components_with_tests"]
    )
    # changed_cpp_file_count should be present
    assert "changed_cpp_file_count" in output
    assert isinstance(output["changed_cpp_file_count"], int)
    # memory_impact should be false (no component C++ files changed)
    assert "memory_impact" in output
    assert output["memory_impact"]["should_run"] == "false"
    assert output["cpp_unit_tests_run_all"] is False
    assert output["cpp_unit_tests_components"] == ["mqtt"]


def test_compute_integration_test_buckets_empty() -> None:
    """No integration tests scheduled => (False, [])."""
    run, buckets = determine_jobs._compute_integration_test_buckets(False, [])
    assert run is False
    assert buckets == []


def _buckets(
    all_files: list[str],
    durations: dict[str, float],
    run_all: bool,
    selected: list[str] | None = None,
) -> list[dict]:
    """Compute buckets against a fixed set of test files and recorded durations."""
    with (
        patch.object(
            determine_jobs, "all_integration_test_files", return_value=all_files
        ),
        patch.object(
            determine_jobs, "load_integration_durations", return_value=durations
        ),
    ):
        run, buckets = determine_jobs._compute_integration_test_buckets(
            run_all, selected or []
        )
    assert run is True
    return buckets


def _slices(buckets: list[dict]) -> dict[str, int]:
    return {f: b["slice"] for b in buckets for f in b["tests"]}


def test_compute_integration_test_buckets_below_threshold() -> None:
    """A small explicit list (<= threshold) => one 1/1 job with that list."""
    files = [f"tests/integration/test_{name}.py" for name in ("c", "a", "b")]
    buckets = _buckets(files, {}, False, files)
    assert [(b["name"], b["tests"]) for b in buckets] == [("1/1", sorted(files))]


def test_compute_integration_test_buckets_at_threshold_stays_single() -> None:
    """Exactly INTEGRATION_TESTS_SPLIT_THRESHOLD files => still one job
    (the split kicks in only when count is strictly greater than threshold)."""
    files = [
        f"tests/integration/test_{i:02d}.py"
        for i in range(determine_jobs.INTEGRATION_TESTS_SPLIT_THRESHOLD)
    ]
    buckets = _buckets(files, {}, False, files)
    assert [(b["name"], b["tests"]) for b in buckets] == [("1/1", sorted(files))]


def test_compute_integration_test_buckets_small_run_restores_heaviest_slice() -> None:
    """A single small job restores the slice holding most of its test time."""
    files = [f"tests/integration/test_{i:02d}.py" for i in range(20)]
    durations = dict.fromkeys(files, 100.0)
    heavy, light = files[0], files[1]
    durations[heavy] = 300.0
    full = _slices(_buckets(files, durations, True))
    assert full[heavy] != full[light]
    buckets = _buckets(files, durations, False, [heavy, light])
    assert len(buckets) == 1
    assert buckets[0]["slice"] == full[heavy]


def test_compute_integration_test_buckets_just_over_threshold_splits() -> None:
    """One file over the threshold fans out fully when the weights demand it."""
    n = determine_jobs.INTEGRATION_TESTS_SPLIT_THRESHOLD + 1
    files = [f"tests/integration/test_{i:02d}.py" for i in range(n)]
    buckets = _buckets(files, dict.fromkeys(files, 200.0), False, files)
    # threshold+1 files x 200s caps at the maximum bucket count.
    n_buckets = determine_jobs.INTEGRATION_TESTS_SPLIT_BUCKETS
    assert [b["name"] for b in buckets] == [
        f"{i + 1}/{n_buckets}" for i in range(n_buckets)
    ]
    assert [b["slice"] for b in buckets] == list(range(n_buckets))
    union = sorted(path for b in buckets for path in b["tests"])
    assert union == sorted(files)
    # Equal weights => bucket sizes are balanced (difference at most 1).
    sizes = [len(b["tests"]) for b in buckets]
    assert max(sizes) - min(sizes) <= 1


def test_compute_integration_test_buckets_full_run_one_slice_per_bucket() -> None:
    """A full run saves slice i from bucket i."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(40)]
    durations = {f: 20.0 + (i % 7) * 15.0 for i, f in enumerate(files)}
    buckets = _buckets(files, durations, True)
    assert [b["slice"] for b in buckets] == list(range(len(buckets)))
    assert sorted(f for b in buckets for f in b["tests"]) == files


def test_compute_integration_test_buckets_partial_run_restores_its_slices() -> None:
    """Each partial-run job holds tests of one full-run bucket and restores that
    bucket's slice, so no job needs a second slice."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(40)]
    durations = {f: 20.0 + (i % 7) * 15.0 for i, f in enumerate(files)}
    full = _slices(_buckets(files, durations, True))
    selected = files[::3]
    buckets = _buckets(files, durations, False, selected)
    assert len(buckets) > 1
    assert len({b["slice"] for b in buckets}) == len(buckets)
    for b in buckets:
        assert {full[f] for f in b["tests"]} == {b["slice"]}
    assert sorted(f for b in buckets for f in b["tests"]) == sorted(selected)


def test_compute_integration_test_buckets_new_file_keeps_recorded_slices() -> None:
    """A test file a pull request adds has no recorded duration; it must not move
    the recorded files off the slices dev's full run saved for them."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(40)]
    durations = {f: 20.0 + (i % 7) * 15.0 for i, f in enumerate(files)}
    before = _slices(_buckets(files, durations, True))
    added = "tests/integration/test_000_new.py"
    after = _slices(_buckets(sorted([*files, added]), durations, True))
    assert {f: after[f] for f in files} == before
    assert added in after


def test_compute_integration_test_buckets_deleted_file_keeps_recorded_slices() -> None:
    """A recorded test file a pull request deletes stays in the layout as a
    placeholder, so the remaining files keep their slices; it is not run."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(40)]
    durations = {f: 20.0 + (i % 7) * 15.0 for i, f in enumerate(files)}
    before = _slices(_buckets(files, durations, True))
    deleted = files[5]
    remaining = [f for f in files if f != deleted]
    after = _slices(_buckets(remaining, durations, True))
    assert after == {f: before[f] for f in remaining}


def test_compute_integration_test_buckets_run_all_with_empty_glob_disables_run() -> (
    None
):
    """run_all=True but glob returns no files => run suppressed (otherwise
    pytest would collect tests outside tests/integration/)."""
    with patch.object(determine_jobs, "all_integration_test_files", return_value=[]):
        run, buckets = determine_jobs._compute_integration_test_buckets(True, [])
    assert run is False
    assert buckets == []


def test_determine_integration_tests(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test determine_integration_tests function."""
    # Core C++ files trigger run_all
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/core/component.cpp"]
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is True
        assert test_files == []

    # Core Python files trigger run_all
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/core/config.py"]
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is True
        assert test_files == []

    # Dependency pins and the session init fixture trigger run_all
    for trigger in sorted(determine_jobs.INTEGRATION_TESTS_TRIGGER_FILES):
        with patch.object(determine_jobs, "changed_files", return_value=[trigger]):
            run_all, test_files = determine_jobs.determine_integration_tests()
            assert run_all is True
            assert test_files == []

    # Python files directly in esphome/ do NOT trigger tests
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/config.py"]
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == []

    # Python files in subdirectories (not core) do NOT trigger tests
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["esphome/analyze_memory/helpers.py"],
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == []


def test_determine_integration_tests_with_branch() -> None:
    """Test determine_integration_tests with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        run_all, test_files = determine_jobs.determine_integration_tests("release")
        mock_changed.assert_called_once_with("release")
        assert run_all is False
        assert test_files == []


def test_determine_integration_tests_component_dependency() -> None:
    """Test that integration tests return specific test files when components used in fixtures change."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["esphome/components/api/api.cpp"],
        ),
        patch.object(determine_jobs, "get_fixture_to_test_files") as mock_fixture_map,
        patch.object(
            determine_jobs, "get_integration_test_files_for_components"
        ) as mock_test_files,
    ):
        mock_fixture_map.return_value = {}
        mock_test_files.return_value = [
            "tests/integration/test_api.py",
            "tests/integration/test_sensor.py",
        ]
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == [
            "tests/integration/test_api.py",
            "tests/integration/test_sensor.py",
        ]


def test_determine_integration_tests_component_only_affected_tests() -> None:
    """Test that only tests using the changed component are returned."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["esphome/components/modbus/modbus.cpp"],
        ),
        patch.object(determine_jobs, "get_fixture_to_test_files", return_value={}),
        patch.object(
            determine_jobs, "get_integration_test_files_for_components"
        ) as mock_test_files,
    ):
        mock_test_files.return_value = [
            "tests/integration/test_uart_mock_modbus.py",
        ]
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == ["tests/integration/test_uart_mock_modbus.py"]
        # Verify it was called with the right component
        mock_test_files.assert_called_once_with({"modbus"})


def test_determine_integration_tests_infra_file_runs_all() -> None:
    """Test that changing infrastructure files (conftest.py, etc.) runs all tests."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["tests/integration/conftest.py"],
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is True
        assert test_files == []


def test_determine_integration_tests_readme_does_not_run_all() -> None:
    """Test that changing README.md does not trigger integration tests."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["tests/integration/README.md"],
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == []


def test_determine_integration_tests_changed_test_file() -> None:
    """Test that changing a specific test file only runs that test."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["tests/integration/test_syslog.py"],
        ),
        patch.object(determine_jobs, "get_fixture_to_test_files", return_value={}),
        patch.object(
            determine_jobs,
            "get_integration_test_files_for_components",
            return_value=[],
        ),
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == ["tests/integration/test_syslog.py"]


def test_determine_integration_tests_deleted_test_file_skipped() -> None:
    """A test file the PR deletes is in the diff but must not be handed to pytest."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=[
                "tests/integration/test_syslog.py",
                "tests/integration/test_removed_by_this_pr.py",
            ],
        ),
        patch.object(determine_jobs, "get_fixture_to_test_files", return_value={}),
        patch.object(
            determine_jobs,
            "get_integration_test_files_for_components",
            return_value=[],
        ),
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == ["tests/integration/test_syslog.py"]


def test_determine_integration_tests_changed_fixture_yaml() -> None:
    """Test that changing a fixture YAML runs the corresponding test file."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["tests/integration/fixtures/uart_mock_modbus.yaml"],
        ),
        patch.object(determine_jobs, "get_fixture_to_test_files") as mock_fixture_map,
        patch.object(
            determine_jobs,
            "get_integration_test_files_for_components",
            return_value=[],
        ),
    ):
        mock_fixture_map.return_value = {
            "uart_mock_modbus": frozenset(
                {"tests/integration/test_uart_mock_modbus.py"}
            ),
        }
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is False
        assert test_files == ["tests/integration/test_uart_mock_modbus.py"]


def test_determine_integration_tests_non_yaml_fixture_runs_all() -> None:
    """Test that non-YAML changes under fixtures/ (e.g., external_components) run all tests."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=[
            "tests/integration/fixtures/external_components/test_component/__init__.py"
        ],
    ):
        run_all, test_files = determine_jobs.determine_integration_tests()
        assert run_all is True
        assert test_files == []


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        ([], False),  # Nothing changed
        (["esphome/core.cpp"], True),  # C++ file changed
        (["README.md"], False),  # No C++ files changed
        ([".clang-tidy"], True),  # clang-tidy config changed - full scan
        (["platformio.ini"], True),  # build config changed - full scan
        (["requirements_dev.txt"], True),  # clang-tidy version source changed
        (["sdkconfig.defaults"], True),  # sdkconfig changed - full scan
        (["sdkconfig.defaults.esp32c6"], True),  # per-target sdkconfig changed
        (["esphome/idf_component.yml"], True),  # idf managed deps changed
        (["platformio.ini", "README.md"], True),  # config + non-C++
    ],
)
def test_should_run_clang_tidy(
    changed_files: list[str],
    expected_result: bool,
) -> None:
    """Test should_run_clang_tidy function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        result = determine_jobs.should_run_clang_tidy()
        assert result == expected_result


def test_should_run_clang_tidy_with_branch() -> None:
    """Test should_run_clang_tidy with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_clang_tidy("release")
        # changed_files is queried against the given branch by both the
        # config-file full-scan check and the C++ extension check.
        mock_changed.assert_called_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        (["esphome/core.py"], True),
        (["script/test.py"], True),
        (["esphome/test.pyi"], True),  # .pyi files should trigger
        (["requirements_test.txt"], True),
        (["requirements.txt"], True),
        (["pyproject.toml"], True),
        (["requirements_dev.txt"], False),
        (["README.md"], False),
        ([], False),
    ],
)
def test_should_run_python_linters(
    changed_files: list[str], expected_result: bool
) -> None:
    """Test should_run_python_linters function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        result = determine_jobs.should_run_python_linters()
        assert result == expected_result


def test_should_run_python_linters_with_branch() -> None:
    """Test should_run_python_linters with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_python_linters("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        # esphome Python files trigger the check
        (["esphome/__main__.py"], True),
        (["esphome/components/wifi/__init__.py"], True),
        (["esphome/core/config.py"], True),
        (["esphome/types.pyi"], True),
        # Dependency declarations and the check's own files trigger
        (["requirements.txt"], True),
        (["requirements_dev.txt"], True),
        (["requirements_test.txt"], True),
        (["pyproject.toml"], True),
        (["script/check_import_time.py"], True),
        (["script/import_time_budget.json"], True),
        # Mixed: any triggering file is enough
        (["docs/README.md", "esphome/config.py"], True),
        # Python files outside esphome/ don't trigger
        (["script/some_other_script.py"], False),
        (["tests/script/test_determine_jobs.py"], False),
        # Non-Python changes don't trigger
        (["esphome/core/component.cpp"], False),
        (["tests/components/wifi/test.esp32-idf.yaml"], False),
        (["README.md"], False),
        ([], False),
    ],
)
def test_should_run_import_time(
    changed_files: list[str], expected_result: bool
) -> None:
    """Test should_run_import_time function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        result = determine_jobs.should_run_import_time()
        assert result == expected_result


def test_should_run_import_time_with_branch() -> None:
    """Test should_run_import_time with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_import_time("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        # The platforms that pin the board package versions trigger
        (["esphome/components/esp32/__init__.py"], True),
        (["esphome/components/esp32/boards.py"], True),
        (["esphome/components/rp2/__init__.py"], True),
        (["esphome/components/rp2/generate_boards.py"], True),
        # The generators trigger
        (["script/generate-esp32-boards.py"], True),
        (["script/generate-rp2-boards.py"], True),
        # Mixed: any triggering file is enough
        (["README.md", "esphome/components/rp2/boards.py"], True),
        # Other components, similarly named ones and unrelated files don't trigger
        (["esphome/components/esp32_ble/__init__.py"], False),
        (["esphome/components/rp2040_pwm/output.py"], False),
        (["tests/components/rp2/test.rp2040-ard.yaml"], False),
        (["esphome/core/config.py"], False),
        ([".agents/skills/hardware-test/SKILL.md"], False),
        ([], False),
    ],
)
def test_should_run_board_lists(
    changed_files: list[str], expected_result: bool
) -> None:
    """Test should_run_board_lists function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        assert determine_jobs.should_run_board_lists() == expected_result


def test_should_run_board_lists_with_branch() -> None:
    """Test should_run_board_lists with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_board_lists("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("path", "expected_result"),
    [
        # Exact-file matches in the CI-irrelevant set.
        (".yamllint", True),
        (".github/dependabot.yml", True),
        # Other top-level workflow files are irrelevant; ci.yml itself is not.
        (".github/workflows/codeql.yml", True),
        (".github/workflows/release.yml", True),
        (".github/workflows/ci.yml", False),
        # Nested files under workflows/ are not matched by the single-star glob.
        (".github/workflows/matchers/gcc.json", False),
        # build-image action: direct children only (single-star glob).
        (".github/actions/build-image/action.yml", True),
        (".github/actions/build-image/nested/file.yml", False),
        # Other actions are CI-relevant.
        (".github/actions/restore-python/action.yml", False),
        # docker/** covers everything under docker/.
        ("docker/Dockerfile", True),
        ("docker/scripts/run.sh", True),
        # Regular source files are CI-relevant.
        ("esphome/__main__.py", False),
        ("esphome/components/wifi/wifi_component.cpp", False),
        ("README.md", False),
        ("tests/script/test_determine_jobs.py", False),
    ],
)
def test_is_ci_irrelevant_path(path: str, expected_result: bool) -> None:
    """Test _is_ci_irrelevant_path mirrors the historic ci.yml path filter."""
    assert determine_jobs._is_ci_irrelevant_path(path) == expected_result


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        # Empty diffs default to True — don't accidentally skip CI on a
        # broken probe.
        ([], True),
        # Any CI-relevant file flips the result to True.
        (["esphome/__main__.py"], True),
        (["esphome/components/wifi/wifi_component.cpp"], True),
        (["README.md"], True),
        # All-irrelevant diffs return False.
        ([".github/workflows/codeql.yml"], False),
        (
            [".github/workflows/codeql.yml", ".github/workflows/release.yml"],
            False,
        ),
        ([".yamllint"], False),
        ([".github/dependabot.yml"], False),
        (["docker/Dockerfile"], False),
        (
            [
                ".github/workflows/codeql.yml",
                ".github/dependabot.yml",
                "docker/Dockerfile",
            ],
            False,
        ),
        # Mixed diffs always trigger CI.
        (
            [".github/workflows/codeql.yml", "esphome/__main__.py"],
            True,
        ),
        # ci.yml itself is treated as CI-relevant.
        ([".github/workflows/ci.yml"], True),
    ],
)
def test_should_run_core_ci(changed_files: list[str], expected_result: bool) -> None:
    """Test should_run_core_ci function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        assert determine_jobs.should_run_core_ci() == expected_result


def test_should_run_core_ci_with_branch() -> None:
    """Test should_run_core_ci passes the branch through to changed_files."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_core_ci("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        # esphome Python files trigger downstream device-builder tests
        (["esphome/__main__.py"], True),
        (["esphome/components/wifi/__init__.py"], True),
        (["esphome/core/config.py"], True),
        (["esphome/types.pyi"], True),
        # Runtime dependency changes trigger
        (["requirements.txt"], True),
        (["pyproject.toml"], True),
        # Non-C++ files packaged with esphome trigger -- device-builder
        # picks them up because esphome's pyproject sets
        # include-package-data = true.
        (["esphome/idf_component.yml"], True),
        (["esphome/components/api/api_pb2_service.json"], True),
        # Mixed: any triggering file is enough
        (["docs/README.md", "esphome/config.py"], True),
        # Dev/test-only dependency changes don't trigger device-builder
        # (they don't affect the importable surface device-builder uses)
        (["requirements_dev.txt"], False),
        (["requirements_test.txt"], False),
        # Files outside esphome/ don't trigger
        (["script/some_other_script.py"], False),
        (["tests/script/test_determine_jobs.py"], False),
        # C++ files under esphome/ don't trigger -- they only affect
        # compiled firmware, not the Python install device-builder pulls in.
        (["esphome/core/component.cpp"], False),
        (["esphome/core/component.h"], False),
        (["esphome/components/wifi/wifi_component.cpp"], False),
        # Files outside esphome/ entirely
        (["tests/components/wifi/test.esp32-idf.yaml"], False),
        (["README.md"], False),
        ([], False),
    ],
)
def test_should_run_device_builder(
    changed_files: list[str], expected_result: bool
) -> None:
    """Test should_run_device_builder function (non-beta/release target)."""
    with (
        patch.object(determine_jobs, "changed_files", return_value=changed_files),
        # Mock target branch to "dev" so the beta/release skip is bypassed
        # for these per-file behavior checks.
        patch.object(determine_jobs, "get_target_branch", return_value="dev"),
    ):
        result = determine_jobs.should_run_device_builder()
        assert result == expected_result


def test_should_run_device_builder_with_branch() -> None:
    """Test should_run_device_builder with branch argument."""
    with (
        patch.object(determine_jobs, "changed_files") as mock_changed,
        patch.object(determine_jobs, "get_target_branch", return_value="dev"),
    ):
        mock_changed.return_value = []
        determine_jobs.should_run_device_builder("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize("target_branch", ["beta", "release", "release-2026.5"])
def test_should_run_device_builder_skips_beta_release(target_branch: str) -> None:
    """Beta/release target branches skip device-builder (lag behind device-builder@main)."""
    with (
        patch.object(determine_jobs, "get_target_branch", return_value=target_branch),
        patch.object(determine_jobs, "changed_files") as mock_changed,
    ):
        # Even with a triggering file present, the target-branch guard wins.
        mock_changed.return_value = ["esphome/__main__.py"]
        assert determine_jobs.should_run_device_builder() is False
        # changed_files shouldn't even be consulted -- the guard short-circuits.
        mock_changed.assert_not_called()


_ESP32_PLATFORMIO_FULL_LIST_FILES = [
    # Core C++/Python changes -- caught by core_changed()
    ["esphome/core/component.cpp"],
    ["esphome/core/config.py"],
    # PlatformIO subsystem (path-prefix trigger) + build generator
    ["esphome/platformio/runner.py"],
    ["esphome/platformio/toolchain.py"],
    # Decides which platforms take the pch script
    ["esphome/build_helpers/pch.py"],
    ["esphome/build_helpers/ccache.py"],
    ["esphome/build_gen/platformio.py"],
    # Workflow / harness files
    ["script/test_build_components.py"],
    [".github/workflows/ci.yml"],
    # The base config and bus packages every generated build includes
    ["tests/test_build_components/build_components_base.esp32-idf.yaml"],
    ["tests/test_build_components/common/uart/esp32-idf.yaml"],
]


@pytest.mark.parametrize("changed_files", _ESP32_PLATFORMIO_FULL_LIST_FILES)
def test_esp32_platformio_components_to_test_returns_full_list_on_infrastructure(
    changed_files: list[str],
) -> None:
    """Infrastructure / core / harness changes fall back to the full component list."""
    with (
        patch.object(determine_jobs, "changed_files", return_value=changed_files),
        # The dep-closure path shouldn't be consulted at all -- if it is,
        # the obviously-wrong "wifi" sneaks in and the assertion catches it.
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=["wifi"]
        ),
    ):
        result = determine_jobs.esp32_platformio_components_to_test()
        assert result == sorted(determine_jobs.ESP32_PLATFORMIO_TEST_COMPONENTS)


@pytest.mark.parametrize(
    ("changed_files", "dependency_closure", "expected"),
    [
        # Single tested component changed -- narrow to just that component.
        (
            ["esphome/components/esp32/__init__.py"],
            ["esp32"],
            ["esp32"],
        ),
        # Dependency closure: multiple BLE components in the changed set
        # are all intersected with the test list and returned sorted.
        (
            ["esphome/components/esp32_ble/ble.cpp"],
            ["esp32_ble", "esp32_ble_tracker", "ble_scanner"],
            ["ble_scanner", "esp32_ble", "esp32_ble_tracker"],
        ),
        # api in the test set -- narrow to [api] even though the closure
        # has other (unrelated to PlatformIO coverage) entries.
        (
            ["esphome/components/api/api_connection.cpp"],
            ["api", "logger"],
            ["api"],
        ),
        # Components outside the test set return an empty list (job skipped).
        (
            ["esphome/components/wifi/wifi_component.cpp"],
            ["wifi", "network"],
            [],
        ),
        # Pure Python-only change outside trigger paths -> empty.
        (["esphome/yaml_util.py"], [], []),
        # Non-PlatformIO files in esphome/build_gen/ do NOT trigger the
        # full list -- only esphome/build_gen/platformio.py is a trigger.
        (["esphome/build_gen/espidf.py"], [], []),
        # The rest of build_helpers/ is not a trigger.
        (["esphome/build_helpers/size_summary.py"], [], []),
        (["esphome/build_helpers/ninja.py"], [], []),
        # Docs / unrelated files -> empty.
        (["README.md"], [], []),
        ([], [], []),
    ],
)
def test_esp32_platformio_components_to_test_narrowing(
    changed_files: list[str],
    dependency_closure: list[str],
    expected: list[str],
) -> None:
    """Component changes narrow the test list to the intersection."""
    with (
        patch.object(determine_jobs, "changed_files", return_value=changed_files),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            return_value=dependency_closure,
        ),
    ):
        result = determine_jobs.esp32_platformio_components_to_test()
        assert result == expected


def test_esp32_platformio_components_to_test_with_branch() -> None:
    """esp32_platformio_components_to_test passes branch argument through.

    Regression test: an earlier version called ``get_changed_components()``,
    which silently ignored the branch argument because that helper re-runs
    ``changed_files()`` with its own default. The current implementation
    derives the closure from ``files = changed_files(branch)`` directly,
    so a branch arg has to flow through ``changed_files``.
    """
    with (
        patch.object(determine_jobs, "changed_files") as mock_changed,
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
    ):
        mock_changed.return_value = []
        determine_jobs.esp32_platformio_components_to_test("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("components_to_test", "expected"),
    [
        ([], False),
        (["esp32"], True),
        (["esp32", "api"], True),
    ],
)
def test_should_run_esp32_platformio(
    components_to_test: list[str], expected: bool
) -> None:
    """should_run_esp32_platformio is a thin wrapper around the component list."""
    with patch.object(
        determine_jobs,
        "esp32_platformio_components_to_test",
        return_value=components_to_test,
    ):
        assert determine_jobs.should_run_esp32_platformio() is expected


def test_should_run_esp32_platformio_with_branch() -> None:
    """Test should_run_esp32_platformio passes branch argument through."""
    with patch.object(
        determine_jobs, "esp32_platformio_components_to_test", return_value=[]
    ) as mock_inner:
        determine_jobs.should_run_esp32_platformio("release")
        mock_inner.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected"),
    [
        # ESP-IDF toolchain / framework / build generator -> trigger
        (["esphome/espidf/toolchain.py"], True),
        (["esphome/build_helpers/tool_runner.py"], True),
        (["script/check_idf_py_equivalence.py"], True),
        (["esphome/espidf/framework.py"], True),
        (["esphome/build_gen/espidf.py"], True),
        # Shared native-build modules the IDF build imports -> trigger
        (["esphome/build_helpers/idedata.py"], True),
        (["esphome/platformio/library.py"], True),
        (["esphome/framework_helpers.py"], True),
        (["esphome/platformio/extra_script.py"], True),
        # PlatformIO build gen, its toolchain, and the esp32 component are
        # NOT IDF-infra triggers
        (["esphome/platformio/toolchain.py"], False),
        (["esphome/build_gen/platformio.py"], False),
        (["esphome/components/esp32/__init__.py"], False),
        (["README.md"], False),
        ([], False),
    ],
)
def test_esp_idf_infra_changed(changed_files: list[str], expected: bool) -> None:
    """ESP-IDF build infra paths are detected; other paths are not."""
    assert determine_jobs._esp_idf_infra_changed(changed_files) is expected


def test_integration_ccache_restores_and_saves_the_bucket_slice() -> None:
    """ci.yml restores and saves exactly the slice determine-jobs names per job."""
    repo_root = Path(__file__).resolve().parents[2]
    workflow = yaml.safe_load((repo_root / ".github/workflows/ci.yml").read_text())
    steps = workflow["jobs"]["integration-tests"]["steps"]
    ccache = [
        step["with"]
        for step in steps
        if step.get("uses", "").startswith("actions/cache/")
        and step.get("with", {}).get("path") == "${{ env.INTEGRATION_CCACHE_PATH }}"
    ]
    slice_key = "integration-ccache-v1-${{ matrix.bucket.slice }}-"
    assert [c["key"] for c in ccache] == [slice_key + "${{ github.run_id }}"] * 2
    assert ccache[0]["restore-keys"] == slice_key


def test_esp_idf_infra_trigger_paths_exist() -> None:
    """A renamed or moved trigger module must fail here, not silently stop
    forcing the esp32 IDF compile."""
    repo_root = Path(__file__).resolve().parents[2]
    for file in determine_jobs.ESP_IDF_INFRA_TRIGGER_FILES:
        assert (repo_root / file).is_file(), f"trigger file {file} moved or renamed"
    for prefix in determine_jobs.ESP_IDF_INFRA_TRIGGER_PATH_PREFIXES:
        assert (repo_root / prefix).is_dir(), f"trigger dir {prefix} moved or renamed"


@pytest.mark.parametrize(
    ("changed_files", "expected_result"),
    [
        (["esphome/core.cpp"], True),
        (["esphome/core.h"], True),
        (["test.hpp"], True),
        (["test.cc"], True),
        (["test.cxx"], True),
        (["test.c"], True),
        (["test.tcc"], True),
        (["README.md"], False),
        ([], False),
    ],
)
def test_should_run_clang_format(
    changed_files: list[str], expected_result: bool
) -> None:
    """Test should_run_clang_format function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        result = determine_jobs.should_run_clang_format()
        assert result == expected_result


def test_should_run_clang_format_with_branch() -> None:
    """Test should_run_clang_format with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_clang_format("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected_count"),
    [
        (["esphome/core.cpp"], 1),
        (["esphome/core.h"], 1),
        (["test.hpp"], 1),
        (["test.cc"], 1),
        (["test.cxx"], 1),
        (["test.c"], 1),
        (["test.tcc"], 1),
        (["esphome/core.cpp", "esphome/core.h"], 2),
        (["esphome/core.cpp", "esphome/core.h", "test.cc"], 3),
        (["README.md"], 0),
        (["esphome/config.py"], 0),
        (["README.md", "esphome/config.py"], 0),
        (["esphome/core.cpp", "README.md", "esphome/config.py"], 1),
        ([], 0),
    ],
)
def test_count_changed_cpp_files(changed_files: list[str], expected_count: int) -> None:
    """Test count_changed_cpp_files function."""
    with patch.object(determine_jobs, "changed_files", return_value=changed_files):
        result = determine_jobs.count_changed_cpp_files()
        assert result == expected_count


def test_count_changed_cpp_files_with_branch() -> None:
    """Test count_changed_cpp_files with branch argument."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.count_changed_cpp_files("release")
        mock_changed.assert_called_once_with("release")


@pytest.mark.parametrize(
    ("changed_files", "expected"),
    [
        # Core C++ change runs everything
        (["esphome/core/helpers.cpp"], (True, [])),
        # Core Python change runs everything too
        (["esphome/core/config.py"], (True, [])),
        # Shared by every C++ test build
        (["script/build_helpers.py"], (True, [])),
        (["script/cpp_unit_test.py"], (True, [])),
        (["tests/components/main.cpp"], (True, [])),
        (["tests/testing_helpers.py", "README.md"], (True, [])),
        # A header directly in tests/components goes into every test build
        (["tests/components/listener_block_testing.h"], (True, [])),
        # A component's own header is still only that component
        (["tests/components/time/common.h"], (False, ["time"])),
        # Component C++ change: component plus dependents with C++ tests
        (["esphome/components/time/posix_tz.cpp"], (False, ["sntp", "time"])),
        # Component Python change shapes the host build (defines, source
        # filters), so it must trigger the same tests as a C++ change
        (["esphome/components/time/__init__.py"], (False, ["sntp", "time"])),
        # Nothing to build when no selected component has C++ tests
        (["esphome/components/homeassistant/__init__.py"], (False, [])),
        # Test manifest override changes only that component
        (["tests/components/time/__init__.py"], (False, ["time"])),
        # Test source change only that component
        (["tests/components/time/posix_tz.cpp"], (False, ["time"])),
        # pytest files and YAML build tests do not affect the test binary
        (["tests/components/socket/conftest.py"], (False, [])),
        (["tests/components/time/test.esp32-idf.yaml"], (False, [])),
        (["README.md", "script/helpers.py"], (False, [])),
        ([], (False, [])),
    ],
)
def test_determine_cpp_unit_tests(
    changed_files: list[str],
    expected: tuple[bool, list[str]],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test which C++ unit tests a set of changed files selects."""
    tests_dir = tmp_path / "tests" / "components"
    for component in ("time", "sntp"):
        (tests_dir / component).mkdir(parents=True)
        (tests_dir / component / f"{component}.cpp").write_text("")
    (tests_dir / "homeassistant").mkdir()
    (tests_dir / "socket").mkdir()
    monkeypatch.setattr(helpers, "root_path", str(tmp_path))
    with (
        patch.object(determine_jobs, "changed_files", return_value=changed_files),
        patch.object(
            helpers,
            "create_components_graph",
            return_value={"time": ["homeassistant", "sntp"]},
        ),
    ):
        assert determine_jobs.determine_cpp_unit_tests() == expected


def test_main_filters_components_without_tests(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test that components without test files are filtered out."""
    # Ensure we're not in GITHUB_ACTIONS mode for this test
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False

    # Mock changed_files to return component files
    mock_changed_files.return_value = [
        "esphome/components/wifi/wifi.cpp",
        "esphome/components/sensor/sensor.h",
    ]

    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # wifi has tests
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32.yaml").write_text("test: config")

    # sensor has tests
    sensor_dir = tests_dir / "sensor"
    sensor_dir.mkdir(parents=True)
    (sensor_dir / "test.esp8266.yaml").write_text("test: config")

    # airthings_ble exists but has no test files
    airthings_dir = tests_dir / "airthings_ble"
    airthings_dir.mkdir(parents=True)

    # Mock root_path to use tmp_path (need to patch both determine_jobs and helpers)
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(helpers, "create_components_graph", return_value={}),
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=["wifi", "sensor", "airthings_ble"],
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: (
                ["wifi", "sensor"] if not deps else ["wifi", "sensor", "airthings_ble"]
            ),
        ),
        patch.object(determine_jobs, "changed_files", return_value=[]),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
    ):
        # Clear the cache since we're mocking root_path
        determine_jobs.main()

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    # changed_components should have all components
    assert set(output["changed_components"]) == {"wifi", "sensor", "airthings_ble"}
    # changed_components_with_tests should only have components with test files
    assert set(output["changed_components_with_tests"]) == {"wifi", "sensor"}
    # component_test_count should be based on components with tests
    assert output["component_test_count"] == 2
    # changed_cpp_file_count should be present
    assert "changed_cpp_file_count" in output
    assert isinstance(output["changed_cpp_file_count"], int)
    # memory_impact should be present
    assert "memory_impact" in output
    assert output["memory_impact"]["should_run"] == "false"


def test_main_detects_components_with_variant_tests(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test that components with only variant test files (test-*.yaml) are detected.

    This test verifies the fix for components like improv_serial, ethernet, mdns,
    improv_base, and safe_mode which only have variant test files (test-*.yaml)
    instead of base test files (test.*.yaml).
    """
    # Ensure we're not in GITHUB_ACTIONS mode for this test
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False

    # Mock changed_files to return component files
    mock_changed_files.return_value = [
        "esphome/components/improv_serial/improv_serial.cpp",
        "esphome/components/ethernet/ethernet.cpp",
        "esphome/components/no_tests/component.cpp",
    ]

    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # improv_serial has only variant tests (like the real component)
    improv_serial_dir = tests_dir / "improv_serial"
    improv_serial_dir.mkdir(parents=True)
    (improv_serial_dir / "test-uart0.esp32-idf.yaml").write_text("test: config")
    (improv_serial_dir / "test-uart0.esp8266-ard.yaml").write_text("test: config")
    (improv_serial_dir / "test-usb_cdc.esp32-s2-idf.yaml").write_text("test: config")

    # ethernet also has only variant tests
    ethernet_dir = tests_dir / "ethernet"
    ethernet_dir.mkdir(parents=True)
    (ethernet_dir / "test-manual_ip.esp32-idf.yaml").write_text("test: config")
    (ethernet_dir / "test-dhcp.esp32-idf.yaml").write_text("test: config")

    # no_tests component has no test files at all
    no_tests_dir = tests_dir / "no_tests"
    no_tests_dir.mkdir(parents=True)

    # Mock root_path to use tmp_path (need to patch both determine_jobs and helpers)
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(helpers, "create_components_graph", return_value={}),
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=["improv_serial", "ethernet", "no_tests"],
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: (
                ["improv_serial", "ethernet"]
                if not deps
                else ["improv_serial", "ethernet", "no_tests"]
            ),
        ),
        patch.object(determine_jobs, "changed_files", return_value=[]),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
    ):
        # Clear the cache since we're mocking root_path
        determine_jobs.main()

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    # changed_components should have all components
    assert set(output["changed_components"]) == {
        "improv_serial",
        "ethernet",
        "no_tests",
    }
    # changed_components_with_tests should include components with variant tests
    assert set(output["changed_components_with_tests"]) == {"improv_serial", "ethernet"}
    # component_test_count should be 2 (improv_serial and ethernet)
    assert output["component_test_count"] == 2
    # no_tests should be excluded since it has no test files
    assert "no_tests" not in output["changed_components_with_tests"]


# Tests for detect_memory_impact_config function


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_with_common_platform(tmp_path: Path) -> None:
    """Test memory impact detection when components share a common platform."""
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # wifi component with esp32-idf test
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    # api component with esp32-idf test
    api_dir = tests_dir / "api"
    api_dir.mkdir(parents=True)
    (api_dir / "test.esp32-idf.yaml").write_text("test: api")

    # Mock changed_files to return wifi and api component changes
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/components/wifi/wifi.cpp",
            "esphome/components/api/api.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    assert result["should_run"] == "true"
    assert set(result["components"]) == {"wifi", "api"}
    assert result["platform"] == "esp32-idf"  # Common platform
    assert result["use_merged_config"] == "true"
    assert result["needs_arduino8266"] is False


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_core_only_changes(tmp_path: Path) -> None:
    """Test memory impact detection with core C++ changes (no component changes)."""
    # Create test directory structure with fallback component
    tests_dir = tmp_path / "tests" / "components"

    # api component (fallback component) with esp32-idf test
    api_dir = tests_dir / "api"
    api_dir.mkdir(parents=True)
    (api_dir / "test.esp32-idf.yaml").write_text("test: api")

    # Mock changed_files to return only core C++ files (no component files)
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/core/application.cpp",
            "esphome/core/component.h",
        ]

        result = determine_jobs.detect_memory_impact_config()

    assert result["should_run"] == "true"
    assert result["components"] == ["api"]  # Fallback component
    assert result["platform"] == "esp32-idf"  # Fallback platform
    assert result["use_merged_config"] == "true"


def test_detect_memory_impact_config_core_python_only_changes(tmp_path: Path) -> None:
    """Test that Python-only core changes don't trigger memory impact analysis."""
    # Create test directory structure with fallback component
    tests_dir = tmp_path / "tests" / "components"

    # api component (fallback component) with esp32-idf test
    api_dir = tests_dir / "api"
    api_dir.mkdir(parents=True)
    (api_dir / "test.esp32-idf.yaml").write_text("test: api")

    # Mock changed_files to return only core Python files (no C++ files)
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/__main__.py",
            "esphome/config.py",
            "esphome/core/config.py",
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Python-only changes should NOT trigger memory impact analysis
    assert result["should_run"] == "false"


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_no_common_platform(tmp_path: Path) -> None:
    """Test memory impact detection when components have no common platform.

    The merged build runs with --base-only on a single platform, so components
    without a base test on the selected platform cannot be built and must be
    dropped. We build the largest subset that shares the selected platform
    rather than handing the runner components it has nothing to compile for
    (which previously produced "0 passed, 0 failed" and a failed memory
    extraction).
    """
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # wifi component only has esp32-idf test
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    # logger component only has esp8266-ard test
    logger_dir = tests_dir / "logger"
    logger_dir.mkdir(parents=True)
    (logger_dir / "test.esp8266-ard.yaml").write_text("test: logger")

    # Mock changed_files to return both components
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/components/wifi/wifi.cpp",
            "esphome/components/logger/logger.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    # No common platform: pick the most preferred platform among those supported
    # (esp8266-ard outranks esp32-idf in the preference list) and build only the
    # components that have a base test on it. wifi (esp32-idf only) is dropped.
    assert result["should_run"] == "true"
    assert result["platform"] == "esp8266-ard"
    assert result["components"] == ["logger"]
    assert result["use_merged_config"] == "true"
    # The esp8266 build is native, so the job restores that toolchain
    assert result["needs_arduino8266"] is True


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_variant_only_platform_excluded(
    tmp_path: Path,
) -> None:
    """Regression test for the const + shelly_dimmer memory-impact failure.

    Reproduces https://github.com/esphome/esphome/actions/runs/26746938473
    where a platform hint selected esp32-idf even though neither changed
    component had a base test.esp32-idf.yaml. The merged --base-only build then
    found nothing to compile ("0 passed, 0 failed") and memory extraction
    failed. Also covers a component whose only esp32-idf test is a *variant*
    (test-*.esp32-idf.yaml): --base-only never compiles variants, so it must
    not count toward platform availability.
    """
    tests_dir = tmp_path / "tests" / "components"

    # const: base test only on esp32-s3-idf
    const_dir = tests_dir / "const"
    const_dir.mkdir(parents=True)
    (const_dir / "test.esp32-s3-idf.yaml").write_text("test: const")

    # shelly_dimmer: base test only on esp8266-ard
    shelly_dir = tests_dir / "shelly_dimmer"
    shelly_dir.mkdir(parents=True)
    (shelly_dir / "test.esp8266-ard.yaml").write_text("test: shelly_dimmer")

    # mdns: only a VARIANT test on esp32-idf (no base test.esp32-idf.yaml).
    # --base-only would never build it, so it must be excluded entirely.
    mdns_dir = tests_dir / "mdns"
    mdns_dir.mkdir(parents=True)
    (mdns_dir / "test-min.esp32-idf.yaml").write_text("test: mdns")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        # The "_esp32" filename yields an esp32-idf platform hint, reproducing
        # the original bug where the hint picked a platform no component could
        # build as a base test.
        mock_changed_files.return_value = [
            "esphome/components/const/const.cpp",
            "esphome/components/shelly_dimmer/shelly_dimmer_esp32.cpp",
            "esphome/components/mdns/mdns.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    # The esp32-idf hint is unbuildable (no base test), so we fall back to the
    # platform supported by the most components, broken by preference order:
    # esp8266-ard (shelly_dimmer) outranks esp32-s3-idf (const). Only the
    # component with a base test on the selected platform is returned; the
    # variant-only mdns is excluded entirely.
    assert result["should_run"] == "true"
    assert result["platform"] == "esp8266-ard"
    assert result["components"] == ["shelly_dimmer"]
    assert result["use_merged_config"] == "true"


def test_detect_memory_impact_config_no_changes(tmp_path: Path) -> None:
    """Test memory impact detection when no files changed."""
    # Mock changed_files to return empty list
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = []

        result = determine_jobs.detect_memory_impact_config()

    assert result["should_run"] == "false"


def test_detect_memory_impact_config_no_components_with_tests(tmp_path: Path) -> None:
    """Test memory impact detection when changed components have no tests."""
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # Create component directory but no test files
    custom_component_dir = tests_dir / "my_custom_component"
    custom_component_dir.mkdir(parents=True)

    # Mock changed_files to return component without tests
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/components/my_custom_component/component.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    assert result["should_run"] == "false"


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_includes_base_bus_components(
    tmp_path: Path,
) -> None:
    """Test that base bus components (i2c, spi, uart) are included when directly changed.

    Base bus components should be analyzed for memory impact when they are directly
    changed, even though they are often used as dependencies. This ensures that
    optimizations to base components (like using move semantics or initializer_list)
    are properly measured.
    """
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # uart component (base bus component that should be included)
    uart_dir = tests_dir / "uart"
    uart_dir.mkdir(parents=True)
    (uart_dir / "test.esp32-idf.yaml").write_text("test: uart")

    # wifi component (regular component)
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    # Mock changed_files to return both uart and wifi
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/components/uart/automation.h",  # Header file with inline code
            "esphome/components/wifi/wifi.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Should include both uart and wifi
    assert result["should_run"] == "true"
    assert set(result["components"]) == {"uart", "wifi"}
    assert result["platform"] == "esp32-idf"  # Common platform


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_variant_only_components_skipped(
    tmp_path: Path,
) -> None:
    """Components with only variant tests are skipped for memory impact.

    Components like improv_serial and ethernet only have variant test files
    (test-*.yaml), no base test.<platform>.yaml. The memory-impact build runs
    test_build_components.py with --base-only, which never compiles variants, so
    these components have nothing buildable and must not be selected. Selecting
    them previously produced "0 passed, 0 failed" and a failed memory extraction.
    """
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # improv_serial with only variant tests
    improv_serial_dir = tests_dir / "improv_serial"
    improv_serial_dir.mkdir(parents=True)
    (improv_serial_dir / "test-uart0.esp32-idf.yaml").write_text("test: improv")
    (improv_serial_dir / "test-uart0.esp8266-ard.yaml").write_text("test: improv")
    (improv_serial_dir / "test-usb_cdc.esp32-s2-idf.yaml").write_text("test: improv")

    # ethernet with only variant tests
    ethernet_dir = tests_dir / "ethernet"
    ethernet_dir.mkdir(parents=True)
    (ethernet_dir / "test-manual_ip.esp32-idf.yaml").write_text("test: ethernet")
    (ethernet_dir / "test-dhcp.esp32-c3-idf.yaml").write_text("test: ethernet")

    # Mock changed_files to return both components
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "esphome/components/improv_serial/improv_serial.cpp",
            "esphome/components/ethernet/ethernet.cpp",
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Neither component has a base test, so nothing is buildable under --base-only
    assert result["should_run"] == "false"


# Tests for clang-tidy split mode logic


def test_clang_tidy_mode_full_scan(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_determine_cpp_unit_tests: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test that full scan (hash changed) always uses split mode."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = True
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    # Without this mock, main() runs the real determine_cpp_unit_tests
    # which loads the full component graph (~5s import of every component).
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # Mock changed_files to return no component files
    mock_changed_files.return_value = []

    # Mock full scan (hash changed)
    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=True),
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
    ):
        determine_jobs.main()

    captured = capsys.readouterr()
    output = json.loads(captured.out)

    # Full scan should always use split mode
    assert output["clang_tidy_mode"] == "split"


@pytest.mark.parametrize(
    ("component_count", "files_per_component", "expected_mode"),
    [
        # Small PR: 5 files in 1 component -> nosplit
        (1, 5, "nosplit"),
        # Medium PR: 30 files in 2 components -> nosplit
        (2, 15, "nosplit"),
        # Medium PR: 64 files total -> nosplit (just under threshold)
        (2, 32, "nosplit"),
        # Large PR: 65 files total -> split (at threshold)
        (2, 33, "split"),  # 2 * 33 = 66 files
        # Large PR: 100 files in 10 components -> split
        (10, 10, "split"),
    ],
    ids=[
        "1_comp_5_files_nosplit",
        "2_comp_30_files_nosplit",
        "2_comp_64_files_nosplit_under_threshold",
        "2_comp_66_files_split_at_threshold",
        "10_comp_100_files_split",
    ],
)
def test_clang_tidy_mode_targeted_scan(
    component_count: int,
    files_per_component: int,
    expected_mode: str,
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_determine_cpp_unit_tests: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test clang-tidy mode selection based on files_to_check count."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = True
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    # Without this mock, main() runs the real determine_cpp_unit_tests
    # which loads the full component graph (~5s import of every component).
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # Create component names
    components = [f"comp{i}" for i in range(component_count)]

    # Mock changed_files to return component files
    mock_changed_files.return_value = [
        f"esphome/components/{comp}/file.cpp" for comp in components
    ]

    # Mock git_ls_files to return files for each component
    cpp_files = {
        f"esphome/components/{comp}/file{i}.cpp": 0
        for comp in components
        for i in range(files_per_component)
    }

    # Create a mock that returns the cpp_files dict for any call
    def mock_git_ls_files(patterns=None):
        return cpp_files

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(determine_jobs, "git_ls_files", side_effect=mock_git_ls_files),
        patch.object(determine_jobs, "get_changed_components", return_value=components),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=components
        ),
    ):
        determine_jobs.main()

    captured = capsys.readouterr()
    output = json.loads(captured.out)

    assert output["clang_tidy_mode"] == expected_mode


def test_main_core_files_changed_still_detects_components(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Test that component changes are detected even when core files change."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (True, [])
    mock_should_run_clang_tidy.return_value = True
    mock_should_run_clang_format.return_value = True
    mock_should_run_python_linters.return_value = True
    mock_determine_cpp_unit_tests.return_value = (True, [])

    mock_changed_files.return_value = [
        "esphome/core/helpers.h",
        "esphome/components/select/select_traits.h",
        "esphome/components/select/select_traits.cpp",
        "esphome/components/api/api.proto",
    ]

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(determine_jobs, "get_changed_components", return_value=None),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: (
                ["select", "api"]
                if not deps
                else ["select", "api", "bluetooth_proxy", "logger"]
            ),
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["select", "api", "bluetooth_proxy", "logger"]], {}),
        ),
    ):
        determine_jobs.main()

    captured = capsys.readouterr()
    output = json.loads(captured.out)

    assert output["clang_tidy"] is True
    assert output["clang_tidy_mode"] == "split"
    assert "select" in output["changed_components"]
    assert "api" in output["changed_components"]
    assert len(output["changed_components"]) > 0


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_filters_incompatible_esp32_on_esp8266(
    tmp_path: Path,
) -> None:
    """Test that ESP32 components are filtered out when ESP8266 platform is selected.

    This test verifies the fix for the issue where ESP32 components were being included
    when ESP8266 was selected as the platform, causing build failures in PR 10387.
    """
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # esp32 component only has esp32-idf tests (NOT compatible with esp8266)
    esp32_dir = tests_dir / "esp32"
    esp32_dir.mkdir(parents=True)
    (esp32_dir / "test.esp32-idf.yaml").write_text("test: esp32")
    (esp32_dir / "test.esp32-s3-idf.yaml").write_text("test: esp32")

    # esp8266 component only has esp8266-ard test (NOT compatible with esp32)
    esp8266_dir = tests_dir / "esp8266"
    esp8266_dir.mkdir(parents=True)
    (esp8266_dir / "test.esp8266-ard.yaml").write_text("test: esp8266")

    # Mock changed_files to return both esp32 and esp8266 component changes
    # Include esp8266-specific filename to trigger esp8266 platform hint
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "tests/components/esp32/common.yaml",
            "tests/components/esp8266/test.esp8266-ard.yaml",
            "esphome/core/helpers_esp8266.h",  # ESP8266-specific file to hint platform
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should run
    assert result["should_run"] == "true"

    # Platform should be esp8266-ard (due to ESP8266 filename hint)
    assert result["platform"] == "esp8266-ard"

    # CRITICAL: Only esp8266 component should be included, not esp32
    # This prevents trying to build ESP32 components on ESP8266 platform
    assert result["components"] == ["esp8266"], (
        "When esp8266-ard platform is selected, only esp8266 component should be included, "
        "not esp32. This prevents trying to build ESP32 components on ESP8266 platform."
    )

    assert result["use_merged_config"] == "true"


@pytest.mark.usefixtures("mock_target_branch_dev")
def test_detect_memory_impact_config_filters_incompatible_esp8266_on_esp32(
    tmp_path: Path,
) -> None:
    """Test that ESP8266 components are filtered out when ESP32 platform is selected.

    This is the inverse of the ESP8266 test - ensures filtering works both ways.
    """
    # Create test directory structure
    tests_dir = tmp_path / "tests" / "components"

    # esp32 component only has esp32-idf tests (NOT compatible with esp8266)
    esp32_dir = tests_dir / "esp32"
    esp32_dir.mkdir(parents=True)
    (esp32_dir / "test.esp32-idf.yaml").write_text("test: esp32")
    (esp32_dir / "test.esp32-s3-idf.yaml").write_text("test: esp32")

    # esp8266 component only has esp8266-ard test (NOT compatible with esp32)
    esp8266_dir = tests_dir / "esp8266"
    esp8266_dir.mkdir(parents=True)
    (esp8266_dir / "test.esp8266-ard.yaml").write_text("test: esp8266")

    # Mock changed_files to return both esp32 and esp8266 component changes
    # Include MORE esp32-specific filenames to ensure esp32-idf wins the hint count
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
    ):
        mock_changed_files.return_value = [
            "tests/components/esp32/common.yaml",
            "tests/components/esp8266/test.esp8266-ard.yaml",
            "esphome/components/wifi/wifi_component_esp_idf.cpp",  # ESP-IDF hint
            "esphome/components/ethernet/ethernet_esp32.cpp",  # ESP32 hint
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should run
    assert result["should_run"] == "true"

    # Platform should be esp32-idf (due to more ESP32-IDF hints)
    assert result["platform"] == "esp32-idf"

    # CRITICAL: Only esp32 component should be included, not esp8266
    # This prevents trying to build ESP8266 components on ESP32 platform
    assert result["components"] == ["esp32"], (
        "When esp32-idf platform is selected, only esp32 component should be included, "
        "not esp8266. This prevents trying to build ESP8266 components on ESP32 platform."
    )

    assert result["use_merged_config"] == "true"


def test_detect_memory_impact_config_skips_release_branch(tmp_path: Path) -> None:
    """Test that memory impact analysis is skipped for release* branches."""
    # Create test directory structure with components that have tests
    tests_dir = tmp_path / "tests" / "components"
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
        patch.object(determine_jobs, "get_target_branch", return_value="release"),
    ):
        mock_changed_files.return_value = ["esphome/components/wifi/wifi.cpp"]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should be skipped for release branch
    assert result["should_run"] == "false"


def test_detect_memory_impact_config_skips_beta_branch(tmp_path: Path) -> None:
    """Test that memory impact analysis is skipped for beta* branches."""
    # Create test directory structure with components that have tests
    tests_dir = tmp_path / "tests" / "components"
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
        patch.object(determine_jobs, "get_target_branch", return_value="beta"),
    ):
        mock_changed_files.return_value = ["esphome/components/wifi/wifi.cpp"]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should be skipped for beta branch
    assert result["should_run"] == "false"


def test_detect_memory_impact_config_runs_for_dev_branch(tmp_path: Path) -> None:
    """Test that memory impact analysis runs for dev branch."""
    # Create test directory structure with components that have tests
    tests_dir = tmp_path / "tests" / "components"
    wifi_dir = tests_dir / "wifi"
    wifi_dir.mkdir(parents=True)
    (wifi_dir / "test.esp32-idf.yaml").write_text("test: wifi")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
        patch.object(determine_jobs, "get_target_branch", return_value="dev"),
    ):
        mock_changed_files.return_value = ["esphome/components/wifi/wifi.cpp"]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should run for dev branch
    assert result["should_run"] == "true"
    assert result["components"] == ["wifi"]


def test_detect_memory_impact_config_skips_too_many_components(
    tmp_path: Path,
) -> None:
    """Test that memory impact analysis is skipped when more than 40 components changed."""
    # Create test directory structure with 41 components
    tests_dir = tmp_path / "tests" / "components"
    component_names = [f"component_{i}" for i in range(41)]

    for component_name in component_names:
        comp_dir = tests_dir / component_name
        comp_dir.mkdir(parents=True)
        (comp_dir / "test.esp32-idf.yaml").write_text(f"test: {component_name}")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
        patch.object(determine_jobs, "get_target_branch", return_value="dev"),
    ):
        mock_changed_files.return_value = [
            f"esphome/components/{name}/{name}.cpp" for name in component_names
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should be skipped for too many components (41 > 40)
    assert result["should_run"] == "false"


def test_detect_memory_impact_config_runs_at_component_limit(tmp_path: Path) -> None:
    """Test that memory impact analysis runs with exactly 40 components (at limit)."""
    # Create test directory structure with exactly 40 components
    tests_dir = tmp_path / "tests" / "components"
    component_names = [f"component_{i}" for i in range(40)]

    for component_name in component_names:
        comp_dir = tests_dir / component_name
        comp_dir.mkdir(parents=True)
        (comp_dir / "test.esp32-idf.yaml").write_text(f"test: {component_name}")

    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "changed_files") as mock_changed_files,
        patch.object(determine_jobs, "get_target_branch", return_value="dev"),
    ):
        mock_changed_files.return_value = [
            f"esphome/components/{name}/{name}.cpp" for name in component_names
        ]

        result = determine_jobs.detect_memory_impact_config()

    # Memory impact should run at exactly 40 components (at limit but not over)
    assert result["should_run"] == "true"
    assert len(result["components"]) == 40


# Tests for _detect_platform_hint_from_filename function


@pytest.mark.parametrize(
    ("filename", "expected_platform"),
    [
        # ESP-IDF platform detection
        ("esphome/components/wifi/wifi_esp_idf.cpp", determine_jobs.Platform.ESP32_IDF),
        (
            "esphome/components/wifi/wifi_component_esp_idf.cpp",
            determine_jobs.Platform.ESP32_IDF,
        ),
        (
            "esphome/components/ethernet/ethernet_idf.cpp",
            determine_jobs.Platform.ESP32_IDF,
        ),
        # ESP32 variant detection with IDF suffix
        (
            "esphome/components/ble/esp32c3_idf.cpp",
            determine_jobs.Platform.ESP32_C3_IDF,
        ),
        (
            "esphome/components/ble/esp32c6_idf.cpp",
            determine_jobs.Platform.ESP32_C6_IDF,
        ),
        (
            "esphome/components/ble/esp32s2_idf.cpp",
            determine_jobs.Platform.ESP32_S2_IDF,
        ),
        (
            "esphome/components/ble/esp32s3_idf.cpp",
            determine_jobs.Platform.ESP32_S3_IDF,
        ),
        # ESP8266 detection
        (
            "esphome/components/wifi/wifi_esp8266.cpp",
            determine_jobs.Platform.ESP8266_ARD,
        ),
        ("esphome/core/helpers_esp8266.h", determine_jobs.Platform.ESP8266_ARD),
        # Generic ESP32 detection (without IDF suffix)
        ("esphome/components/wifi/wifi_esp32.cpp", determine_jobs.Platform.ESP32_IDF),
        (
            "esphome/components/ethernet/ethernet_esp32.cpp",
            determine_jobs.Platform.ESP32_IDF,
        ),
        # LibreTiny / BK72xx detection
        (
            "esphome/components/wifi/wifi_libretiny.cpp",
            determine_jobs.Platform.BK72XX_ARD,
        ),
        ("esphome/components/ble/ble_bk72xx.cpp", determine_jobs.Platform.BK72XX_ARD),
        # RTL87xx (LibreTiny Realtek) detection
        (
            "tests/components/logger/test.rtl87xx-ard.yaml",
            determine_jobs.Platform.RTL87XX_ARD,
        ),
        (
            "esphome/components/libretiny/wifi_rtl87xx.cpp",
            determine_jobs.Platform.RTL87XX_ARD,
        ),
        # LN882x (LibreTiny Lightning) detection
        (
            "tests/components/logger/test.ln882x-ard.yaml",
            determine_jobs.Platform.LN882X_ARD,
        ),
        (
            "esphome/components/libretiny/wifi_ln882x.cpp",
            determine_jobs.Platform.LN882X_ARD,
        ),
        # RP2 family detection — explicit chip names only.
        # RP2040 chip: _rp2040.*, _pico.* (Pico / Pico W)
        ("esphome/components/gpio/gpio_rp2040.cpp", determine_jobs.Platform.RP2040_ARD),
        ("esphome/components/wifi/wifi_rp2040.cpp", determine_jobs.Platform.RP2040_ARD),
        ("esphome/components/i2c/i2c_pico.cpp", determine_jobs.Platform.RP2040_ARD),
        ("esphome/components/spi/spi_pico.cpp", determine_jobs.Platform.RP2040_ARD),
        (
            "tests/components/rp2/test.rp2040-ard.yaml",
            determine_jobs.Platform.RP2040_ARD,
        ),
        # RP2350 chip: _rp2350.*, _pico2.* (Pico 2 / Pico 2 W)
        (
            "esphome/components/foo/foo_rp2350.cpp",
            determine_jobs.Platform.RP2350_ARD,
        ),
        (
            "esphome/components/wifi/wifi_pico2.cpp",
            determine_jobs.Platform.RP2350_ARD,
        ),
        (
            "tests/components/rp2/test.rp2350-ard.yaml",
            determine_jobs.Platform.RP2350_ARD,
        ),
        # Family-wide files (_rp2.*) intentionally do NOT get a hint —
        # they apply to both RP2040 and RP2350 chips.
        ("esphome/components/debug/debug_rp2.cpp", None),
        ("esphome/components/logger/logger_rp2.h", None),
        # nRF52 / Zephyr detection
        (
            "tests/components/logger/test.nrf52-adafruit.yaml",
            determine_jobs.Platform.NRF52_ZEPHYR,
        ),
        (
            "esphome/components/nrf52/gpio.cpp",
            determine_jobs.Platform.NRF52_ZEPHYR,
        ),
        (
            "esphome/components/zephyr/core.cpp",
            determine_jobs.Platform.NRF52_ZEPHYR,
        ),
        (
            "esphome/components/zephyr_ble_server/ble_server.cpp",
            determine_jobs.Platform.NRF52_ZEPHYR,
        ),
        # No platform hint (generic files)
        ("esphome/components/wifi/wifi.cpp", None),
        ("esphome/components/sensor/sensor.h", None),
        ("esphome/core/helpers.h", None),
        ("README.md", None),
    ],
    ids=[
        "esp_idf_suffix",
        "esp_idf_component_suffix",
        "idf_suffix",
        "esp32c3_idf",
        "esp32c6_idf",
        "esp32s2_idf",
        "esp32s3_idf",
        "esp8266_suffix",
        "esp8266_core_header",
        "generic_esp32",
        "esp32_in_name",
        "libretiny",
        "bk72xx",
        "rtl87xx_test_yaml",
        "rtl87xx_wifi",
        "ln882x_test_yaml",
        "ln882x_wifi",
        "rp2040_gpio",
        "rp2040_wifi",
        "pico_i2c",
        "pico_spi",
        "rp2040_test_yaml",
        "rp2350_cpp",
        "pico2_cpp",
        "rp2350_test_yaml",
        "rp2_family_debug_no_hint",
        "rp2_family_logger_h_no_hint",
        "nrf52_test_yaml",
        "nrf52_gpio",
        "zephyr_core",
        "zephyr_ble_server",
        "generic_wifi_no_hint",
        "generic_sensor_no_hint",
        "core_helpers_no_hint",
        "readme_no_hint",
    ],
)
def test_detect_platform_hint_from_filename(
    filename: str, expected_platform: determine_jobs.Platform | None
) -> None:
    """Test _detect_platform_hint_from_filename correctly detects platform hints."""
    result = determine_jobs._detect_platform_hint_from_filename(filename)
    assert result == expected_platform


@pytest.mark.parametrize(
    ("filename", "expected_platform"),
    [
        # RP2040/Pico with different cases
        ("file_RP2040.cpp", determine_jobs.Platform.RP2040_ARD),
        ("file_Rp2040.cpp", determine_jobs.Platform.RP2040_ARD),
        ("file_PICO.cpp", determine_jobs.Platform.RP2040_ARD),
        ("file_Pico.cpp", determine_jobs.Platform.RP2040_ARD),
        # ESP8266 with different cases
        ("file_ESP8266.cpp", determine_jobs.Platform.ESP8266_ARD),
        # ESP32 with different cases
        ("file_ESP32.cpp", determine_jobs.Platform.ESP32_IDF),
        # nRF52/Zephyr with different cases
        ("file_NRF52.cpp", determine_jobs.Platform.NRF52_ZEPHYR),
        ("file_Nrf52.cpp", determine_jobs.Platform.NRF52_ZEPHYR),
        ("file_ZEPHYR.cpp", determine_jobs.Platform.NRF52_ZEPHYR),
        ("file_Zephyr.cpp", determine_jobs.Platform.NRF52_ZEPHYR),
    ],
    ids=[
        "rp2040_uppercase",
        "rp2040_mixedcase",
        "pico_uppercase",
        "pico_titlecase",
        "esp8266_uppercase",
        "esp32_uppercase",
        "nrf52_uppercase",
        "nrf52_mixedcase",
        "zephyr_uppercase",
        "zephyr_titlecase",
    ],
)
def test_detect_platform_hint_from_filename_case_insensitive(
    filename: str, expected_platform: determine_jobs.Platform
) -> None:
    """Test that platform detection is case-insensitive."""
    result = determine_jobs._detect_platform_hint_from_filename(filename)
    assert result == expected_platform


def test_component_batching_beta_branch_groups_evenly(
    tmp_path: Path,
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
) -> None:
    """Test that beta/release branches group every component and split evenly.

    For beta/release branches, all components should be groupable (not isolated),
    so they share one grouped build per runner and spread evenly.
    """
    # Create 200 test components with test files
    component_names = [f"comp_{i:03d}" for i in range(200)]
    tests_dir = tmp_path / "tests" / "components"

    for comp in component_names:
        comp_dir = tests_dir / comp
        comp_dir.mkdir(parents=True)
        (comp_dir / "test.esp32-idf.yaml").write_text(f"# Test for {comp}")

    # Setup mocks
    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # Mock changed_files to return all component files
    changed_files = [
        f"esphome/components/{comp}/{comp}.cpp" for comp in component_names
    ]
    mock_changed_files.return_value = changed_files

    # Run main function with beta branch
    # Don't mock create_intelligent_batches - that's what we're testing!
    with (
        patch("sys.argv", ["determine-jobs.py", "--branch", "beta"]),
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(helpers, "root_path", str(tmp_path)),
        patch.object(script.helpers, "root_path", str(tmp_path)),
        patch.object(determine_jobs, "get_target_branch", return_value="beta"),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=component_names,
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("esphome/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: component_names,
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
    ):
        determine_jobs.main()

    # Check output
    captured = capsys.readouterr()
    output = json.loads(captured.out)

    # Verify batches are present and properly sized
    assert "component_test_batches" in output
    batches = output["component_test_batches"]

    # One grouped esp32-idf build plus 3 s per extra component is 652 s,
    # so two runners of 100 components each
    assert [len(batch["components"].split()) for batch in batches] == [100, 100]

    # Verify all 200 components are in batches
    all_components = []
    for batch in batches:
        all_components.extend(batch["components"].split())
    assert len(all_components) == 200
    assert set(all_components) == set(component_names)


# --- should_run_benchmarks tests ---


def test_should_run_benchmarks_core_change() -> None:
    """Test benchmarks trigger on core C++ file changes."""
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/core/scheduler.cpp"]
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_should_run_benchmarks_core_header_change() -> None:
    """Test benchmarks trigger on core header changes."""
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/core/helpers.h"]
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_should_run_benchmarks_top_level_python_change() -> None:
    """Test benchmarks trigger on top-level esphome Python module changes.

    The Python benchmarks exercise config loading, so changes to modules
    like config.py and yaml_util.py must run them; a regression in #16718
    went unnoticed because these files matched no trigger.
    """
    for py_file in [
        "esphome/config.py",
        "esphome/yaml_util.py",
        "esphome/__main__.py",
        "esphome/helpers.py",
    ]:
        with patch.object(determine_jobs, "changed_files", return_value=[py_file]):
            assert determine_jobs.should_run_benchmarks() is True, (
                f"Expected benchmarks to run for {py_file}"
            )


def test_should_run_benchmarks_nested_python_change() -> None:
    """Test benchmarks do NOT trigger for nested non-core Python changes."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["esphome/dashboard/web_server.py"],
    ):
        assert determine_jobs.should_run_benchmarks() is False


def test_should_run_benchmarks_host_platform_change() -> None:
    """Test benchmarks trigger on host platform changes.

    Benchmarks build and run on the host platform, so changes to its
    millis()/micros()/etc. implementations affect every benchmark.
    """
    for host_file in [
        "esphome/components/host/core.cpp",
        "esphome/components/host/__init__.py",
    ]:
        with patch.object(determine_jobs, "changed_files", return_value=[host_file]):
            assert determine_jobs.should_run_benchmarks() is True, (
                f"Expected benchmarks to run for {host_file}"
            )


def test_should_run_benchmarks_logger_change() -> None:
    """Test benchmarks trigger on logger changes, which the core logger benchmarks run through."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["esphome/components/logger/log_buffer.h"],
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_should_run_benchmarks_benchmark_infra_change() -> None:
    """Test benchmarks trigger on benchmark infrastructure changes."""
    for infra_file in [
        "script/cpp_benchmark.py",
        "script/build_helpers.py",
        "script/setup_codspeed_lib.py",
    ]:
        with patch.object(determine_jobs, "changed_files", return_value=[infra_file]):
            assert determine_jobs.should_run_benchmarks() is True, (
                f"Expected benchmarks to run for {infra_file}"
            )


def test_should_run_benchmarks_benchmark_file_change() -> None:
    """Test benchmarks trigger on benchmark file changes."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["tests/benchmarks/components/api/bench_proto_encode.cpp"],
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_should_run_benchmarks_core_benchmark_file_change() -> None:
    """Test benchmarks trigger on core benchmark file changes."""
    with patch.object(
        determine_jobs,
        "changed_files",
        return_value=["tests/benchmarks/core/bench_scheduler.cpp"],
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_python_import_benchmarked_components_imports_real_components() -> None:
    """The set is what importing the real benchmark's components loads."""
    loaded = determine_jobs.python_import_benchmarked_components()
    # What else they pull in changes as imports are deferred, so only the listed ones are pinned
    assert {
        "binary_sensor",
        "sensor",
        "logger",
        "esp32",
        "esp8266",
        "rp2",
        "bk72xx",
        "libretiny",
    } <= loaded


def test_should_run_benchmarks_python_import_benchmarked_component() -> None:
    """A Python change in a component the import benchmark loads runs benchmarks.

    ota has no C++ benchmark, so without this a change to its __init__.py
    would skip the Python import benchmark that times it.
    """
    for changed, expected in [
        ("esphome/components/ota/__init__.py", True),
        ("esphome/components/ota/sub/__init__.py", True),
        ("esphome/components/mqtt/__init__.py", True),
        ("esphome/components/ota/ota_backend.cpp", False),
        ("tests/components/ota/common.yaml", False),
        ("esphome/components/wifi/__init__.py", False),
    ]:
        with (
            patch.object(determine_jobs, "changed_files", return_value=[changed]),
            patch.object(
                determine_jobs,
                "python_import_benchmarked_components",
                return_value=frozenset({"ota", "mqtt"}),
            ),
        ):
            assert determine_jobs.should_run_benchmarks() is expected, changed


def test_should_run_benchmarks_when_import_probe_fails() -> None:
    """A component import that fails runs the benchmarks instead of skipping them."""
    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["esphome/components/wifi/__init__.py"],
        ),
        patch.object(
            determine_jobs, "python_import_benchmarked_components", return_value=None
        ),
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_python_import_benchmarked_components_logs_probe_failure(
    capsys: pytest.CaptureFixture[str],
) -> None:
    """A failed probe returns None and prints why on stderr, never stdout."""
    failed = subprocess.CompletedProcess(
        args=[], returncode=1, stdout="", stderr="ModuleNotFoundError: boom"
    )
    with patch.object(determine_jobs.subprocess, "run", return_value=failed):
        assert determine_jobs.python_import_benchmarked_components() is None
    captured = capsys.readouterr()
    assert "ModuleNotFoundError: boom" in captured.err
    assert captured.out == ""


def test_python_import_benchmarked_components_missing_file(tmp_path: Path) -> None:
    """Without the benchmark file no component is treated as benchmarked."""
    with patch.object(determine_jobs, "root_path", str(tmp_path)):
        assert determine_jobs.python_import_benchmarked_components() == frozenset()


def test_python_import_benchmarked_components_requires_components(
    tmp_path: Path,
) -> None:
    """A benchmark file without COMPONENTS fails loudly instead of disabling the rule."""
    bench = tmp_path / determine_jobs.PYTHON_IMPORT_BENCHMARK_FILE
    bench.parent.mkdir(parents=True)
    bench.write_text('NAMES = ("logger",)\n')
    with (
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        pytest.raises(RuntimeError, match="COMPONENTS"),
    ):
        determine_jobs.python_import_benchmarked_components()


def test_should_run_benchmarks_benchmarked_component_change(tmp_path: Path) -> None:
    """Test benchmarks trigger when a benchmarked component changes."""
    # Create a fake benchmarks directory with an 'api' component
    benchmarks_dir = tmp_path / "tests" / "benchmarks" / "components" / "api"
    benchmarks_dir.mkdir(parents=True)
    (benchmarks_dir / "bench_proto_encode.cpp").write_text("// benchmark")

    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["esphome/components/api/proto.h"],
        ),
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(
            determine_jobs,
            "BENCHMARKS_COMPONENTS_PATH",
            "tests/benchmarks/components",
        ),
    ):
        assert determine_jobs.should_run_benchmarks() is True


def test_should_run_benchmarks_non_benchmarked_component_change(
    tmp_path: Path,
) -> None:
    """Test benchmarks do NOT trigger for non-benchmarked component changes."""
    # Create a fake benchmarks directory with only 'api'
    benchmarks_dir = tmp_path / "tests" / "benchmarks" / "components" / "api"
    benchmarks_dir.mkdir(parents=True)
    (benchmarks_dir / "bench_proto_encode.cpp").write_text("// benchmark")

    with (
        patch.object(
            determine_jobs,
            "changed_files",
            return_value=["esphome/components/sensor/__init__.py"],
        ),
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(
            determine_jobs,
            "BENCHMARKS_COMPONENTS_PATH",
            "tests/benchmarks/components",
        ),
    ):
        assert determine_jobs.should_run_benchmarks() is False


def test_should_run_benchmarks_no_dependency_expansion(tmp_path: Path) -> None:
    """Test benchmarks do NOT expand to dependent components.

    Changing 'sensor' should not trigger 'api' benchmarks even if api
    depends on sensor. This is intentional — benchmark runs should be
    targeted to directly changed components only.
    """
    benchmarks_dir = tmp_path / "tests" / "benchmarks" / "components" / "api"
    benchmarks_dir.mkdir(parents=True)
    (benchmarks_dir / "bench_proto_encode.cpp").write_text("// benchmark")

    with (
        patch.object(
            determine_jobs,
            "changed_files",
            # sensor is a dependency of api, but benchmarks don't expand
            return_value=["esphome/components/sensor/sensor.cpp"],
        ),
        patch.object(determine_jobs, "root_path", str(tmp_path)),
        patch.object(
            determine_jobs,
            "BENCHMARKS_COMPONENTS_PATH",
            "tests/benchmarks/components",
        ),
    ):
        assert determine_jobs.should_run_benchmarks() is False


def test_should_run_benchmarks_unrelated_change() -> None:
    """Test benchmarks do NOT trigger for unrelated changes."""
    with patch.object(determine_jobs, "changed_files", return_value=["README.md"]):
        assert determine_jobs.should_run_benchmarks() is False


def test_should_run_benchmarks_no_changes() -> None:
    """Test benchmarks do NOT trigger with no changes."""
    with patch.object(determine_jobs, "changed_files", return_value=[]):
        assert determine_jobs.should_run_benchmarks() is False


def test_should_run_benchmarks_with_branch() -> None:
    """Test should_run_benchmarks passes branch to changed_files."""
    with patch.object(determine_jobs, "changed_files") as mock_changed:
        mock_changed.return_value = []
        determine_jobs.should_run_benchmarks("release")
        mock_changed.assert_called_with("release")


# ---------------------------------------------------------------------------
# _component_change_is_validate_only
# ---------------------------------------------------------------------------


@pytest.mark.parametrize(
    ("component", "changed", "expected"),
    [
        # Only a base validate file changed.
        (
            "foo",
            ["tests/components/foo/validate.esp32-idf.yaml"],
            True,
        ),
        # Only a validate variant changed.
        (
            "foo",
            ["tests/components/foo/validate-legacy.esp32-idf.yaml"],
            True,
        ),
        # Multiple validate files (all validate).
        (
            "foo",
            [
                "tests/components/foo/validate.esp32-idf.yaml",
                "tests/components/foo/validate-legacy.esp32-idf.yaml",
            ],
            True,
        ),
        # Mixed: validate + regular test must NOT be classified as validate-only.
        (
            "foo",
            [
                "tests/components/foo/validate.esp32-idf.yaml",
                "tests/components/foo/test.esp32-idf.yaml",
            ],
            False,
        ),
        # Regular test only.
        (
            "foo",
            ["tests/components/foo/test.esp32-idf.yaml"],
            False,
        ),
        # Source change disqualifies even if a validate file is also touched.
        (
            "foo",
            [
                "esphome/components/foo/foo.cpp",
                "tests/components/foo/validate.esp32-idf.yaml",
            ],
            False,
        ),
        # No matching files at all.
        ("foo", ["esphome/core/helpers.cpp"], False),
        # Filenames merely starting with "validate" but not following the
        # grammar must not match (defensive against accidental classification).
        (
            "foo",
            ["tests/components/foo/validatesomething.yaml"],
            False,
        ),
        # An unrelated component's validate change doesn't affect this one.
        (
            "foo",
            ["tests/components/bar/validate.esp32-idf.yaml"],
            False,
        ),
        # common.yaml change in the component dir disqualifies.
        (
            "foo",
            [
                "tests/components/foo/common.yaml",
                "tests/components/foo/validate.esp32-idf.yaml",
            ],
            False,
        ),
    ],
)
def test_component_change_is_validate_only(
    component: str, changed: list[str], expected: bool
) -> None:
    """The validate-only classifier rejects anything beyond validate.* edits."""
    assert (
        determine_jobs._component_change_is_validate_only(component, changed)
        is expected
    )


def test_main_emits_validate_only_components(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Directly-changed components whose only edits are validate.*.yaml are
    listed in `validate_only_components` so CI can skip their compile stage.
    """
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # foo: only validate file changed (qualifies)
    # bar: test file changed (does not qualify)
    mock_changed_files.return_value = [
        "tests/components/foo/validate.esp32-idf.yaml",
        "tests/components/bar/test.esp32-idf.yaml",
    ]

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=["foo", "bar"],
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("tests/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            side_effect=lambda files, deps: ["foo", "bar"],
        ),
        patch.object(determine_jobs, "_component_has_tests", return_value=True),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["foo", "bar"]], {}),
        ),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)
    assert output["validate_only_components"] == ["foo"]


def test_main_validate_only_excludes_transitive_components(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_changed_files: Mock,
    mock_determine_cpp_unit_tests: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """A component pulled in only as a dependency must NOT be considered
    validate-only, even if it has no source changes -- its dependency moved,
    so the compile is still required.
    """
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_determine_cpp_unit_tests.return_value = (False, [])

    # Only foo's validate file changed directly. bar is a transitive dep.
    mock_changed_files.return_value = [
        "tests/components/foo/validate.esp32-idf.yaml",
    ]

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "_is_clang_tidy_full_scan", return_value=False),
        patch.object(
            determine_jobs,
            "get_changed_components",
            return_value=["foo", "bar"],  # bar pulled in via dependencies
        ),
        patch.object(
            determine_jobs,
            "filter_component_and_test_files",
            side_effect=lambda f: f.startswith("tests/components/"),
        ),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            # deps=False -> directly_changed = [foo]; deps=True -> [foo, bar]
            side_effect=lambda files, deps: ["foo", "bar"] if deps else ["foo"],
        ),
        patch.object(determine_jobs, "_component_has_tests", return_value=True),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["foo", "bar"]], {}),
        ),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)
    # Only foo (directly changed, validate-only). bar is a transitive dep
    # and still needs compile despite no source change of its own.
    assert output["validate_only_components"] == ["foo"]


def test_main_force_all_overrides_detection(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_determine_cpp_unit_tests: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """--force-all bypasses per-feature detection and runs every job.

    Detection mocks all return False/empty (which would normally skip
    everything) -- the flag must override them. Also verifies clang-tidy
    goes to ``split`` (full scan) and the component-test matrix is
    populated from disk rather than from changed-files.
    """
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])
    mock_changed_files.return_value = []

    with (
        patch("sys.argv", ["determine-jobs.py", "--force-all"]),
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(determine_jobs, "should_run_benchmarks", return_value=False),
        # create_intelligent_batches scans every tests/components/<name>/*.yaml
        # under --force-all (~2500 YAML loads, ~10s in CI). This test only
        # asserts that main() routes to it and returns non-empty -- the
        # batching logic itself has its own dedicated tests.
        patch.object(
            determine_jobs,
            "create_intelligent_batches",
            return_value=([["fake_batch"]], None),
        ),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)

    assert output["integration_tests"] is True
    assert output["clang_tidy"] is True
    assert output["clang_tidy_mode"] == "split"
    assert output["clang_tidy_full_scan"] is True
    assert output["clang_format"] is True
    assert output["python_linters"] is True
    assert output["import_time"] is True
    assert output["device_builder"] is True
    assert output["esp32_platformio"] is True
    # esp32_platformio_components is a CSV of ESP32_PLATFORMIO_TEST_COMPONENTS
    assert "esp32" in output["esp32_platformio_components"].split(",")
    assert output["cpp_unit_tests_run_all"] is True
    assert output["cpp_unit_tests_components"] == []
    assert output["benchmarks"] is True
    # Detection helpers must not be consulted when --force-all is set
    mock_determine_integration_tests.assert_not_called()
    mock_should_run_clang_tidy.assert_not_called()
    mock_should_run_clang_format.assert_not_called()
    mock_should_run_python_linters.assert_not_called()
    mock_should_run_import_time.assert_not_called()
    mock_should_run_device_builder.assert_not_called()
    mock_esp32_platformio_components_to_test.assert_not_called()
    mock_determine_cpp_unit_tests.assert_not_called()
    # Component matrix is populated from disk (tests/components/ in the repo)
    assert output["component_test_count"] > 0
    assert len(output["component_test_batches"]) > 0


def test_main_force_all_off_uses_detection(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_determine_cpp_unit_tests: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Without --force-all, detection helpers drive the decision (regression guard)."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])
    mock_changed_files.return_value = []

    with (
        patch("sys.argv", ["determine-jobs.py"]),
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs, "create_intelligent_batches", return_value=([], {})
        ),
        patch.object(determine_jobs, "should_run_benchmarks", return_value=False),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)

    assert output["integration_tests"] is False
    assert output["clang_tidy"] is False
    assert output["clang_format"] is False
    assert output["python_linters"] is False
    assert output["esp32_platformio"] is False
    assert output["component_test_count"] == 0
    mock_determine_integration_tests.assert_called_once()
    mock_should_run_clang_tidy.assert_called_once()


@pytest.mark.parametrize(
    ("event_name", "force_all", "detected", "expected"),
    [
        # Pull requests follow the changed files
        ("pull_request", False, False, False),
        ("pull_request", False, True, True),
        # Pushes, the merge queue and ci-run-all always check the board lists
        ("push", False, False, True),
        ("merge_group", False, False, True),
        ("pull_request", True, False, True),
    ],
)
def test_main_board_lists_output(
    mock_determine_integration_tests: Mock,
    mock_should_run_clang_tidy: Mock,
    mock_should_run_clang_format: Mock,
    mock_should_run_python_linters: Mock,
    mock_should_run_import_time: Mock,
    mock_should_run_device_builder: Mock,
    mock_esp32_platformio_components_to_test: Mock,
    mock_determine_cpp_unit_tests: Mock,
    mock_changed_files: Mock,
    capsys: pytest.CaptureFixture[str],
    monkeypatch: pytest.MonkeyPatch,
    event_name: str,
    force_all: bool,
    detected: bool,
    expected: bool,
) -> None:
    """main() emits board_lists from detection on pull requests, true otherwise."""
    monkeypatch.delenv("GITHUB_ACTIONS", raising=False)
    monkeypatch.setenv("GITHUB_EVENT_NAME", event_name)

    mock_determine_integration_tests.return_value = (False, [])
    mock_should_run_clang_tidy.return_value = False
    mock_should_run_clang_format.return_value = False
    mock_should_run_python_linters.return_value = False
    mock_should_run_import_time.return_value = False
    mock_should_run_device_builder.return_value = False
    mock_esp32_platformio_components_to_test.return_value = []
    mock_determine_cpp_unit_tests.return_value = (False, [])
    mock_changed_files.return_value = []

    argv = ["determine-jobs.py"] + (["--force-all"] if force_all else [])
    with (
        patch("sys.argv", argv),
        patch.object(
            determine_jobs, "should_run_board_lists", return_value=detected
        ) as mock_board_lists,
        patch.object(determine_jobs, "get_changed_components", return_value=[]),
        patch.object(
            determine_jobs, "filter_component_and_test_files", return_value=False
        ),
        patch.object(
            determine_jobs, "get_components_with_dependencies", return_value=[]
        ),
        patch.object(
            determine_jobs,
            "detect_memory_impact_config",
            return_value={"should_run": "false"},
        ),
        patch.object(
            determine_jobs, "create_intelligent_batches", return_value=([], {})
        ),
        patch.object(determine_jobs, "should_run_benchmarks", return_value=False),
    ):
        determine_jobs.main()

    output = json.loads(capsys.readouterr().out)
    assert output["board_lists"] is expected
    # Detection is only consulted for pull requests without --force-all
    assert mock_board_lists.called is (event_name == "pull_request" and not force_all)


# Every platform the memory impact analysis can select must produce an ELF that
# find_elf_path knows how to locate. The analysis fails the job when it cannot
# find one, so a platform with an unknown layout would turn a clean build red.
_MEMORY_IMPACT_ELF_LAYOUTS = {
    # Native ESP-IDF toolchain (the esp32 default): <build>/build/<name>.elf
    "esp32-c6-idf": "build/{name}.elf",
    "esp32-idf": "build/{name}.elf",
    "esp32-c3-idf": "build/{name}.elf",
    "esp32-s2-idf": "build/{name}.elf",
    "esp32-s3-idf": "build/{name}.elf",
    # PlatformIO: <build>/.pioenvs/<name>/firmware.elf
    "esp8266-ard": ".pioenvs/{name}/firmware.elf",
    "rp2040-ard": ".pioenvs/{name}/firmware.elf",
    "rp2350-ard": ".pioenvs/{name}/firmware.elf",
    # LibreTiny: <build>/.pioenvs/<name>/raw_firmware.elf
    "bk72xx-ard": ".pioenvs/{name}/raw_firmware.elf",
    "rtl87xx-ard": ".pioenvs/{name}/raw_firmware.elf",
    "ln882x-ard": ".pioenvs/{name}/raw_firmware.elf",
    # Zephyr: <build>/.pioenvs/<name>/zephyr/[zephyr/]zephyr.elf
    "nrf52-adafruit": ".pioenvs/{name}/zephyr/zephyr/zephyr.elf",
}


def test_memory_impact_platforms_have_known_elf_layout() -> None:
    """Every selectable memory impact platform has a documented ELF layout.

    Adding a platform to the preference list without teaching find_elf_path
    where its ELF lands would fail the memory impact job on a clean build.
    """
    selectable = {
        platform.value for platform in determine_jobs.MEMORY_IMPACT_PLATFORM_PREFERENCE
    }
    selectable.add(determine_jobs.MEMORY_IMPACT_FALLBACK_PLATFORM.value)

    assert selectable == set(_MEMORY_IMPACT_ELF_LAYOUTS)


def test_memory_impact_elf_layouts_are_found(tmp_path: Path) -> None:
    """find_elf_path locates the ELF each memory impact platform produces."""
    from esphome.analyze_memory.toolchain import find_elf_path

    for platform, layout in _MEMORY_IMPACT_ELF_LAYOUTS.items():
        build_path = tmp_path / platform / ".esphome" / "build" / "mydevice"
        elf = build_path / layout.format(name=build_path.name)
        elf.parent.mkdir(parents=True)
        elf.write_text("")

        assert find_elf_path(build_path) == elf, f"{platform} ELF not found"


@pytest.mark.parametrize(
    "changed",
    [
        "esphome/arduino8266/framework.py",
        "esphome/build_gen/arduino8266.py",
        "esphome/components/esp8266/build_surgery.py",
        # Shared modules the native build depends on
        "esphome/build_helpers/idedata.py",
        "esphome/platformio/library.py",
        # Top-level esphome/*.py modules the backend imports directly
        "esphome/framework_helpers.py",
        "esphome/writer.py",
        # esp8266/__init__.py imports copy_ccache_script from it
        "esphome/platformio/toolchain.py",
        # The composite cache action must not ship unexercised
        ".github/actions/cache-arduino8266/action.yml",
        # The base config and bus packages every generated build includes
        "tests/test_build_components/build_components_base.esp8266-ard.yaml",
        "tests/test_build_components/common/uart/esp8266-ard.yaml",
    ],
)
def test_esp8266_native_components_full_list_on_infra_change(changed: str) -> None:
    """Native-ESP8266 infrastructure changes run the full test list."""
    with (
        patch.object(determine_jobs, "changed_files", return_value=[changed]),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            return_value=["wifi"],
        ),
    ):
        result = determine_jobs.esp8266_native_components_to_test()
        assert result == sorted(determine_jobs.ESP8266_NATIVE_TEST_COMPONENTS)


@pytest.mark.parametrize(
    ("changed_files", "dependency_closure", "expected"),
    [
        # A tested component alone does not schedule this job: the component
        # matrix already compiles its esp8266 fixtures with this toolchain.
        (
            ["esphome/components/mqtt/mqtt_client.cpp"],
            ["mqtt", "json"],
            [],
        ),
        (
            ["esphome/components/wifi/wifi_component.cpp"],
            ["wifi", "network"],
            [],
        ),
        # espidf infrastructure is not an esp8266-native trigger; the
        # native backend depends on esphome/build_helpers/ instead.
        (["esphome/build_gen/espidf.py"], [], []),
        (["esphome/espidf/toolchain.py"], [], []),
        (["README.md"], [], []),
    ],
)
def test_esp8266_native_components_to_test_narrowing(
    changed_files: list[str],
    dependency_closure: list[str],
    expected: list[str],
) -> None:
    """Only a native-build change schedules the native-ESP8266 job."""
    with (
        patch.object(determine_jobs, "changed_files", return_value=changed_files),
        patch.object(
            determine_jobs,
            "get_components_with_dependencies",
            return_value=dependency_closure,
        ),
    ):
        result = determine_jobs.esp8266_native_components_to_test()
        assert result == expected


def _windows_targets(entries: list[dict[str, str]]) -> list[tuple[str, str]]:
    return [(e["target"], e["ccache"]) for e in entries]


def test_windows_build_matrix_force_all_lists_every_leg() -> None:
    """--force-all schedules every leg; ccache legs appear with and without ccache."""
    with patch.object(determine_jobs, "changed_files", return_value=[]):
        entries = determine_jobs.windows_build_matrix(force_all=True)
    assert _windows_targets(entries) == [
        ("esp8266-ard", "1"),
        ("esp8266-ard", "0"),
        ("esp32-idf", "1"),
        ("esp32-idf", "0"),
        ("esp32-c3-idf", "1"),
        ("rp2040-ard", "1"),
        ("bk72xx-ard", "1"),
        ("nrf52-xiao-ble", "1"),
    ]
    # ci.yml reads these fields on every entry; the selection fields stay internal
    for entry in entries:
        assert {"target", "toolchain", "component", "ccache"} <= entry.keys()
        assert "trigger" not in entry
        assert "also_without_ccache" not in entry
    assert [e["idf_target"] for e in entries if e["toolchain"] == "esp-idf"] == [
        "esp32",
        "esp32",
        "esp32c3",
    ]


def test_windows_build_matrix_core_change_lists_every_leg() -> None:
    """A core change schedules every leg, like the other smoke tests."""
    with patch.object(
        determine_jobs, "changed_files", return_value=["esphome/core/scheduler.cpp"]
    ):
        all_legs = determine_jobs.windows_build_matrix(force_all=True)
        assert determine_jobs.windows_build_matrix() == all_legs


@pytest.mark.parametrize(
    ("changed", "expected_targets"),
    [
        # Native ESP8266 build infrastructure and platform: only the esp8266 leg
        (["esphome/build_gen/arduino8266.py"], ["esp8266-ard"]),
        (["esphome/components/esp8266/__init__.py"], ["esp8266-ard"]),
        # Native ESP-IDF infrastructure: the Xtensa and RISC-V legs
        (["esphome/espidf/toolchain.py"], ["esp32-idf", "esp32-c3-idf"]),
        (["esphome/components/esp32/__init__.py"], ["esp32-idf", "esp32-c3-idf"]),
        # The PlatformIO runner and the platforms built through it; the esp8266
        # platform imports the ccache helper from the runner's toolchain module
        (
            ["esphome/platformio/toolchain.py"],
            ["esp8266-ard", "rp2040-ard", "bk72xx-ard"],
        ),
        (["esphome/build_gen/platformio.py"], ["rp2040-ard", "bk72xx-ard"]),
        (["esphome/components/rp2/__init__.py"], ["rp2040-ard", "bk72xx-ard"]),
        (["esphome/components/libretiny/__init__.py"], ["rp2040-ard", "bk72xx-ard"]),
        # The native sdk-nrf build
        (["esphome/components/nrf52/framework.py"], ["nrf52-xiao-ble"]),
        (["esphome/components/zephyr/__init__.py"], ["nrf52-xiao-ble"]),
        # Shared by the ninja backends: esp8266, esp32 and nrf52
        (
            ["esphome/build_helpers/ninja.py"],
            ["esp8266-ard", "esp32-idf", "esp32-c3-idf", "nrf52-xiao-ble"],
        ),
        # The tools cache places every backend's install or ccache store
        (
            ["esphome/build_helpers/tools_cache.py"],
            [
                "esp8266-ard",
                "esp32-idf",
                "esp32-c3-idf",
                "rp2040-ard",
                "bk72xx-ard",
                "nrf52-xiao-ble",
            ],
        ),
        # A top-level module outside the shared set runs no Windows leg (the
        # Linux native esp8266 job still runs on it)
        (["esphome/config.py"], []),
        # A component change is covered by the Linux component matrix
        (["esphome/components/mqtt/mqtt_client.cpp"], []),
        (["README.md"], []),
    ],
)
def test_windows_build_matrix_narrowing(
    changed: list[str], expected_targets: list[str]
) -> None:
    """Each leg runs only when the build path it covers changed."""
    with patch.object(determine_jobs, "changed_files", return_value=changed):
        entries = determine_jobs.windows_build_matrix()
    assert sorted({e["target"] for e in entries}) == sorted(expected_targets)


@pytest.mark.parametrize(
    "changed",
    sorted(determine_jobs._SMOKE_HARNESS_TRIGGER_FILES)
    + sorted(determine_jobs.WINDOWS_ALL_LEGS_TRIGGER_FILES)
    + ["tests/test_build_components/build_components_base.esp32-idf.yaml"],
)
def test_windows_build_matrix_harness_change_lists_every_leg(changed: str) -> None:
    """The harness, the workflow and the shared build modules schedule every leg."""
    with patch.object(determine_jobs, "changed_files", return_value=[changed]):
        entries = determine_jobs.windows_build_matrix()
    assert len(entries) == len(determine_jobs.windows_build_matrix(force_all=True))


def test_compute_integration_test_buckets_no_durations_full_fanout() -> None:
    """Without recorded durations the fan-out stays at the maximum."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(15)]
    buckets = _buckets(files, {}, False, files)
    assert len(buckets) == determine_jobs.INTEGRATION_TESTS_SPLIT_BUCKETS
    assert sorted(f for b in buckets for f in b["tests"]) == files


def test_compute_integration_test_buckets_adaptive_count() -> None:
    """A small recorded total weight collapses to one bucket above the threshold."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(15)]
    buckets = _buckets(files, dict.fromkeys(files, 10.0), False, files)
    # 15 files x 10s recorded = 150s, under the per-bucket weight target.
    assert [(b["name"], b["tests"], b["slice"]) for b in buckets] == [("1/1", files, 0)]


def test_compute_integration_test_buckets_duration_weighted() -> None:
    """Heavy files spread across buckets instead of clustering by sorted name."""
    files = [f"tests/integration/test_{i:03d}.py" for i in range(12)]
    durations = dict.fromkeys(files, 10.0)
    durations[files[0]] = 600.0
    durations[files[1]] = 600.0
    buckets = _buckets(files, durations, False, files)
    assert len(buckets) >= 2
    heavy_buckets = [b for b in buckets if set(files[:2]) & set(b["tests"])]
    assert len(heavy_buckets) == 2, "heavy files should land in different buckets"
    assert sorted(f for b in buckets for f in b["tests"]) == files


def test_load_integration_durations_missing_or_corrupt(tmp_path: Path) -> None:
    """Missing or unparsable durations data degrades to an empty mapping."""
    with patch.object(helpers, "root_path", str(tmp_path)):
        assert determine_jobs.load_integration_durations() == {}
        durations_file = tmp_path / helpers.INTEGRATION_TEST_DURATIONS_FILE
        durations_file.parent.mkdir(parents=True)
        durations_file.write_text("not json")
        assert determine_jobs.load_integration_durations() == {}
        durations_file.write_text('{"tests/integration/test_a.py": 12.5}')
        assert determine_jobs.load_integration_durations() == {
            "tests/integration/test_a.py": 12.5
        }
        # Non-positive entries are dropped, valid ones survive
        durations_file.write_text(
            '{"tests/integration/test_a.py": 12.5, "tests/integration/test_b.py": -1}'
        )
        assert determine_jobs.load_integration_durations() == {
            "tests/integration/test_a.py": 12.5
        }
        # One non-numeric entry cannot discard the whole recording
        durations_file.write_text(
            '{"tests/integration/test_a.py": 12.5, "tests/integration/test_b.py": null}'
        )
        assert determine_jobs.load_integration_durations() == {
            "tests/integration/test_a.py": 12.5
        }
        # A non-dict top level degrades to empty
        durations_file.write_text("[12.5]")
        assert determine_jobs.load_integration_durations() == {}


def test_committed_integration_durations_are_sane() -> None:
    """The committed recording itself holds positive bounded floats."""
    raw = json.loads(
        (Path(helpers.root_path) / helpers.INTEGRATION_TEST_DURATIONS_FILE).read_text()
    )
    assert raw, "committed durations file missing or empty"
    assert all(isinstance(v, (int, float)) and 0 < v < 86400 for v in raw.values())
    assert all(k.startswith("tests/integration/test_") for k in raw)
