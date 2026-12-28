"""Generated callback signature for capture_response response bodies."""

from collections.abc import Callable
from pathlib import Path
import re

from tests.component_tests.helpers import (
    constructed,
    delayed_automation,
    function_body,
    static_function_body,
)

BODY_PARAM = re.compile(r"const std::remove_cvref_t<(?:esphome::)?StringRef> & body")
OWNING_TYPES = "std::shared_ptr<http_request::HttpContainer>, std::string"


def _params(main_cpp: str, name: str) -> str:
    match = re.search(rf"static void {name}\(([^)]*)\)", main_cpp)
    assert match is not None, f"missing static function {name}"
    return match[1]


def test_capture_response_callbacks_use_string_ref(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("capture_response_callbacks.yaml"))
    functions = re.findall(r"->set_on_response_with_body\((\w+)\);", main_cpp)
    assert len(functions) == 3
    sync_body, deferred_body, nested_async_body = functions

    for name in functions:
        assert BODY_PARAM.search(_params(main_cpp, name)), name

    # Synchronous: the lambda runs on the StringRef, no Automation copies it
    sync_function_body = static_function_body(main_cpp, sync_body)
    assert "Automation<" not in sync_function_body
    assert "->trigger(" not in sync_function_body

    # Deferring: the Automation keeps a std::string copy of the body
    delayed_automation(main_cpp, deferred_body, "response, body", OWNING_TYPES)

    match = re.fullmatch(
        r"\n  ::(\w+)->trigger\(response, body\);",
        function_body(main_cpp, nested_async_body),
    )
    assert match is not None, nested_async_body
    assert constructed(main_cpp, match[1]) == f"Automation<{OWNING_TYPES}>()"
