"""Integration test for the camera API flow using a mock camera platform."""

from __future__ import annotations

import asyncio
from contextlib import AsyncExitStack
import re

from aioesphomeapi import APIClient, CameraInfo, CameraState, EntityState, api_pb2
import pytest

from .log_utils import LineWaiter
from .raw_api_client import (
    MESSAGE_TYPE_OF,
    RECV_BUFFER_SIZE,
    SNDBUF_PIN_LOG,
    RawApiClient,
    pin_server_sndbuf,
)
from .state_utils import require_entity
from .types import APIClientConnectedFactory, RunCompiledFunction
from .wait_utils import wait_or_fail

# Must match image_size in fixtures/camera_mock.yaml
IMAGE_SIZE = 4096
STREAM_FRAMES = 3

# Must match image_size and chunk_delay in fixtures/camera_send_budget.yaml
SLOW_IMAGE_SIZE = 65536
CHUNK_DELAY_MS = 1
# CAMERA_SEND_BUDGET_MS in esphome/components/api/api_server.h
SEND_BUDGET_MS = 10
# Must match the loop interval set in fixtures/camera_send_budget.yaml
LOOP_INTERVAL_MS = 250
MOST_CHUNKS_LOG = re.compile(r"Most chunks sent in one loop pass: (\d+)")
LONGEST_SEND_LOG = re.compile(r"Longest image send: (\d+) ms")

# Must match image_size in fixtures/camera_send_blocked_socket.yaml
BLOCKED_IMAGE_SIZE = 1048576
BLOCKED_LOG = re.compile(r"Image sending blocked with (\d+) bytes left")
REST_SENT_LOG = re.compile(r"Rest of a blocked image: (\d+) chunks in (\d+) ms")
CAMERA_IMAGE_RESPONSE = MESSAGE_TYPE_OF[api_pb2.CameraImageResponse]


def _verify_frame(data: bytes, size: int = IMAGE_SIZE) -> int:
    """Verify the deterministic frame pattern and return the frame counter."""
    assert len(data) == size, f"expected {size} bytes, got {len(data)}"
    counter = data[0]
    assert data == bytes((counter + i) & 0xFF for i in range(size)), (
        "frame pattern mismatch"
    )
    return counter


@pytest.mark.asyncio
async def test_camera_mock(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
) -> None:
    """Single-image and stream requests deliver reassembled deterministic frames."""
    async with run_compiled(yaml_config), api_client_connected() as client:
        entities, _ = await client.list_entities_services()
        camera = require_entity(entities, "mock_camera", CameraInfo)

        loop = asyncio.get_running_loop()
        images: list[bytes] = []
        single_image: asyncio.Future[None] = loop.create_future()
        stream_done: asyncio.Future[None] = loop.create_future()

        def on_state(state: EntityState) -> None:
            if not (isinstance(state, CameraState) and state.key == camera.key):
                return
            images.append(bytes(state.data))
            if not single_image.done():
                single_image.set_result(None)
            elif len(images) >= STREAM_FRAMES and not stream_done.done():
                stream_done.set_result(None)

        client.subscribe_states(on_state)

        # Single image request: one complete frame arrives, reassembled
        # from multiple chunks (4096 > 1390 byte packets)
        client.request_single_image()
        await asyncio.wait_for(single_image, timeout=10)
        first_counter = _verify_frame(images[0])

        # Stream request: multiple consecutive frames arrive
        images.clear()
        client.request_image_stream()
        await asyncio.wait_for(stream_done, timeout=10)

        # Frames are distinct, ordered, and fresh per the mock's counter.
        # Not exactly consecutive: the API drops frames by design while the
        # previous image is still being sent, so allow small gaps.
        counters = [_verify_frame(img) for img in images[:STREAM_FRAMES]]
        for prev, cur in zip(counters, counters[1:], strict=False):
            assert cur != prev, f"duplicate frames: {counters}"
            assert ((cur - prev) & 0xFF) < 16, f"frames out of order: {counters}"
        assert counters[0] != first_counter, "stream should produce new frames"


