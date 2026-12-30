"""Guard the lazy-import contract of ``esphome.__main__``.

Every ``esphome`` invocation pays for whatever ``esphome.__main__``
imports at module level before the requested command runs. The
dashboard and device-builder spawn one ``esphome upload`` subprocess
per device, so keeping validation/codegen machinery out of the
top-level import directly lowers the RAM cost of each concurrent
upload (the upload/logs fast path in ``esphome.compiled_config``
never needs them).

``script/check_import_time.py`` budgets import *time* in CI; this
test pins down *which* heavy modules must stay out entirely.
"""

from __future__ import annotations

import importlib.util
from pathlib import Path
import subprocess
import sys

import pytest

# Modules that must only load for the commands that actually use them
# (compile/config validation, shell completion), never from a bare
# ``import esphome.__main__``.
HEAVY_MODULES = (
    "argcomplete",
    "esphome.codegen",
    "esphome.config",
    "esphome.config_validation",
    "esphome.cpp_generator",
    "esphome.loader",
    "voluptuous",
)

# Everything the storage fast path must keep out of sys.modules; the
# existence guard and the leak check must watch the same list.
FAST_PATH_HEAVY_MODULES = HEAVY_MODULES + (
    "esphome.components.esp32",
    # A native backend module resolves artifact paths on this path; its
    # framework half pulls in the whole package-download stack
    "esphome.platformio.registry",
)

# Heavy only for modules that must not know about the API transport;
# in the existence guard so a rename can't silently no-op its check.
API_HEAVY_MODULES = ("aioesphomeapi",)

# Heavy only for the single-config dispatch path: the bundle suffix
# check reads BUNDLE_EXTENSION from esphome.const so an ordinary run
# never pays for the bundle machinery and its tarfile chain.
BUNDLE_HEAVY_MODULES = ("esphome.bundle", "tarfile")

# Heavy only for a cache-hit upload/logs run: the JSON cache parse must
# not resolve pyyaml or the yaml_util chain (the read_config fallback
# still uses both).
CACHE_HIT_HEAVY_MODULES = ("esphome.yaml_util", "yaml")

# The OTA upload code and the image checks it uses load only for an upload,
# never from a bare ``import esphome.__main__``.
UPLOAD_HEAVY_MODULES = (
    "esphome.cli.delta_patch",
    "esphome.cli.delta_upload",
    "esphome.cli.ota_upload",
    "esphome.cli.upload",
    "esphome.ota_image",
)

# Upload, logs and CLI code a target platform must never load: every config
# and compile run imports its platform. Packages count with their submodules.
PLATFORM_HEAVY_MODULES = (
    "aioesphomeapi",
    "esphome.__main__",
    "esphome.api_client",
    "esphome.bundle",
    "esphome.cli",
    "esphome.espota2",
    "esphome.mqtt",
    "esphome.ota_image",
    "esphome.upload_targets",
    "esphome.web_server_logs",
    "esphome.web_server_ota",
    "esphome.zeroconf",
)

# Stdlib modules deferred out of the dispatch fast path: a cache-hit
# upload/logs run never writes a file (tempfile), spawns a process
# (subprocess), parses a URL (urllib.parse), or prints a serial
# permission hint (getpass). shutil is deferred too but unwatchable:
# argparse imports it from every add_argument on py3.14. urllib.parse
# is only watchable on 3.13+ where pathlib stopped importing it.
STDLIB_FAST_PATH_MODULES = (
    "tempfile",
    "subprocess",
    "getpass",
    "datetime",
    *(("urllib.parse",) if sys.version_info >= (3, 13) else ()),
)


def _leaked_heavy_modules(module: str, extra: tuple[str, ...] = ()) -> str:
    """Import ``module`` in a subprocess and report the heavy modules it pulled.

    Any ``esphome.components.*`` package counts as heavy: executing a
    component package drags in codegen/validation machinery by design.
    ``extra`` adds modules that are heavy for this caller specifically.
    """
    check = (
        f"import sys; import {module}; "
        f"leaked = [m for m in {HEAVY_MODULES + extra!r} if m in sys.modules]; "
        "leaked += [m for m in sys.modules if m.startswith('esphome.components.')]; "
        "print(','.join(leaked))"
    )
    result = subprocess.run(
        [sys.executable, "-c", check],
        capture_output=True,
        text=True,
        check=True,
    )
    return result.stdout.strip()


def test_main_module_does_not_query_the_os_version() -> None:
    """``import esphome.__main__`` must not call ``platform.uname()`` (or ``system()``, which uses it).

    On Windows they query WMI and fall back to running ``ver`` (importing
    subprocess) when that fails, so the stdlib leak check below went flaky.
    """
    check = (
        "import platform\n"
        "def fail(*args, **kwargs):\n"
        "    raise AssertionError('platform queried at import time')\n"
        "platform.uname = fail\n"
        "import esphome.__main__"
    )
    subprocess.run([sys.executable, "-c", check], check=True)


