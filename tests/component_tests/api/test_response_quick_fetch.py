"""Tests for when the api component fetches its clients' ACKs from the Thread parent."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.core import CORE
from esphome.cpp_helpers import get_slot_count


@pytest.mark.parametrize(
    ("fast_select", "core_locking", "enabled"),
    [
        pytest.param(True, True, True, id="ack_visible"),
        pytest.param(False, True, False, id="no_fast_select"),
        pytest.param(True, False, False, id="no_core_locking"),
    ],
)
def test_response_quick_fetch_only_where_the_ack_is_visible(
    generate_main: Callable[[str | Path], str],
    component_config_path: Callable[[str], Path],
    monkeypatch: pytest.MonkeyPatch,
    fast_select: bool,
    core_locking: bool,
    enabled: bool,
) -> None:
    """The slot is reserved only together with the define, so none is left unused."""
    monkeypatch.setattr(
        "esphome.components.socket.fast_select_enabled", lambda: fast_select
    )
    monkeypatch.setattr(
        "esphome.components.api.lwip_tcpip_core_locking_enabled", lambda: core_locking
    )

    generate_main(component_config_path("response_quick_fetch.yaml"))

    defines = {define.name for define in CORE.defines}
    assert ("USE_API_RESPONSE_QUICK_FETCH" in defines) is enabled
    assert get_slot_count("ESPHOME_OPENTHREAD_RESPONSE_QUICK_FETCH_COUNT") == int(
        enabled
    )
