"""Install the Zephyr framework for Zephyr toolchain builds."""

import os
from pathlib import Path
import shutil
import time

from esphome.build_helpers.tools_cache import ZEPHYR_TOOLS_CACHE, tools_cache_path
import esphome.config_validation as cv
from esphome.const import CONF_ENVIRONMENT_VARIABLES, CONF_ESPHOME
from esphome.core import CORE, EsphomeError
from esphome.core.config import environment_variables
from esphome.framework_helpers import get_python_env_executable_path, install_lock
from esphome.types import ConfigType

from . import zephyr_additional_framework_projects, zephyr_manifest, zephyr_variant
from .build_zephyr import add_ccache_env
from .framework_helpers import (
    ensure_venv,
    ensure_zephyr_requirements,
    fetch_missing_west_projects,
    install_framework,
    patch_gen_defines_dts_path,
    patch_west_build_source_dir_relpath,
    workspace_installed,
)
from .sdk_install import ensure_sdk
from .variants import ZephyrManifest

_REQUIREMENTS: Path = Path(__file__).parent / "requirements.txt"
# The SDK versions in use are unknown; a partial download untouched this long has no owner,
# so a download interrupted more than a day ago starts over
_STALE_DOWNLOAD_AGE: int = 24 * 60 * 60
# The build's tools keep their own settings there; Python takes the home folder from
# USERPROFILE on Windows
_HOME_VAR: str = "USERPROFILE" if os.name == "nt" else "HOME"
# The shell's variables the build keeps. On Windows, Python and sockets need
# SYSTEMROOT and the compiler writes its temporary files to TEMP or TMP
_SHELL_VARS: tuple[str, ...] = (
    (_HOME_VAR, "SYSTEMROOT", "TEMP", "TMP") if os.name == "nt" else (_HOME_VAR,)
)
_REPLACING_VARS: frozenset[str] = frozenset(
    {"APPLICATION_CONFIG_DIR", "CONF_FILE", "DTC_OVERLAY_FILE"}
)


def validate_environment_variables(config: ConfigType) -> None:
    """Final validation: each of these makes Zephyr skip the prj.conf or app.overlay
    ESPHome writes."""
    env_vars = environment_variables()
    # Windows matches variable names in any case
    if banned := sorted(name for name in env_vars if name.upper() in _REPLACING_VARS):
        raise cv.Invalid(
            f"esphome: environment_variables: must not set {', '.join(banned)}"
        )


def get_zephyr_tools_path() -> Path:
    # Machine-global (OS user cache dir) so all projects share one install;
    # see espidf.framework.get_idf_tools_path for the location rationale.
    return tools_cache_path(*ZEPHYR_TOOLS_CACHE)


def _get_python_env_path(framework_path: Path) -> Path:
    # One venv per workspace, so one workspace's pip install can't change another's
    return get_zephyr_tools_path() / "penvs" / framework_path.name


def _get_toolchain_path(sdk_version: str, toolchain: str) -> Path:
    return (
        get_zephyr_tools_path() / "toolchains" / f"zephyr-sdk-{sdk_version}-{toolchain}"
    )


def _get_framework_path(manifest: ZephyrManifest, version: str) -> Path:
    return (
        get_zephyr_tools_path()
        / "frameworks"
        / f"{manifest.workspace_prefix}-{version}"
    )


def build_workspace() -> tuple[ZephyrManifest, str]:
    """This build's manifest and workspace version; EsphomeError without a variant."""
    if (manifest := zephyr_manifest()) is None:
        raise EsphomeError("This build has no Zephyr variant, so no Zephyr workspace")
    return manifest, f"v{CORE.framework_version}"


def get_build_paths(manifest: ZephyrManifest, version: str) -> tuple[Path, Path]:
    """The venv's python and the workspace a build runs west in."""
    framework_path = _get_framework_path(manifest, version)
    return (
        get_python_env_executable_path(_get_python_env_path(framework_path), "python"),
        framework_path,
    )