def test_main_module_does_not_import_heavy_modules() -> None:
    """A bare ``import esphome.__main__`` must not drag in validation/codegen.

    The stdlib watch list rides along here because this check runs in a
    clean subprocess: a module-level re-import anywhere on the chain is
    caught, which the dispatch fixture (whose setup pre-imports them and
    pops before dispatch) structurally cannot do.
    """
    leaked = _leaked_heavy_modules(
        "esphome.__main__", extra=UPLOAD_HEAVY_MODULES + STDLIB_FAST_PATH_MODULES
    )
    assert not leaked, (
        f"esphome.__main__ imports heavy modules at top level: {leaked}. "
        "Import them lazily inside the command that needs them instead; "
        "every esphome invocation (including each parallel dashboard "
        "upload subprocess) pays for top-level imports."
    )


def test_watched_heavy_modules_exist() -> None:
    """A renamed heavy module would silently disable the leak checks."""
    for module in (
        FAST_PATH_HEAVY_MODULES
        + API_HEAVY_MODULES
        + BUNDLE_HEAVY_MODULES
        + CACHE_HIT_HEAVY_MODULES
        + STDLIB_FAST_PATH_MODULES
        + UPLOAD_HEAVY_MODULES
        + PLATFORM_HEAVY_MODULES
    ):
        assert importlib.util.find_spec(module) is not None, (
            f"{module} no longer resolves; update the heavy-module lists"
        )


def _leaked_from_fixture(
    fixture_path: Path,
    env: dict[str, str],
    script_name: str,
    extra: tuple[str, ...] = (),
) -> str:
    """Run a fixture script with the watched modules on argv.

    ``env`` comes from the ``probe_env`` fixture so the child can import
    the repo checkout; a non-zero exit surfaces the child's stderr.
    """
    script = fixture_path / "lazy_imports" / script_name
    result = subprocess.run(
        [sys.executable, str(script), *FAST_PATH_HEAVY_MODULES, *extra],
        capture_output=True,
        text=True,
        env=env,
        check=False,
    )
    assert result.returncode == 0, result.stderr
    return result.stdout.strip()


def test_storage_json_fast_path_does_not_import_heavy_modules(
    fixture_path: Path,
    probe_env: dict[str, str],
) -> None:
    """``apply_to_core`` runs on the upload/logs fast path for every
    platform; parsing the stored framework version must not drag in the
    validation stack or the esp32 component package.
    """
    leaked = _leaked_from_fixture(fixture_path, probe_env, "storage_json_fast_path.py")
    assert not leaked, (
        f"storage_json.apply_to_core pulls in heavy modules: {leaked}. "
        "The upload/logs fast path skips validation; importing the "
        "validation stack anyway defeats the validated-config cache."
    )


def test_esptool_upload_fast_path_does_not_import_heavy_modules(
    fixture_path: Path,
    probe_env: dict[str, str],
) -> None:
    """The esptool serial upload reads the esp32 variant from CORE.data;
    resolving it must not drag in the esp32 component package or the
    validation stack.
    """
    leaked = _leaked_from_fixture(
        fixture_path, probe_env, "esptool_upload_fast_path.py"
    )
    assert not leaked, (
        f"upload_using_esptool pulls in heavy modules: {leaked}. "
        "The upload fast path skips validation; importing the validation "
        "stack anyway defeats the validated-config cache."
    )


def test_native_upload_fast_path_does_not_import_heavy_modules(
    fixture_path: Path,
    probe_env: dict[str, str],
) -> None:
    """The native-toolchain serial upload dispatches through a
    toolchain-keyed backend table; resolving the flash image must not drag
    in the esp32 or esp8266 component package or the validation stack.
    """
    leaked = _leaked_from_fixture(
        fixture_path,
        probe_env,
        "native_upload_fast_path.py",
        # The cache-hit modules guard the espidf toolchain import chain:
        # a top-level yaml import there would tax every upload subprocess.
        extra=("esphome.components.esp8266", *CACHE_HIT_HEAVY_MODULES),
    )
    assert not leaked, (
        f"native upload_using_esptool pulls in heavy modules: {leaked}. "
        "The upload fast path skips validation; importing a platform "
        "component package executes its codegen module by design."
    )


