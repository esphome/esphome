"""Exercise sensor invalidation with a real host and aioesphomeapi TCP client."""

import asyncio
import math
from pathlib import Path
import socket
import subprocess
import time

from aioesphomeapi import APIClient
from aioesphomeapi.model import HumidifierInfo, HumidifierState, SwitchInfo

BINARY = (
    Path(__file__).parent
    / ".esphome/build/humidifier-invalid-sensor-test/.pioenvs/humidifier-invalid-sensor-test/program"
)


async def next_humidity(queue, predicate):
    async with asyncio.timeout(5):
        while True:
            state = await queue.get()
            if isinstance(state, HumidifierState) and predicate(state):
                return state


async def connect():
    client = APIClient("127.0.0.1", 16055)
    await client.connect(login=True)
    entities, _ = await client.list_entities_services()
    humidity = next(e for e in entities if isinstance(e, HumidifierInfo))
    switch = next(e for e in entities if isinstance(e, SwitchInfo))
    queue = asyncio.Queue()
    client.subscribe_states(queue.put_nowait)
    return client, humidity, switch, queue


async def exercise():
    client, humidity, switch, queue = await connect()
    try:
        await next_humidity(queue, lambda s: math.isnan(s.current_humidity))
        client.switch_command(switch.key, True)
        await next_humidity(queue, lambda s: s.current_humidity == 40)
        client.humidifier_command(humidity.key, on=True)
        await next_humidity(queue, lambda s: s.active)
        client.switch_command(switch.key, False)
        await next_humidity(
            queue, lambda s: math.isnan(s.current_humidity) and not s.active
        )
    finally:
        await client.disconnect()
    client, humidity, switch, queue = await connect()
    try:
        await next_humidity(
            queue, lambda s: math.isnan(s.current_humidity) and not s.active
        )
        client.switch_command(switch.key, True)
        await next_humidity(queue, lambda s: s.current_humidity == 40 and s.active)
        print("PASS: valid → NaN → reconnect → recovery via real TCP client")
    finally:
        await client.disconnect()


def main():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 16055))
    process = subprocess.Popen(
        [str(BINARY)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
    )
    try:
        for _ in range(100):
            if process.poll() is not None:
                raise RuntimeError(f"Host exited: {process.returncode}")
            try:
                with socket.create_connection(("127.0.0.1", 16055), timeout=0.1):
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
