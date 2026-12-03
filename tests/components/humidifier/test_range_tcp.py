"""Run after `esphome compile tests/components/humidifier/range.host.yaml`."""

import asyncio
from pathlib import Path
import socket
import subprocess
import time

from aioesphomeapi import APIClient
from aioesphomeapi.model import HumidifierInfo

BINARY = (
    Path(__file__).parent
    / ".esphome/build/humidifier-range-test/.pioenvs/humidifier-range-test/program"
)


async def exercise():
    client = APIClient("127.0.0.1", 16054)
    await client.connect(login=True)
    try:
        entities, _ = await client.list_entities_services()
        info = next(x for x in entities if isinstance(x, HumidifierInfo))
        assert (info.min_humidity, info.max_humidity, info.humidity_step) == (30, 70, 5)
        states = asyncio.Queue()
        client.subscribe_states(states.put_nowait)
        await asyncio.wait_for(states.get(), 5)
        client.humidifier_command(info.key, target_humidity=35)
        assert (await asyncio.wait_for(states.get(), 5)).target_humidity == 35
        for value in (29, 71, 33, 32.5, float("nan"), float("inf")):
            client.humidifier_command(info.key, on=True, target_humidity=value)
        client.humidifier_command(info.key, mode="Turbo")
        state = await asyncio.wait_for(states.get(), 5)
        assert not state.on and state.target_humidity == 35 and state.mode == "Turbo", (
            state
        )
        print("PASS: TCP configured metadata, valid and atomic invalid commands")
    finally:
        await client.disconnect()


def main():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 16054))
    process = subprocess.Popen(
        [str(BINARY)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    try:
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError(f"Host exited: {process.returncode}")
            try:
                with socket.create_connection(("127.0.0.1", 16054), timeout=0.1):
                    break
            except OSError:
                time.sleep(0.1)
        else:
            raise TimeoutError("Host API did not start")
        asyncio.run(exercise())
    finally:
        process.terminate()
        process.wait(timeout=5)


if __name__ == "__main__":
    main()
