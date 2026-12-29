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

VIEW_PARAM = re.compile(r"const (?:esphome::)?StringRef & body")
# A user lambda takes the view by const reference, so assigning to body fails to compile
LAMBDA_VIEW_PARAM = re.compile(
    r"\[\]\([^)]*const (?:esphome::)?StringRef & body\) -> void"
)
COPY_PARAM = "std::string & body"
COPY_TYPES = "std::shared_ptr<http_request::HttpContainer>, std::string &"


def _params(main_cpp: str, name: str) -> str:
    match = re.search(rf"static void {name}\(([^)]*)\)", main_cpp)
    assert match is not None, f"missing static function {name}"
    return match[1]


def test_capture_response_callbacks(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("capture_response_callbacks.yaml"))

    # Synchronous: the lambda runs on a view into the receive buffer, no Automation copies it
    (sync_body,) = re.findall(r"->set_on_response_with_body\((\w+)\);", main_cpp)
    assert VIEW_PARAM.search(_params(main_cpp, sync_body))
    sync_function_body = static_function_body(main_cpp, sync_body)
    assert "Automation<" not in sync_function_body
    assert "->trigger(" not in sync_function_body
    assert LAMBDA_VIEW_PARAM.search(sync_function_body)

    # Deferring: the body arrives as a std::string made after the receive buffer is freed, and the
    # Automation keeps the only other copy
    deferred_body, nested_async_body = re.findall(
        r"->set_on_response_with_body_copy\((\w+)\);", main_cpp
    )
    for name in (deferred_body, nested_async_body):
        assert COPY_PARAM in _params(main_cpp, name), name

    delayed_automation(main_cpp, deferred_body, "response, body", COPY_TYPES)

    match = re.fullmatch(
        r"\n  ::(\w+)->trigger\(response, body\);",
        function_body(main_cpp, nested_async_body),
    )
    assert match is not None, nested_async_body
    assert constructed(main_cpp, match[1]) == f"Automation<{COPY_TYPES}>()"