def get_build_env(
    python_executable: Path, framework_path: Path, sdk_path: Path, ccache: str | None
) -> dict[str, str]:
    """The environment west builds in: the home folder (on Windows also the system
    and temporary folders), esphome.environment_variables and ESPHome's own
    variables. Nothing else from the shell, so no shell variable changes the
    devicetree or the build without ESPHome seeing it."""
    env = {name: value for name in _SHELL_VARS if (value := os.environ.get(name))}
    env.update(CORE.config[CONF_ESPHOME][CONF_ENVIRONMENT_VARIABLES])
    env["PATH"] = os.pathsep.join(
        filter(None, (str(python_executable.parent), env.get("PATH")))
    )
    # Zephyr's find_package calls search <PACKAGE>_ROOT, which PATH no longer covers
    search_path = os.pathsep.join(filter(None, (env["PATH"], os.environ.get("PATH"))))
    for package, program in (("DTC", "dtc"), ("GIT", "git")):
        if (
            f"{package}_ROOT" not in env
            and (found := shutil.which(program, path=search_path)) is not None
        ):
            env[f"{package}_ROOT"] = str(Path(found).parent)
    if ccache is not None:
        env["CCACHE_ROOT"] = str(Path(ccache).parent)
    env["ZEPHYR_BASE"] = str(framework_path / "zephyr")
    # The SDK sits in the esphome cache, off CMake's search path
    env["ZEPHYR_SDK_INSTALL_DIR"] = str(sdk_path)
    env["ZEPHYR_TOOLCHAIN_VARIANT"] = "zephyr"
    # Files that don't exist: west reads only the workspace's own settings, so the
    # user's ~/.westconfig and the system's can't change the build unseen
    for scope in ("GLOBAL", "SYSTEM"):
        env[f"WEST_CONFIG_{scope}"] = str(
            framework_path / ".west" / f"no-{scope.lower()}-config"
        )
    add_ccache_env(env, ccache, ZEPHYR_TOOLS_CACHE)
    return env


def install_workspace_and_toolchain() -> tuple[Path, Path, Path]:
    """Install the workspace, then the toolchain its ``zephyr/SDK_VERSION`` picks.
    Returns the venv's python, the workspace and the SDK."""
    manifest, version = build_workspace()
    check_and_install(manifest, version, zephyr_additional_framework_projects())
    python_executable, framework_path = get_build_paths(manifest, version)
    return (
        python_executable,
        framework_path,
        install_toolchain(framework_path, zephyr_variant().toolchain),
    )


def check_and_install(
    manifest: ZephyrManifest, version: str, projects: frozenset[str]
) -> None:
    """Install the workspace with the ``projects`` the build needs beyond the
    manifest's required ones; a workspace only gains projects, since the builds of
    one version share it."""
    framework_path = _get_framework_path(manifest, version)
    with install_lock(get_zephyr_tools_path(), framework_path.name):
        _check_and_install(manifest, version, framework_path, projects)


def _check_and_install(
    manifest: ZephyrManifest,
    version: str,
    framework_path: Path,
    projects: frozenset[str],
) -> None:
    python_env_path = _get_python_env_path(framework_path)
    env_python_path = get_python_env_executable_path(python_env_path, "python")
    install_venv = ensure_venv(python_env_path, _REQUIREMENTS, version)

    wanted = set(projects | manifest.source.required)
    if not workspace_installed(framework_path):
        install_framework(
            env_python_path, framework_path, manifest.source, version, wanted
        )
        (framework_path / ".ready").touch()
    else:
        fetch_missing_west_projects(
            env_python_path, framework_path, manifest.source, version, wanted
        )
    # Every run: existing installs need these too, and they are no-ops once applied
    patch_gen_defines_dts_path(framework_path)
    patch_west_build_source_dir_relpath(framework_path)

    ensure_zephyr_requirements(python_env_path, framework_path, install_venv, version)


def _read_sdk_version(framework_path: Path) -> str:
    sdk_version_file = framework_path / "zephyr" / "SDK_VERSION"
    try:
        sdk_version = sdk_version_file.read_text(encoding="utf-8").strip()
    except OSError as err:
        raise EsphomeError(
            f"Can't read the Zephyr SDK version from {sdk_version_file}: {err}"
        ) from err
    if not sdk_version:
        raise EsphomeError(f"{sdk_version_file} names no Zephyr SDK version")
    return sdk_version


def install_toolchain(framework_path: Path, toolchain: str) -> Path:
    """Install the SDK named by the workspace's ``zephyr/SDK_VERSION``; returns its folder."""
    sdk_version = _read_sdk_version(framework_path)
    sdk_path = _get_toolchain_path(sdk_version, toolchain)
    cutoff = time.time() - _STALE_DOWNLOAD_AGE

    def _keep_leftover(leftover: Path) -> bool:
        part = leftover.with_name(leftover.name.removesuffix(".meta"))
        for candidate in (part, part.with_name(f"{part.name}.meta")):
            try:
                if candidate.stat().st_mtime >= cutoff:
                    return True
            except FileNotFoundError:
                continue
        return False

    ensure_sdk(
        sdk_path,
        sdk_version,
        toolchain,
        keep_leftover=_keep_leftover,
        lock_root=get_zephyr_tools_path(),
    )
    return sdk_path
