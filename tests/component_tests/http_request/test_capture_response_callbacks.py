"""Generated callback signature for capture_response response bodies."""

from collections.abc import Callable
from pathlib import Path
import re

BODY_PARAM = re.compile(
    r"const std::remove_cvref_t<(?:esphome::)?StringRef> & body"
)


def _callback_functions(main_cpp: str) -> list[str]:
    functions = re.findall(
        r"->set_on_response_with_body\((\w+)\);",
        main_cpp,
    )
    assert len(functions) == 3
    return functions


def _static_function(main_cpp: str, name: str) -> str:
    match = re.search(
        rf"static void {name}\(([^)]*)\) \{{(.*?)\n\}}",
        main_cpp,
        re.DOTALL,
    )
    assert match is not None, f"missing static function {name}"
    return match[1], match[2]


def test_capture_response_callbacks_use_string_ref(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
) -> None:
    main_cpp = generate_main(component_config_path("capture_response_callbacks.yaml"))
    sync_body, deferred_body, nested_async_body = _callback_functions(main_cpp)

    for name in (sync_body, deferred_body, nested_async_body):
        params, _ = _static_function(main_cpp, name)
        assert BODY_PARAM.search(params), f"{name}({params})"

    owning_body_automation = re.compile(
        r"new\(\w+\) Automation<std::shared_ptr<http_request::HttpContainer>, std::string>\(\)"
    )
    assert len(owning_body_automation.findall(main_cpp)) == 2
    for name in (deferred_body, nested_async_body):
        _, body = _static_function(main_cpp, name)
        assert "->trigger(response, body);" in body, body

    _, sync_function_body = _static_function(main_cpp, sync_body)
    assert "Automation<" not in sync_function_body
    assert "->trigger(" not in sync_function_body
