"""Stateless sensor filters are fused into one function, kept on the sensor when it is the whole chain."""

from collections.abc import Callable
import re

import pytest


def _added_filters(main_cpp: str, sensor: str) -> list[str]:
    """The class (with template arguments) of each filter added to ``sensor``, in order."""
    declared = {
        name: kind
        for kind, name in re.findall(
            r"static sensor::(\w+(?:<[^>]*>)?) \*const (\w+) =", main_cpp
        )
    }
    return [
        declared[name]
        for name in re.findall(rf"\b{sensor}->add_filter\((\w+)\);", main_cpp)
    ]


def test_filter_function_chains(generate_main: Callable[[str], str]) -> None:
    main_cpp = generate_main("tests/component_tests/sensor/test_filter_function.yaml")

    # A whole stateless chain is one function on the sensor, shared by identical chains
    (fn_a,) = re.findall(r"\bstateless_a->set_filter_function\((\w+)\);", main_cpp)
    (fn_b,) = re.findall(r"\bstateless_b->set_filter_function\((\w+)\);", main_cpp)
    assert fn_a == fn_b
    assert fn_a.endswith("__chain")
    assert "stateless_a->add_filter(" not in main_cpp
    # The fused function stops at the first filter that returns no value
    body = re.search(rf"{fn_a}\(float x\) \{{(.*?)\n\}}", main_cpp, re.DOTALL).group(1)
    assert "if (!r.has_value())" in body

    # A mixed chain keeps the stateful filter between its fused runs, in order
    kinds = _added_filters(main_cpp, "mixed")
    assert len(kinds) == 3
    assert re.fullmatch(r"ApplyFilter<\w+__chain>", kinds[0])
    assert kinds[1] == "DeltaFilter"
    assert re.fullmatch(r"ApplyFilter<\w+__fn>", kinds[2])
    assert "mixed->set_filter_function(" not in main_cpp

    assert _added_filters(main_cpp, "stateful_only") == ["DeltaFilter"]

    # A filter named by hand stays an object a lambda can reach, so it is not fused
    assert re.search(r"\bnamed->add_filter\(named_offset\);", main_cpp)
    assert len(_added_filters(main_cpp, "named")) == 2
    assert "named->set_filter_function(" not in main_cpp


@pytest.mark.parametrize(
    ("filters", "expected"),
    [
        (["offset: 2.0", "multiply: 1.5"], True),
        (["offset: 2.0", "delta: 0.5"], False),
        (["delta: 0.5"], False),
    ],
)
def test_filter_function_define(
    generate_defines: Callable[[str], set[str]], filters: list[str], expected: bool
) -> None:
    """The function path is compiled only when a sensor's whole chain is stateless."""
    defines = generate_defines(
        "sensor:\n  - platform: template\n    id: s\n    lambda: return 1.0;\n    filters:\n"
        + "".join(f"      - {f}\n" for f in filters)
    )
    assert ("USE_SENSOR_FILTER_FUNCTION" in defines) is expected
