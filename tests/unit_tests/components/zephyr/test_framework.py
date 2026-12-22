"""Tests for the Zephyr framework installer."""

from collections.abc import Iterator
import os
from pathlib import Path
import time
from types import ModuleType
from typing import Any
from unittest.mock import MagicMock, patch

import platformdirs
import pytest

from esphome.components.zephyr import framework, framework_helpers, sdk_install
from esphome.components.zephyr.variants import (
    ZEPHYR_MAINLINE,
    ZephyrVariant,
    ZephyrVariantResolved,
    set_variant_core_data,
)
import esphome.config_validation as cv
from esphome.const import (
    CONF_BOARD,
    CONF_ENVIRONMENT_VARIABLES,
    CONF_ESPHOME,
    KEY_CORE,
    KEY_FRAMEWORK_VERSION,
)
from esphome.core import CORE, EsphomeError
import esphome.final_validate as fv

TOOLCHAIN: str = "riscv64-zephyr-elf"


VERSION = "v4.5.0"
# The workspace folder, which also names its venv
WORKSPACE = f"zephyr-{VERSION}"
HALS: frozenset[str] = frozenset({"hal_stm32"})
# The project filter of a workspace with HALS
FILTER = ",".join(
    [
        "-hal_.*",
        "-nrf_hw_models",
        *(f"+{h}" for h in sorted(HALS | ZEPHYR_MAINLINE.source.required)),
    ]
)


