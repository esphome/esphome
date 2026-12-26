"""Tests for the Zephyr toolchain code generation and build."""

import asyncio
from collections.abc import Iterator
import os
from pathlib import Path
from unittest.mock import MagicMock, patch

import pytest

from esphome.components.stm32.zephyr_variants import stm32c5
from esphome.components.zephyr import (
    dts_lookup,
    framework,
    run_compile,
    zephyr_data,
    zephyr_toolchain_to_code,
)
from esphome.components.zephyr.const import KEY_PRJ_CONF
from esphome.const import (
    CONF_BOARD,
    CONF_COMPILE_PROCESS_LIMIT,
    CONF_ENVIRONMENT_VARIABLES,
    CONF_ESPHOME,
    CONF_FRAMEWORK,
    KEY_CORE,
)
from esphome.core import CORE, EsphomeError


@pytest.fixture(autouse=True)
def stm32c5_config(monkeypatch: pytest.MonkeyPatch) -> None:
    CORE.data[KEY_CORE] = {}
    stm32c5.config_schema({CONF_FRAMEWORK: {}})
    monkeypatch.setattr(dts_lookup, "get_rng_node_ref", lambda board, compat: "rng")


@pytest.fixture
def install() -> Iterator[MagicMock]:
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {}}}
    # The jobs code generation schedules are not run here, so none are scheduled
    with (
        patch.dict(os.environ),
        patch.object(framework, "install_workspace_and_toolchain") as mock,
        patch.object(CORE, "add_job"),
    ):
        yield mock


def _prj_conf() -> dict[str, object]:
    return {
        name.removeprefix("CONFIG_"): value
        for name, (value, _) in zephyr_data()[KEY_PRJ_CONF][""].items()
    }


def test_to_code_installs_then_runs_base_family_and_variant(
    install: MagicMock,
) -> None:
    asyncio.run(zephyr_toolchain_to_code({CONF_BOARD: "nucleo_c5a3zg"}, stm32c5))

    install.assert_called_once_with()
    prj_conf = _prj_conf()
    assert prj_conf["STD_CPP20"] is True  # base
    assert prj_conf["MAIN_STACK_SIZE"] == 4096  # not the base's 2048
    assert prj_conf["FPU"] is True  # family
    assert prj_conf["REBOOT"] is True  # variant
    assert "-DUSE_ZEPHYR" in CORE.build_flags


def test_to_code_installs_with_the_configured_environment(install: MagicMock) -> None:
    CORE.config[CONF_ESPHOME][CONF_ENVIRONMENT_VARIABLES] = {"HTTPS_PROXY": "proxy"}
    seen: list[str | None] = []
    install.side_effect = lambda: seen.append(os.environ.get("HTTPS_PROXY"))

    asyncio.run(zephyr_toolchain_to_code({CONF_BOARD: "nucleo_c5a3zg"}, stm32c5))

    assert seen == ["proxy"]


@pytest.fixture
def build(tmp_path: Path) -> Iterator[MagicMock]:
    """run_compile with the install, the toolchain and west mocked."""
    CORE.config_path = tmp_path / "test.yaml"
    CORE.build_path = tmp_path / "build"
    CORE.config = {CONF_ESPHOME: {CONF_ENVIRONMENT_VARIABLES: {}}}
    CORE.name = "test"
    zephyr_data()[CONF_BOARD] = "xiao_stm32c5"
    framework_path = tmp_path / "ws"
    with (
        patch.multiple(
            "esphome.components.zephyr.framework",
            check_and_install=MagicMock(),
            get_build_paths=MagicMock(return_value=(Path("/py"), framework_path)),
            install_toolchain=MagicMock(return_value=Path("/sdk")),
        ),
        patch("esphome.framework_helpers.run_command_ok", return_value=True) as run,
    ):
        yield run


def test_run_compile_builds_with_sysbuild(build: MagicMock, tmp_path: Path) -> None:
    assert run_compile(None, CORE.config) is True

    cmd = build.call_args.args[0]
    assert cmd[cmd.index("-b") + 1] == "xiao_stm32c5"
    assert "--sysbuild" in cmd
    assert cmd[cmd.index("-d") + 1] == str(tmp_path / "build" / ".west_build")
    assert build.call_args.kwargs["cwd"] == str(tmp_path / "ws")
    assert build.call_args.kwargs["env"]["ZEPHYR_SDK_INSTALL_DIR"] == str(Path("/sdk"))
    assert build.call_args.kwargs["clean_env"] is True
    assert (tmp_path / "build" / "zephyr" / "CMakeLists.txt").is_file()


@pytest.mark.parametrize(("limit", "expected"), [(None, None), (2, "2")])
def test_run_compile_passes_compile_process_limit(
    build: MagicMock, limit: int | None, expected: str | None
) -> None:
    if limit is not None:
        CORE.config[CONF_ESPHOME][CONF_COMPILE_PROCESS_LIMIT] = limit

    assert run_compile(None, CORE.config) is True

    env = build.call_args.kwargs["env"]
    assert env.get("CMAKE_BUILD_PARALLEL_LEVEL") == expected


def test_run_compile_with_a_relative_build_path(
    build: MagicMock, tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """West runs in the workspace, where a relative path names another folder."""
    monkeypatch.chdir(tmp_path)
    CORE.build_path = Path("data") / "build"
    library = Path("data") / "pio_components" / "lib"

    with patch(
        "esphome.components.zephyr.library.generate_zephyr_modules",
        return_value=[library],
    ):
        assert run_compile(None, CORE.config) is True

    cmd = build.call_args.args[0]
    build_path = Path.cwd() / "data" / "build"
    assert cmd[cmd.index("-d") + 1] == str(build_path / ".west_build")
    assert cmd[cmd.index("--") - 1] == str(build_path / "zephyr")
    cmake_lists = (build_path / "zephyr" / "CMakeLists.txt").read_text()
    modules = (Path.cwd() / library).as_posix()
    assert f'set(EXTRA_ZEPHYR_MODULES "{modules}")' in cmake_lists


def test_run_compile_fails_with_west(build: MagicMock) -> None:
    build.return_value = False
    with pytest.raises(EsphomeError, match="Zephyr native build failed"):
        run_compile(None, CORE.config)


def test_to_code_without_a_family(install: MagicMock) -> None:
    with patch(
        "esphome.components.zephyr.zephyr_variant_family_module", return_value=None
    ):
        asyncio.run(zephyr_toolchain_to_code({CONF_BOARD: "nucleo_c5a3zg"}, stm32c5))

    assert "FPU" not in _prj_conf()
    assert _prj_conf()["REBOOT"] is True
