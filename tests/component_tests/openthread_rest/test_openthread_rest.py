"""Tests for the OpenThread REST API component."""

from collections.abc import Callable
from pathlib import Path

import pytest

from esphome.components import web_server_base
from esphome.config import read_config
from esphome.core import CORE

CONFIG_DIR = Path(__file__).parent / "config"


def test_registers_on_the_shared_web_server(
    generate_main: Callable[[str | Path], str],
) -> None:
    cpp_main = generate_main(CONFIG_DIR / "border_router.yaml")

    assert "new(openthread_rest_openthreadrest_id" in cpp_main.replace(" ", "")
    assert "global_web_server_base" in cpp_main
    assert web_server_base.get_httpd_client_count() == 1


def test_requires_a_border_router(capsys: pytest.CaptureFixture[str]) -> None:
    CORE.config_path = CONFIG_DIR / "no_border_router.yaml"

    assert read_config({}) is None
    assert "requires 'border_router:'" in capsys.readouterr().out