@pytest.fixture
def zephyr_tools(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """Keep the test out of the real ~/.cache/esphome."""
    monkeypatch.setenv("ESPHOME_ZEPHYR_PREFIX", str(tmp_path / "cache"))
    return (tmp_path / "cache").resolve()


@pytest.fixture
def workspace(zephyr_tools: Path) -> Path:
    return zephyr_tools / "frameworks" / WORKSPACE


@pytest.fixture
def mock_west(zephyr_tools: Path, workspace: Path) -> Iterator[MagicMock]:
    """run_command_ok for west and pip, with a built venv; west init leaves a
    workspace."""
    (zephyr_tools / "penvs" / WORKSPACE).mkdir(parents=True)

    def _run(cmd: list[str], **kwargs: Any) -> bool:
        if "init" in cmd:
            _mark_installed(workspace)
            (workspace / ".ready").unlink()
        return True

    with (
        patch.object(framework, "ensure_venv", return_value=False),
        patch.object(framework_helpers, "rmdir"),
        patch.object(framework_helpers, "run_command_ok", side_effect=_run) as run,
    ):
        yield run


def _subcommands(run: MagicMock) -> list[str]:
    return [
        c.args[0][c.args[0].index("west" if "west" in c.args[0] else "pip") + 1]
        for c in run.call_args_list
    ]


def _west_call(run: MagicMock, subcommand: str) -> list[str]:
    (cmd,) = (c.args[0] for c in run.call_args_list if subcommand in c.args[0])
    return cmd[cmd.index(subcommand) :]


def _mark_installed(workspace: Path, projects: frozenset[str] = HALS) -> None:
    (workspace / ".west").mkdir(parents=True, exist_ok=True)
    (workspace / ".west" / "config").touch()
    (workspace / "zephyr" / "scripts").mkdir(parents=True, exist_ok=True)
    (workspace / "zephyr" / "scripts" / "requirements.txt").touch()
    (workspace / ".west_projects").write_text(
        "\n".join(sorted(projects | ZEPHYR_MAINLINE.source.required)), encoding="utf-8"
    )
    (workspace / ".ready").touch()


def _check_and_install(projects: frozenset[str] = HALS) -> None:
    framework.check_and_install(ZEPHYR_MAINLINE, VERSION, projects)


def test_check_and_install_builds_the_venv(
    zephyr_tools: Path, mock_west: MagicMock
) -> None:
    """Each workspace gets its own venv, built from zephyr/requirements.txt
    under the workspace's lock only."""
    with (
        patch.object(framework, "ensure_venv", return_value=False) as ensure,
        patch("filelock.FileLock") as file_lock,
    ):
        _check_and_install()

    ensure.assert_called_once_with(
        zephyr_tools / "penvs" / WORKSPACE,
        Path(framework.__file__).parent / "requirements.txt",
        VERSION,
    )
    assert framework._REQUIREMENTS.is_file()
    assert [Path(c.args[0]).name for c in file_lock.call_args_list] == [
        f"{WORKSPACE}.lock"
    ]


def test_fresh_install_fetches_only_the_wanted_hals(
    workspace: Path, mock_west: MagicMock
) -> None:
    _check_and_install()

    assert _subcommands(mock_west) == ["init", "config", "update", "list", "install"]
    assert _west_call(mock_west, "init") == [
        "init",
        "-m",
        ZEPHYR_MAINLINE.source.url,
        "-o=--depth=1",
        "--mr",
        VERSION,
        str(workspace),
    ]
    assert _west_call(mock_west, "config")[-1] == FILTER
    assert (workspace / ".ready").exists()
    assert (workspace / ".west_projects").read_text(encoding="utf-8").split() == (
        sorted(HALS | ZEPHYR_MAINLINE.source.required)
    )


def test_installed_workspace_checks_the_hals(
    zephyr_tools: Path, workspace: Path, mock_west: MagicMock
) -> None:
    """Every build checks the names, so an unknown HAL fails on any workspace."""
    _mark_installed(workspace)
    (zephyr_tools / "penvs" / WORKSPACE / ".zephyr_reqs_ready").touch()

    _check_and_install()

    assert _subcommands(mock_west) == ["list"]
    assert set(_west_call(mock_west, "list")) >= HALS


def test_unknown_hal_fails_first(workspace: Path, mock_west: MagicMock) -> None:
    _mark_installed(workspace)
    mock_west.side_effect = None
    mock_west.return_value = False

    with pytest.raises(EsphomeError, match="west list failed .* Zephyr v4.5.0"):
        _check_and_install(frozenset({"hal_unknown"}))

    assert _subcommands(mock_west) == ["list"]


def test_new_hal_is_added_to_the_filter(
    zephyr_tools: Path, workspace: Path, mock_west: MagicMock
) -> None:
    """A workspace only gains HALs; the ones already there stay in the filter."""
    _mark_installed(workspace, frozenset({"hal_nordic"}))
    (zephyr_tools / "penvs" / WORKSPACE / ".zephyr_reqs_ready").touch()

    _check_and_install()

    assert _subcommands(mock_west) == ["list", "config", "update"]
    assert _west_call(mock_west, "update") == [
        "update",
        "--narrow",
        "--fetch-opt=--depth=1",
    ]
    assert "+hal_stm32" in _west_call(mock_west, "config")[-1]
    assert "+hal_nordic" in _west_call(mock_west, "config")[-1]
    assert "hal_nordic" in (workspace / ".west_projects").read_text(encoding="utf-8")


def test_rebuilt_venv_reinstalls_only_zephyr_requirements(
    zephyr_tools: Path, workspace: Path, mock_west: MagicMock
) -> None:
    _mark_installed(workspace)

    with patch.object(framework, "ensure_venv", return_value=True):
        _check_and_install()

    assert _subcommands(mock_west) == ["list", "install"]
    assert (zephyr_tools / "penvs" / WORKSPACE / ".zephyr_reqs_ready").exists()


def test_installed_workspace_gets_the_patches(
    workspace: Path, mock_west: MagicMock
) -> None:
    _mark_installed(workspace)

    with (
        patch.object(framework, "patch_gen_defines_dts_path") as gen_defines,
        patch.object(framework, "patch_west_build_source_dir_relpath") as west_build,
    ):
        _check_and_install()

    gen_defines.assert_called_once_with(workspace)
    west_build.assert_called_once_with(workspace)


def _make_framework(tmp_path: Path, sdk_version: str = "1.0.1") -> Path:
    framework_path = tmp_path / "framework"
    (framework_path / "zephyr").mkdir(parents=True)
    (framework_path / "zephyr" / "SDK_VERSION").write_text(sdk_version)
    return framework_path


@pytest.fixture
def mock_download(zephyr_tools: Path) -> Iterator[MagicMock]:
    """download_and_extract() as seen by the installer; it creates the extract dir."""

    def _extract(*args: Any, **kwargs: Any) -> str:
        Path(args[3]).mkdir(parents=True, exist_ok=True)
        return "https://example.com/archive"

    with (
        patch.object(sdk_install, "download_and_extract", side_effect=_extract) as m,
        patch.object(
            sdk_install,
            "get_sdk_host_info",
            return_value=("linux", "x86_64", "tar.xz"),
        ),
    ):
        yield m


def test_toolchain_path_is_per_sdk_version_and_toolchain(zephyr_tools: Path) -> None:
    assert (
        framework._get_toolchain_path("1.0.1", TOOLCHAIN)
        == zephyr_tools / "toolchains" / f"zephyr-sdk-1.0.1-{TOOLCHAIN}"
    )


def test_toolchain_path_default_is_global_cache(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.delenv("ESPHOME_ZEPHYR_PREFIX", raising=False)
    expected = (
        Path(platformdirs.user_cache_dir("esphome", appauthor=False))
        / "zephyr"
        / "toolchains"
        / f"zephyr-sdk-1.0.1-{TOOLCHAIN}"
    ).resolve()
    assert framework._get_toolchain_path("1.0.1", TOOLCHAIN) == expected


def test_install_toolchain_downloads_minimal_and_toolchain(
    tmp_path: Path, mock_download: MagicMock
) -> None:
    """The SDK version comes from the workspace's zephyr/SDK_VERSION."""
    framework_path = _make_framework(tmp_path)
    sdk_path = framework._get_toolchain_path("1.0.1", TOOLCHAIN)

    assert framework.install_toolchain(framework_path, TOOLCHAIN) == sdk_path

    (minimal, toolchain) = mock_download.call_args_list
    assert minimal.args[0] == sdk_install.SDK_NG_MINIMAL_MIRRORS
    assert minimal.args[3] == sdk_path
    assert toolchain.args[0] == sdk_install.SDK_NG_TOOLCHAIN_GNU_MIRRORS
    assert toolchain.args[1]["VERSION"] == "1.0.1"
    assert toolchain.args[1]["toolchain"] == TOOLCHAIN
    assert toolchain.args[3] == sdk_path / "gnu" / TOOLCHAIN
    assert (sdk_path / ".ready").exists()


def test_install_toolchain_locks_per_sdk_and_toolchain(
    tmp_path: Path, mock_download: MagicMock
) -> None:
    framework_path = _make_framework(tmp_path)

    with patch("filelock.FileLock") as file_lock:
        framework.install_toolchain(framework_path, TOOLCHAIN)

    lock_files = [Path(c.args[0]).name for c in file_lock.call_args_list]
    assert lock_files == [f"toolchain-zephyr-sdk-1.0.1-{TOOLCHAIN}.lock"]


def test_install_toolchain_raises_without_sdk_version(
    tmp_path: Path, zephyr_tools: Path
) -> None:
    """A workspace with no SDK_VERSION file names the file it could not read."""
    with pytest.raises(EsphomeError, match="SDK_VERSION"):
        framework.install_toolchain(tmp_path, TOOLCHAIN)


def test_install_toolchain_raises_on_an_empty_sdk_version(
    tmp_path: Path, zephyr_tools: Path
) -> None:
    framework_path = _make_framework(tmp_path, sdk_version="\n")

    with pytest.raises(EsphomeError, match="names no Zephyr SDK version"):
        framework.install_toolchain(framework_path, TOOLCHAIN)


def test_install_toolchain_removes_only_stale_partial_downloads(
    tmp_path: Path, mock_download: MagicMock
) -> None:
    """A fresh leftover may belong to a running build; a resumed part keeps its old meta."""
    framework_path = _make_framework(tmp_path)
    toolchains = framework._get_toolchain_path("1.0.1", TOOLCHAIN).parent
    toolchains.mkdir(parents=True)
    stale = toolchains / "zephyr-sdk-0.17.4-arm-zephyr-eabi.toolchain.archive.part"
    stale_meta = stale.with_name(f"{stale.name}.meta")
    fresh = toolchains / "zephyr-sdk-1.0.2-arm-zephyr-eabi.toolchain.archive.part"
    fresh_meta = fresh.with_name(f"{fresh.name}.meta")
    for leftover in (stale, stale_meta, fresh, fresh_meta):
        leftover.write_text("")
    two_days_ago = time.time() - 2 * 24 * 60 * 60
    for old in (stale, stale_meta, fresh_meta):
        os.utime(old, (two_days_ago, two_days_ago))

    framework.install_toolchain(framework_path, TOOLCHAIN)

    assert not stale.exists()
    assert not stale_meta.exists()
    assert fresh.exists()
    assert fresh_meta.exists()


def test_build_workspace(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(framework, "zephyr_manifest", lambda: ZEPHYR_MAINLINE)
    CORE.data[KEY_CORE] = {KEY_FRAMEWORK_VERSION: cv.Version(4, 5, 0)}
    assert framework.build_workspace() == (ZEPHYR_MAINLINE, VERSION)


def test_build_workspace_without_a_variant(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(framework, "zephyr_manifest", lambda: None)
    with pytest.raises(EsphomeError, match="no Zephyr variant"):
        framework.build_workspace()


def test_workspace_is_installed_before_the_variants_toolchain(
    workspace: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The workspace first: the toolchain's version is in its zephyr/SDK_VERSION."""
    family = ModuleType("chipfam_family")
    family.FAMILY = "chipfam"
    family.ADDITIONAL_FRAMEWORK_PROJECTS = HALS
    variant = ZephyrVariant(
        name="chip1",
        family_module=family,
        manifest=ZEPHYR_MAINLINE,
        toolchain=TOOLCHAIN,
    )
    CORE.data[KEY_CORE] = {}
    set_variant_core_data(
        ZephyrVariantResolved(variant, ZEPHYR_MAINLINE, cv.Version(4, 5, 0)),
        {CONF_BOARD: "chip1_dk"},
        bootloader="",
    )
    calls: list[tuple[object, ...]] = []
    monkeypatch.setattr(
        framework, "check_and_install", lambda *args: calls.append(("workspace", *args))
    )
    sdk_path = Path("/sdk")

    def install_toolchain(*args: object) -> Path:
        calls.append(("toolchain", *args))
        return sdk_path

    monkeypatch.setattr(framework, "install_toolchain", install_toolchain)

    assert framework.install_workspace_and_toolchain() == (
        *framework.get_build_paths(ZEPHYR_MAINLINE, VERSION),
        sdk_path,
    )
    assert calls == [
        ("workspace", ZEPHYR_MAINLINE, VERSION, HALS),
        ("toolchain", workspace, TOOLCHAIN),
    ]


def test_build_paths_and_env(workspace: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """West runs from the workspace with the venv first on PATH and the SDK named."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {"PATH": "/configured"}}}
    monkeypatch.setenv("PATH", "/usr/bin")
    monkeypatch.setenv("SHELL_ONLY", "1")
    monkeypatch.setenv(framework._HOME_VAR, "/home/user")
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)
    assert framework_path == workspace

    env = framework.get_build_env(python, framework_path, Path("/sdk"), None)

    assert env["PATH"].split(os.pathsep) == [str(python.parent), "/configured"]
    assert "SHELL_ONLY" not in env
    assert env[framework._HOME_VAR] == "/home/user"
    assert env["ZEPHYR_BASE"] == str(workspace / "zephyr")
    assert env["ZEPHYR_SDK_INSTALL_DIR"] == str(Path("/sdk"))
    assert env["ZEPHYR_TOOLCHAIN_VARIANT"] == "zephyr"
    assert env["CCACHE_DISABLE"] == "1"


def test_build_env_keeps_west_off_the_user_and_system_settings(
    workspace: Path,
) -> None:
    """West reads its global and system settings from files that don't exist, whatever
    esphome.environment_variables says, so only the workspace's own settings count."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {
        CONF_ESPHOME: {
            CONF_ENVIRONMENT_VARIABLES: {"WEST_CONFIG_GLOBAL": "/configured"}
        }
    }
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)

    env = framework.get_build_env(python, framework_path, Path("/sdk"), None)

    for name in ("WEST_CONFIG_GLOBAL", "WEST_CONFIG_SYSTEM"):
        assert Path(env[name]).parent == workspace / ".west"
        assert not Path(env[name]).exists()
    assert env["WEST_CONFIG_GLOBAL"] != env["WEST_CONFIG_SYSTEM"]


@pytest.mark.parametrize(
    ("found", "ccache", "roots"),
    [
        ({}, None, {}),
        ({"dtc": "/opt/dtc/bin/dtc"}, None, {"DTC_ROOT": str(Path("/opt/dtc/bin"))}),
        ({"git": "/opt/git/bin/git"}, None, {"GIT_ROOT": str(Path("/opt/git/bin"))}),
        ({}, "/opt/cc/ccache", {"CCACHE_ROOT": str(Path("/opt/cc"))}),
    ],
)
def test_build_env_points_cmake_at_its_tools(
    workspace: Path,
    monkeypatch: pytest.MonkeyPatch,
    found: dict[str, str],
    ccache: str | None,
    roots: dict[str, str],
) -> None:
    """Set only for a tool that is there; Zephyr finds it through <Package>_ROOT."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {}}}
    monkeypatch.setattr(
        framework.shutil, "which", lambda program, path=None: found.get(program)
    )
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)

    env = framework.get_build_env(python, framework_path, Path("/sdk"), ccache)

    assert {k: v for k, v in env.items() if k.endswith("_ROOT")} == roots


def test_build_env_keeps_a_configured_tool_root(
    workspace: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A <Package>_ROOT from esphome.environment_variables wins over a tool found."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {
        CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {"DTC_ROOT": "/configured/dtc"}}
    }
    monkeypatch.setattr(
        framework.shutil, "which", lambda program, path=None: f"/usr/bin/{program}"
    )
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)

    env = framework.get_build_env(python, framework_path, Path("/sdk"), None)

    assert env["DTC_ROOT"] == "/configured/dtc"
    assert env["GIT_ROOT"] == str(Path("/usr/bin"))


@pytest.mark.parametrize(
    ("env_vars", "banned"),
    [
        ({"APPLICATION_CONFIG_DIR": "mine"}, "APPLICATION_CONFIG_DIR"),
        ({"CONF_FILE": "mine"}, "CONF_FILE"),
        ({"DTC_OVERLAY_FILE": "mine"}, "DTC_OVERLAY_FILE"),
        ({"conf_file": "mine"}, "conf_file"),
        ({"EXTRA_DTC_OVERLAY_FILE": "mine"}, None),
    ],
)
def test_validate_environment_variables(
    env_vars: dict[str, str], banned: str | None
) -> None:
    """Each banned name would make Zephyr skip the prj.conf or app.overlay ESPHome writes."""
    token = fv.full_config.set({CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: env_vars}})
    try:
        if banned is None:
            framework.validate_environment_variables({})
        else:
            with pytest.raises(cv.Invalid, match=f"must not set {banned}$"):
                framework.validate_environment_variables({})
    finally:
        fv.full_config.reset(token)


def test_build_env_searches_the_configured_path_first(
    workspace: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The tools are looked for where the step looks first, then on the shell's PATH."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {"PATH": "/configured"}}}
    monkeypatch.setenv("PATH", "/usr/bin")
    searched: list[str | None] = []

    def which(program: str, path: str | None = None) -> None:
        searched.append(path)

    monkeypatch.setattr(framework.shutil, "which", which)
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)

    framework.get_build_env(python, framework_path, Path("/sdk"), None)

    assert [path.split(os.pathsep) for path in searched] == [
        [str(python.parent), "/configured", "/usr/bin"]
    ] * 2


def test_build_env_keeps_the_windows_system_variables(
    workspace: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Without SYSTEMROOT Python's platform module waits and sockets fail; PATHEXT
    differs between shells, so it stays out."""
    CORE.build_path = workspace.parent / "build"
    CORE.config_path = workspace.parent / "test.yaml"
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {}}}
    monkeypatch.setattr(
        framework, "_SHELL_VARS", ("USERPROFILE", "SYSTEMROOT", "TEMP", "TMP")
    )
    monkeypatch.setenv("USERPROFILE", "C:/Users/user")
    monkeypatch.setenv("SYSTEMROOT", "C:/Windows")
    monkeypatch.setenv("TEMP", "C:/Temp")
    monkeypatch.delenv("TMP", raising=False)
    monkeypatch.setenv("PATHEXT", ".COM;.EXE")
    python, framework_path = framework.get_build_paths(ZEPHYR_MAINLINE, VERSION)

    env = framework.get_build_env(python, framework_path, Path("/sdk"), None)

    assert env["USERPROFILE"] == "C:/Users/user"
    assert env["SYSTEMROOT"] == "C:/Windows"
    assert env["TEMP"] == "C:/Temp"
    assert "TMP" not in env
    assert "PATHEXT" not in env
