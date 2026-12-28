"""sim800l passes on USSD replies of one or several lines and survives one without text.

A model of the module answers *102# with "+CUSD: 2", which has no text and must not crash
the parser or fire the trigger, and *104# with a text over the size limit, which is dropped
with a warning. The reply to *105# is cut off, so it is dropped with a warning once the
modem times out. It then answers *100# with a one-line reply and *101# with a reply whose
text continues on the next line, as nju mobile (Orange PL) does. The text for *103# has an
empty line and an "OK" line, which must be kept.
"""

from __future__ import annotations

import re

import pytest

from .log_utils import LineWaiter
from .types import RunCompiledFunction

ANSI_PATTERN = re.compile(r"\x1b\[[0-9;]*m")
EVENT = re.compile(r"\]: (on_ussd_received .*)$")

EXPECTED = [
    "on_ussd_received text=Balance 5.00, valid 30 days",
    "on_ussd_received text=Your plan.|1.Balance: 0.00, valid 25 days.",
    "on_ussd_received text=Menu||OK|1.Top up",
]


@pytest.mark.asyncio
async def test_uart_mock_sim800l_ussd(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
) -> None:
    """Each reply with a text reaches on_ussd_received once, with its whole text."""
    waiter = LineWaiter()
    async with run_compiled(yaml_config, line_callback=waiter.callback):
        await waiter.wait_count(
            "on_ussd_received text=", 3, 25, "USSD replies not received"
        )

    seen = [
        m.group(1)
        for line in waiter.lines
        if (m := EVENT.search(ANSI_PATTERN.sub("", line).rstrip()))
    ]
    assert seen == EXPECTED
    assert waiter.count("Check ussd code: '+CUSD: 2'") == 1
    assert waiter.count("USSD reply too long") == 1
    assert waiter.count("USSD reply incomplete") == 1