def test_api_client_does_not_import_heavy_modules() -> None:
    """``esphome.api_client`` is on the logs fast path and must stay light.

    Importing it must not execute any component package (the api package
    pulls the whole validation stack: logger, esp32, writer, config,
    jinja2, voluptuous).
    """
    leaked = _leaked_heavy_modules("esphome.api_client")
    assert not leaked, (
        f"esphome.api_client imports heavy modules at top level: {leaked}. "
        "The logs fast path skips validation; importing the validation "
        "stack anyway defeats the validated-config cache."
    )


# Packages a domain needs for its own schema; cheap and never an integration
_ENTITY_COMPONENT_DEPENDENCIES = {
    "infrared": ("esphome.components.ir_rf_base",),
    "light": ("esphome.components.power_supply", "esphome.components.const.css_colors"),
    "radio_frequency": ("esphome.components.ir_rf_base",),
}


def _entity_components() -> list[str]:
    """Every platform component that registers entities, found from source."""
    components = Path(__file__).parents[2] / "esphome" / "components"
    return sorted(
        init.parent.name
        for init in components.glob("*/__init__.py")
        if "IS_PLATFORM_COMPONENT = True" in (text := init.read_text(encoding="utf-8"))
        and ("setup_entity(" in text or "queue_entity_register(" in text)
    )


def test_entity_component_tables_match_discovery() -> None:
    """Catch stale table entries and a discovery that silently finds nothing."""
    found = set(_entity_components())
    stale = _ENTITY_COMPONENT_DEPENDENCIES.keys() - found
    assert not stale, f"not discovered as entity components: {sorted(stale)}"


@pytest.mark.parametrize("component", _entity_components())
def test_entity_component_does_not_import_integrations(component: str) -> None:
    """An entity component must not drag in its optional integrations.

    The mqtt/web_server/zigbee schema fragments live in
    ``esphome.core.entity_helpers``; the integration packages (and the
    esp32/logger chains mqtt and zigbee pull in) must only load when the
    user's config actually uses them.
    """
    own = f"esphome.components.{component}"
    allowed = (
        "esphome.components",
        own,
        "esphome.components.const",
        *_ENTITY_COMPONENT_DEPENDENCIES.get(component, ()),
    )
    check = (
        f"import sys; import {own}; "
        f"leaked = [m for m in sys.modules "
        f"if m.startswith('esphome.components') and m not in {allowed!r} "
        f"and not m.startswith('{own}.')]; "
        "print(','.join(leaked))"
    )
    result = subprocess.run(
        [sys.executable, "-c", check],
        capture_output=True,
        text=True,
        check=True,
    )
    leaked = result.stdout.strip()
    assert not leaked, (
        f"esphome.components.{component} imports integration packages at "
        f"top level: {leaked}. Keep the shared schema fragments in "
        "esphome.core.entity_helpers and import the integration inside "
        "to_code instead."
    )


def _target_platforms() -> list[str]:
    """Every target platform component, found from source."""
    components = Path(__file__).parents[2] / "esphome" / "components"
    return sorted(
        init.parent.name
        for init in components.glob("*/__init__.py")
        if "IS_TARGET_PLATFORM = True" in init.read_text(encoding="utf-8")
    )


def test_target_platform_discovery_finds_esp32() -> None:
    """A discovery that silently finds nothing would skip every check below."""
    assert "esp32" in _target_platforms()