@pytest.mark.shared_yaml("camera_send_budget")
@pytest.mark.parametrize("client_count", [1, 3])
@pytest.mark.asyncio
async def test_camera_send_budget(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    api_client_connected: APIClientConnectedFactory,
    client_count: int,
) -> None:
    """One loop pass sends images for about the budget, and every client gets its images.

    An image takes 48 ms per client here. The mock camera delivers a new one every
    50 ms, also while clients still send the last one, so a client that always went
    first would use the whole budget and keep the others waiting.
    """
    most_chunks = 0
    longest_send_ms = 0

    def on_log_line(line: str) -> None:
        nonlocal most_chunks, longest_send_ms
        if match := MOST_CHUNKS_LOG.search(line):
            most_chunks = int(match[1])
        elif match := LONGEST_SEND_LOG.search(line):
            longest_send_ms = int(match[1])

    async with AsyncExitStack() as stack:
        await stack.enter_async_context(
            run_compiled(yaml_config, line_callback=on_log_line)
        )
        clients: list[APIClient] = [
            await stack.enter_async_context(api_client_connected())
            for _ in range(client_count)
        ]

        images: list[list[bytes]] = [[] for _ in clients]
        # How many images each client had when the last one reached STREAM_FRAMES
        counts_when_done: asyncio.Future[list[int]] = (
            asyncio.get_running_loop().create_future()
        )

        def subscribe(client: APIClient, received: list[bytes]) -> None:
            def on_state(state: EntityState) -> None:
                if not isinstance(state, CameraState):
                    return
                received.append(bytes(state.data))
                counts = [len(client_images) for client_images in images]
                if min(counts) >= STREAM_FRAMES and not counts_when_done.done():
                    counts_when_done.set_result(counts)

            client.subscribe_states(on_state)

        for client, received in zip(clients, images, strict=True):
            subscribe(client, received)
            # The answer comes after the subscription was handled, so every
            # client is subscribed before the first image
            await client.device_info()

        clients[0].request_image_stream()
        counts = await wait_or_fail(
            counts_when_done,
            15,
            "not every client got its images",
            images_per_client=lambda: [len(client_images) for client_images in images],
        )

    for received in images:
        for image in received:
            _verify_frame(image, SLOW_IMAGE_SIZE)

    # No client is served far more often than the others. Up to 2 apart is fine:
    # a client can fall one pass behind and take a different image from then on
    assert max(counts) - min(counts) <= 2, f"images per client: {counts}"

    # A chunk takes at least CHUNK_DELAY_MS, the clients take turns, and millis()
    # can be 1 ms behind, so a pass ends at most client_count + 1 chunks late
    budget_chunks = SEND_BUDGET_MS // CHUNK_DELAY_MS
    assert most_chunks <= budget_chunks + client_count + 1, (
        f"{most_chunks} chunks ({most_chunks * CHUNK_DELAY_MS} ms) in one loop pass"
    )
    # The limit is not far below the budget either
    assert most_chunks >= budget_chunks // 2, (
        f"only {most_chunks} chunks in the fullest loop pass"
    )

    # When the budget stops the sending, the next pass follows at once. An image
    # needs at least five passes here, so one that waited for the loop interval
    # after each pass would take over four intervals
    assert 0 < longest_send_ms < 2 * LOOP_INTERVAL_MS, (
        f"an image took {longest_send_ms} ms to send"
    )


@pytest.mark.asyncio
async def test_camera_send_blocked_socket(
    yaml_config: str,
    run_compiled: RunCompiledFunction,
    unused_tcp_port: int,
) -> None:
    """Once a full socket has room again, the rest of the image goes out without waiting for the loop interval.

    A pass that sends nothing, as every socket is full, lets the loop slow down. A pass that ends on the
    budget must speed it up again, or the rest of the image goes out one budget per loop interval.
    """
    waiter = LineWaiter()
    async with run_compiled(
        pin_server_sndbuf(yaml_config), line_callback=waiter.callback
    ):
        await waiter.wait_for(SNDBUF_PIN_LOG, timeout=10)
        async with RawApiClient(
            unused_tcp_port, recv_buffer_size=RECV_BUFFER_SIZE
        ) as client:
            await client.connect(client_info="camera-blocked-client")
            await client.send_message(api_pb2.SubscribeStatesRequest())
            blocked = waiter.expect(BLOCKED_LOG)
            rest_sent = waiter.expect(REST_SENT_LOG)

            # The client does not read until the image has filled its socket
            await client.send_message(api_pb2.CameraImageRequest(single=True))
            await waiter.wait(blocked, 10, "the image never filled the socket")

            async def read_image() -> bytes:
                data = bytearray()
                while True:
                    msg = api_pb2.CameraImageResponse.FromString(
                        await client.read_frame(CAMERA_IMAGE_RESPONSE)
                    )
                    data += msg.data
                    if msg.done:
                        return bytes(data)

            image = await wait_or_fail(read_image(), 60, "the image was not completed")
            match = await waiter.wait(rest_sent, 5)

    _verify_frame(image, BLOCKED_IMAGE_SIZE)
    chunks, rest_ms = int(match[1]), int(match[2])
    budget_chunks = SEND_BUDGET_MS // CHUNK_DELAY_MS
    passes = chunks // budget_chunks
    assert passes >= 8, f"only {chunks} chunks were left once the socket had room"
    # One pass per loop interval would take (passes - 1) intervals
    assert rest_ms < passes * LOOP_INTERVAL_MS / 4, (
        f"the last {chunks} chunks took {rest_ms} ms"
    )
