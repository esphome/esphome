from pathlib import Path
from typing import Any

from esphome.loader import ComponentManifest, FileResource, _replace_component_manifest
from esphome.types import ConfigType


class ComponentManifestOverride:
    """Mutable wrapper around ComponentManifest for test-specific attribute overrides.

    When ``tests/components/<name>/__init__.py`` defines::

        def override_manifest(manifest: ComponentManifestOverride) -> None:
            ...

    the function receives an instance of this class wrapping the real component
    manifest.  Any attribute assignment stores an override; reads fall back to
    the underlying ``ComponentManifest`` when no override has been set.

    Example::

        def override_manifest(manifest: ComponentManifestOverride) -> None:
            async def to_code_testing(config):
                pass  # lightweight no-op stub for C++ unit tests

            manifest.to_code = to_code_testing
            manifest.dependencies = manifest.dependencies + ["extra_dep_for_tests"]
    """

    def __init__(self, wrapped: "ComponentManifest") -> None:
        object.__setattr__(self, "_wrapped", wrapped)
        object.__setattr__(self, "_overrides", {})
        object.__setattr__(self, "_extra_resources", [])

    def __getattr__(self, name: str) -> Any:
        overrides: dict[str, Any] = object.__getattribute__(self, "_overrides")
        if name in overrides:
            return overrides[name]
        wrapped: ComponentManifest = object.__getattribute__(self, "_wrapped")
        if name == "resources":
            # Read lazily so FILTER_SOURCE_FILES sees the defines to_code added
            return wrapped.resources + object.__getattribute__(self, "_extra_resources")
        return getattr(wrapped, name)

    def __setattr__(self, name: str, value: Any) -> None:
        overrides: dict[str, Any] = object.__getattribute__(self, "_overrides")
        overrides[name] = value

    def enable_codegen(self) -> None:
        """Remove the to_code suppression, re-enabling code generation for this component.

        Call this from ``override_manifest`` when the component needs its real (or a
        custom stub) ``to_code`` to run during C++ unit test builds.
        """
        overrides: dict[str, Any] = object.__getattribute__(self, "_overrides")
        # Keep a custom to_code another override of the same manifest installed
        if overrides.get("to_code") is None:
            overrides.pop("to_code", None)

    def add_resources(self, *resources: FileResource) -> None:
        """Copy extra source files into the build next to the component's own."""
        object.__getattribute__(self, "_extra_resources").extend(resources)

    def restore(self) -> None:
        """Clear all overrides and added resources, reverting to the wrapped manifest's values."""
        object.__getattribute__(self, "_overrides").clear()
        object.__getattribute__(self, "_extra_resources").clear()


def set_testing_manifest(domain: str, manifest: ComponentManifestOverride) -> None:
    """Install a testing manifest override into the component cache.

    Called from the C++ unit test infrastructure when a component's test
    directory provides an ``override_manifest`` function.
    """
    _replace_component_manifest(domain, manifest)


def add_defines_to_code(
    manifest: ComponentManifestOverride, *defines: str, **valued_defines: Any
) -> None:
    """Keep the component's real ``to_code`` and add the given defines after it.

    For host test and benchmark builds of code that is gated on a platform
    define, such as loops that only exist on boards with PSRAM. Keyword
    arguments add defines with a value.
    """
    from esphome import codegen as cg

    manifest.enable_codegen()
    original_to_code = manifest.to_code

    async def to_code(config: ConfigType) -> None:
        await original_to_code(config)
        for define in defines:
            cg.add_define(define)
        for name, value in valued_defines.items():
            cg.add_define(name, value)

    if hasattr(original_to_code, "priority"):
        to_code.priority = original_to_code.priority
    manifest.to_code = to_code


def add_define_with_own_sources(
    manifest: ComponentManifestOverride, tests_dir: Path, define: str
) -> None:
    """Add ``define`` after the component's ``to_code`` (if any) when ``tests_dir``'s sources are
    compiled: in the component's own C++ tests or benchmarks, not when it is only a dependency.

    For a test source that stands in for a function code generation writes, such as the
    function of a ``cg.EntityDispatch``, whose header declaration is under ``define``. Call it
    after ``manifest.enable_codegen()``: it wraps the ``to_code`` in place at the call.
    """
    from esphome import codegen as cg
    from esphome.const import CONF_ESPHOME, CONF_INCLUDES
    from esphome.core import CORE

    original_to_code = manifest.to_code

    async def to_code(config: ConfigType) -> None:
        if original_to_code is not None:
            await original_to_code(config)
        if any(Path(p) == tests_dir for p in CORE.config[CONF_ESPHOME][CONF_INCLUDES]):
            cg.add_define(define)

    if hasattr(original_to_code, "priority"):
        to_code.priority = original_to_code.priority
    manifest.to_code = to_code


def get_define_value(name: str) -> str | None:
    """Rendered value of a CORE define, or None when absent.

    Values are codegen expressions (IntLiteral); they are compared rendered.
    A value-less define (e.g. USE_BK72XX_BLE) is present but renders as the
    string "None", while an absent define returns the None object — easy to
    conflate in assertions, so use this helper for valued defines only.
    """
    from esphome.core import CORE

    for define in CORE.defines:
        if define.name == name:
            return str(define.value)
    return None
