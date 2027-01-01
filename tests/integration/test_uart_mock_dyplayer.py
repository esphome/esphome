"""DY player play state polling, finished playback trigger and command frames (mock UART).

The fixture models the module: it answers the play state query and never sends on its own.
"""

from __future__ import annotations

from aioesphomeapi import ButtonInfo
import pytest

from .log_utils import LineWaiter
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction

FINISHED = "Playback finished event"


@pytest.mark.asyncio
async def test_uart_mock_dyplayer(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Test that the play state follows the module and commands are framed as the manual says."""
    waiter = LineWaiter()

    async with (
        run_compiled(yaml_config, line_callback=waiter.callback),
        api_client_connected() as client,
    ):
        entities, _ = await client.list_entities_services()

        def press(name: str) -> None:
            client.button_command(require_entity(entities, name, ButtonInfo).key)

        async def is_playing() -> bool:
            line = waiter.expect("is_playing=")
            press("report")
            return "is_playing=1" in await waiter.wait(line)

        async def answered_queries(count: int = 2) -> None:
            """Wait until the module has answered that many further queries."""
            for _ in range(count):
                await waiter.wait(waiter.expect("Query answered"))

        assert not await is_playing()

        # A path that is too long is not sent, so the state stays as it is
        refused = waiter.expect("Path is too long")
        press("play_long_path")
        await waiter.wait(refused)
        assert not await is_playing()

        # A play command counts as playing at once: the module is silent, so no answer can have set the state
        press("module_mute")
        command = waiter.expect("Command AA 07 02 00 01 B4")
        press("play")
        await waiter.wait(command)
        assert await is_playing()
        press("module_unmute")

        # The module stops by itself at the end of the file
        finished = waiter.expect(FINISHED)
        press("module_finish")
        await waiter.wait(finished)
        assert not await is_playing()

        # Stopping by command is not a finished playback
        command = waiter.expect("Command AA 07 02 00 01 B4")
        press("play")
        await waiter.wait(command)
        command = waiter.expect("Command AA 04 00 AE")
        press("stop")
        await waiter.wait(command)
        await answered_queries()
        assert waiter.count(FINISHED) == 1
        assert not await is_playing()

        # Playback started at the module is picked up by the query
        playing = waiter.expect("Play state: playing")
        press("module_play")
        await waiter.wait(playing)
        assert await is_playing()

        # The path goes out in the module's notation, after the device byte
        command = waiter.expect(
            "Command AA 08 12 01 2F 4D 55 53 49 43 2A 2F 30 30 30 30 31 2A 4D 50 33 B9"
        )
        press("play_path")
        await waiter.wait(command)
        command = waiter.expect("Command AA 16 03 02 01 02 C8")
        press("interlude_file")
        await waiter.wait(command)

        # Ending an interlude that is not running stops playback, which the next answer shows: not a finished
        # playback
        command = waiter.expect("Command AA 07 02 00 01 B4")
        press("play")
        await waiter.wait(command)
        stopped = waiter.expect("Play state: stopped")
        command = waiter.expect("Command AA 10 00 BA")
        press("stop_interlude")
        await waiter.wait(command)
        await waiter.wait(stopped)
        assert waiter.count(FINISHED) == 1

        # Switching the device stops playback at once, without an answer, and is not a finished playback either
        command = waiter.expect("Command AA 07 02 00 01 B4")
        press("play")
        await waiter.wait(command)
        press("module_mute")
        command = waiter.expect("Command AA 0B 01 01 B7")
        press("set_device")
        await waiter.wait(command)
        assert not await is_playing()
        press("module_unmute")
        await answered_queries()
        assert waiter.count(FINISHED) == 1

        # Selecting a file stops playback at once as well
        playing = waiter.expect("Play state: playing")
        press("module_play")
        await waiter.wait(playing)
        press("module_mute")
        command = waiter.expect("Command AA 1F 02 00 03 CE")
        press("select")
        await waiter.wait(command)
        assert not await is_playing()
        press("module_unmute")
        await answered_queries()
        assert waiter.count(FINISHED) == 1

        # A play command after one of them is a playback of its own: its end is a finished playback. The module
        # is silent in between, so the answer to the earlier command cannot be the one that is skipped.
        for button, frame in (
            ("stop_interlude", "Command AA 10 00 BA"),
            ("set_device", "Command AA 0B 01 01 B7"),
            ("select", "Command AA 1F 02 00 03 CE"),
        ):
            before = waiter.count(FINISHED)
            press("module_mute")
            command = waiter.expect(frame)
            press(button)
            await waiter.wait(command)
            command = waiter.expect("Command AA 07 02 00 01 B4")
            press("play")
            await waiter.wait(command)
            finished = waiter.expect(FINISHED)
            press("module_finish")
            press("module_unmute")
            await waiter.wait(finished)
            assert waiter.count(FINISHED) == before + 1
        finished_count = waiter.count(FINISHED)
        playing = waiter.expect("Play state: playing")
        press("module_play")
        await waiter.wait(playing)

        # A lambda can leave the schema range; the volume is limited to 0 to 30
        command = waiter.expect("Command AA 13 01 1E DC")
        press("volume_200")
        await waiter.wait(command)
        command = waiter.expect("Command AA 13 01 00 BE")
        press("volume_negative")
        await waiter.wait(command)

        # Paused playback that ends is not a finished playback
        command = waiter.expect("Command AA 03 00 AD")
        press("pause")
        await waiter.wait(command)
        assert not await is_playing()
        stopped = waiter.expect("Play state: stopped")
        press("module_finish")
        await waiter.wait(stopped)
        assert waiter.count(FINISHED) == finished_count

        # An answer to a query from before a play command reports the old state and is dropped
        held = waiter.expect("Answer held")
        press("module_hold")
        await waiter.wait(held)
        command = waiter.expect("Command AA 07 02 00 01 B4")
        press("play")
        await waiter.wait(command)
        press("module_release")
        await answered_queries()
        assert waiter.count(FINISHED) == finished_count
        assert await is_playing()

        # A volume command leaves the play state alone: the answer to a query from before it is used. It is the
        # held answer that reports the end of the playback, before the module answers another query.
        held = waiter.expect("Answer held")
        press("module_finish_held")
        await waiter.wait(held)
        command = waiter.expect("Command AA 13 01 1E DC")
        press("volume_200")
        await waiter.wait(command)
        finished = waiter.expect(FINISHED)
        answered = waiter.expect("Query answered")
        press("module_release")
        await waiter.wait(finished)
        assert not answered.done()
        finished_count += 1
        assert waiter.count(FINISHED) == finished_count
        playing = waiter.expect("Play state: playing")
        press("module_play")
        await waiter.wait(playing)

        # A broken answer is no answer: the query times out, the next one clears the warning
        for button, log in (
            ("module_bad_checksum", "Invalid response checksum"),
            ("module_bad_length", "No response to play state query"),
        ):
            seen = waiter.expect(log)
            warning = waiter.expect("No response to play state query")
            cleared = waiter.expect("cleared Warning flag")
            press(button)
            await waiter.wait(seen)
            await waiter.wait(warning)
            await waiter.wait(cleared)
        assert await is_playing()

        # A module that does not answer raises the warning, an answer clears it
        warning = waiter.expect("No response to play state query")
        press("module_mute")
        await waiter.wait(warning)
        cleared = waiter.expect("cleared Warning flag")
        press("module_unmute")
        await waiter.wait(cleared)

        # The wait for an answer ends by itself: the warning comes although no further update follows
        warning = waiter.expect("No response to play state query")
        press("query_then_stop_polling")
        await waiter.wait(warning)
        cleared = waiter.expect("cleared Warning flag")
        press("module_unmute")
        press("start_polling")
        await waiter.wait(cleared)

        assert not [
            line for line in waiter.lines if "[module" in line and "[E]" in line
        ]