@pytest.mark.parametrize("platform", _target_platforms())
def test_target_platform_does_not_import_upload_code(platform: str) -> None:
    """A target platform must not drag in the upload, logs or CLI code.

    Each config and compile run imports the platform module; constants it
    shares with the upload code live in ``esphome.const`` or a small module
    of their own, so the upload chain only loads for an upload.
    """
    check = (
        f"import sys; import esphome.components.{platform}; "
        f"watched = {PLATFORM_HEAVY_MODULES!r}; "
        "leaked = [m for m in sys.modules "
        "if m.startswith(tuple(w + '.' for w in watched)) or m in watched]; "
        "print(','.join(sorted(leaked)))"
    )
    result = subprocess.run(
        [sys.executable, "-c", check],
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr
    leaked = result.stdout.strip()
    assert not leaked, (
        f"esphome.components.{platform} imports upload or CLI modules at top "
        f"level: {leaked}. Move the shared constants out of them, or import "
        "them inside the function that needs them."
    )


def test_stacktrace_does_not_import_heavy_modules() -> None:
    """``esphome.stacktrace`` guards its own docstring's contract.

    Both log paths construct a LogLineProcessor before streaming
    starts; importing the module must not pull in aioesphomeapi or
    any platform package.
    """
    leaked = _leaked_heavy_modules("esphome.stacktrace", extra=API_HEAVY_MODULES)
    assert not leaked, (
        f"esphome.stacktrace imports heavy modules at top level: {leaked}. "
        "The logs fast path skips validation; importing the validation "
        "stack anyway defeats the validated-config cache."
    )


def test_espidf_toolchain_does_not_import_heavy_modules() -> None:
    """The esp-idf upload path must not pull the esp32 package back in.

    upload_using_esptool reaches espidf.toolchain for esp-idf builds;
    its keys and the variant mapping live in esphome.const and
    esphome.espidf precisely so this import stays light.
    """
    leaked = _leaked_heavy_modules("esphome.espidf.toolchain")
    assert not leaked, (
        f"esphome.espidf.toolchain imports heavy modules: {leaked}. "
        "The upload fast path skips validation; importing the validation "
        "stack anyway defeats the validated-config cache."
    )


def test_has_mqtt_ip_lookup_does_not_import_mqtt() -> None:
    """``has_mqtt_ip_lookup`` runs on the upload/logs fast path for mqtt
    configs; reading ``CONF_DISCOVER_IP`` must not drag in the mqtt
    component and, with it, the validation stack.

    Runs in a subprocess because this session's other tests import the
    mqtt component; the fast path itself must not.
    """
    check = (
        "import sys; from esphome.__main__ import has_mqtt_ip_lookup; "
        "from esphome.core import CORE; from esphome.const import CONF_MQTT; "
        "CORE.config = {CONF_MQTT: {}}; "
        "assert has_mqtt_ip_lookup() is True, 'mqtt IP lookup default broke'; "
        f"leaked = [m for m in {HEAVY_MODULES!r} if m in sys.modules]; "
        "leaked += [m for m in sys.modules if m.startswith('esphome.components.')]; "
        "print(','.join(leaked))"
    )
    # check=False keeps the child's stderr (its assertion message or an
    # import traceback) visible on failure.
    result = subprocess.run(
        [sys.executable, "-c", check],
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr
    leaked = result.stdout.strip()
    assert not leaked, (
        f"has_mqtt_ip_lookup pulls in heavy modules: {leaked}. "
        "The upload/logs fast path skips validation; importing the "
        "validation stack anyway defeats the validated-config cache."
    )


def test_yaml_util_does_not_import_heavy_modules() -> None:
    """``esphome.yaml_util`` parses the validated-config cache on the
    upload/logs fast path; importing it must not pull in voluptuous.
    """
    leaked = _leaked_heavy_modules("esphome.yaml_util")
    assert not leaked, (
        f"esphome.yaml_util imports heavy modules at top level: {leaked}. "
        "The upload/logs fast path skips validation; importing the "
        "validation stack anyway defeats the validated-config cache."
    )


def test_factory_signing_check_does_not_import_heavy_modules(
    fixture_path: Path,
    probe_env: dict[str, str],
) -> None:
    """``upload --factory`` checks how the config signs OTA images; that read
    must not load the esp32 component package or the validation stack.
    """
    leaked = _leaked_from_fixture(
        fixture_path, probe_env, "factory_signing_check_fast_path.py"
    )
    assert not leaked, (
        f"the --factory signing check pulls in heavy modules: {leaked}. "
        "Keep the signing options and their reader in esphome.signed_ota."
    )


def test_esp32_component_does_not_import_upload_modules() -> None:
    """Every ESP32 config loads the esp32 package; it shares only the signing
    option names with the upload, never the OTA upload code or image checks.
    """
    check = (
        "import sys; import esphome.components.esp32; "
        f"print(','.join(m for m in {UPLOAD_HEAVY_MODULES!r} if m in sys.modules))"
    )
    result = subprocess.run(
        [sys.executable, "-c", check], capture_output=True, text=True, check=True
    )
    leaked = result.stdout.strip()
    assert not leaked, (
        f"importing the esp32 component pulls in upload modules: {leaked}. "
        "Import the signing option names from esphome.signed_ota."
    )


def test_upload_command_path_does_not_import_heavy_modules(
    fixture_path: Path,
    probe_env: dict[str, str],
) -> None:
    """The single-config dispatch path checks the bundle suffix on every
    run; reading it from esphome.const must not drag in esphome.bundle
    and its tarfile chain.
    """
    leaked = _leaked_from_fixture(
        fixture_path,
        probe_env,
        "upload_command_fast_path.py",
        extra=BUNDLE_HEAVY_MODULES + CACHE_HIT_HEAVY_MODULES + STDLIB_FAST_PATH_MODULES,
    )
    assert not leaked, (
        f"the upload dispatch path pulls in heavy modules: {leaked}. "
        "An ordinary run only needs the bundle suffix constant, and the "
        "JSON cache parse must not resolve voluptuous or pyyaml; keep the "
        "esphome.bundle import inside the branch that extracts one, the "
        "yaml_util imports inside the read_config fallback, and the "
        "deferred stdlib imports inside the write/spawn/serial helpers."
    )
