"""Unit and WebSocket integration tests for the WannaBeVector relay."""

from __future__ import annotations

import asyncio
import json
from collections.abc import AsyncIterator
from contextlib import asynccontextmanager
from pathlib import Path
import sys
from typing import Any

import pytest
import websockets
from websockets.asyncio.server import serve

RELAY_DIR = Path(__file__).resolve().parents[1]
ROOT_DIR = RELAY_DIR.parent
if str(RELAY_DIR) not in sys.path:
    sys.path.insert(0, str(RELAY_DIR))

from server import (  # noqa: E402
    FRAME_JPEG,
    FRAME_PCM,
    LiveAudioChunk,
    LiveToolCall,
    RelayServer,
)
from tools import ROBOT_TOOLS, translate_tool_call  # noqa: E402


class MockLiveSession:
    """In-memory mock of Gemini Live session for deterministic relay tests."""

    def __init__(self, downlink_events: list[Any] | None = None) -> None:
        self.received_audio: list[bytes] = []
        self.received_jpeg: list[bytes] = []
        self.received_events: list[dict[str, Any]] = []
        self.tool_responses: list[tuple[str, str, dict[str, Any]]] = []
        self._downlink_events = list(downlink_events or [])
        self._done = asyncio.Event()

    async def send_audio(self, pcm_16k: bytes) -> None:
        self.received_audio.append(pcm_16k)

    async def send_jpeg(self, jpeg_bytes: bytes) -> None:
        self.received_jpeg.append(jpeg_bytes)

    async def send_event_context(self, event: dict[str, Any]) -> None:
        self.received_events.append(event)

    async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
        self.tool_responses.append((call_id, name, result))

    async def receive_events(self) -> AsyncIterator[Any]:
        for item in self._downlink_events:
            await asyncio.sleep(0.01)
            yield item
        await self._done.wait()

    def close(self) -> None:
        self._done.set()


def test_schema_and_tools_in_sync() -> None:
    schema_path = ROOT_DIR / "protocol" / "schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    mood_enum = set(schema["$defs"]["mood_enum"]["enum"])

    decls = {d["name"]: d for d in ROBOT_TOOLS[0]["function_declarations"]}
    assert set(decls.keys()) == {"set_expression", "move_treads", "move_head_and_lift"}
    tool_moods = set(decls["set_expression"]["parameters"]["properties"]["mood"]["enum"])
    assert tool_moods.issubset(mood_enum)


def test_translate_tool_calls_and_clamping() -> None:
    seq = 0

    def next_seq() -> int:
        nonlocal seq
        seq += 1
        return seq

    emote_cmds = translate_tool_call(
        "set_expression", {"mood": "happy", "duration_ms": 99999}, next_seq
    )
    assert emote_cmds == [{"t": "cmd", "seq": 1, "op": "emote", "val": "happy", "ms": 5000}]

    drive_cmds = translate_tool_call(
        "move_treads", {"left": 900, "right": -900, "duration_ms": 5000}, next_seq
    )
    assert drive_cmds == [{"t": "cmd", "seq": 2, "op": "drive", "l": 255, "r": -255, "ms": 2000}]

    servo_cmds = translate_tool_call(
        "move_head_and_lift", {"head_deg": -50, "lift_deg": 120}, next_seq
    )
    assert servo_cmds == [
        {"t": "cmd", "seq": 3, "op": "head", "deg": -20},
        {"t": "cmd", "seq": 4, "op": "lift", "deg": 90},
    ]

    with pytest.raises(ValueError):
        translate_tool_call("unknown_tool", {}, next_seq)


@pytest.mark.asyncio
async def test_relay_binary_framing_events_and_tool_calls() -> None:
    downlink = [
        LiveAudioChunk(data=b"\x11\x22" * 100),
        LiveToolCall(call_id="c1", name="set_expression", args={"mood": "curious", "duration_ms": 1500}),
        LiveToolCall(call_id="c2", name="move_treads", args={"left": 120, "right": 120, "duration_ms": 9000}),
        LiveToolCall(call_id="c3", name="move_head_and_lift", args={"head_deg": 25, "lift_deg": 60}),
    ]
    mock_session = MockLiveSession(downlink_events=downlink)

    @asynccontextmanager
    async def mock_factory():
        try:
            yield mock_session
        finally:
            mock_session.close()

    relay = RelayServer(session_factory=mock_factory)

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            pcm_payload = b"\x01\x02" * 320
            jpeg_payload = b"\xff\xd8\xff\xe0MOCKJPEG\xff\xd9"
            pet_event = {"t": "evt", "ev": "PETTED", "ms": 800}

            await client.send(bytes([FRAME_PCM]) + pcm_payload)
            await client.send(bytes([FRAME_JPEG]) + jpeg_payload)
            await client.send(json.dumps(pet_event))

            received_bin: list[bytes] = []
            received_cmds: list[dict[str, Any]] = []
            for _ in range(5):
                msg = await asyncio.wait_for(client.recv(), timeout=2.0)
                if isinstance(msg, bytes):
                    received_bin.append(msg)
                else:
                    received_cmds.append(json.loads(msg))

            assert received_bin == [bytes([FRAME_PCM]) + (b"\x11\x22" * 100)]
            assert received_cmds == [
                {"t": "cmd", "seq": 1, "op": "emote", "val": "curious", "ms": 1500},
                {"t": "cmd", "seq": 2, "op": "drive", "l": 120, "r": 120, "ms": 2000},
                {"t": "cmd", "seq": 3, "op": "head", "deg": 25},
                {"t": "cmd", "seq": 4, "op": "lift", "deg": 60},
            ]

            await asyncio.sleep(0.05)
            assert mock_session.received_audio == [pcm_payload]
            assert mock_session.received_jpeg == [jpeg_payload]
            assert mock_session.received_events == [pet_event]
            assert len(mock_session.tool_responses) == 3


@pytest.mark.asyncio
async def test_relay_invokes_fallback_when_gemini_unreachable() -> None:
    fallback_calls: list[dict[str, Any]] = []

    @asynccontextmanager
    async def failing_factory():
        raise ConnectionError("Gemini Live unreachable")
        yield  # pragma: no cover

    async def test_fallback(ctx: dict[str, Any]) -> list[dict[str, Any]]:
        fallback_calls.append(ctx)
        if ctx.get("ev") == "PETTED":
            return [{"t": "cmd", "seq": ctx["seq"], "op": "emote", "val": "happy", "ms": 2000}]
        return []

    relay = RelayServer(session_factory=failing_factory, fallback_handler=test_fallback)

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            await client.send(json.dumps({"t": "evt", "ev": "PETTED", "ms": 600}))
            reply = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert reply["op"] == "emote"
            assert reply["val"] == "happy"

    assert any(c.get("type") == "session_unavailable" for c in fallback_calls)
    assert any(c.get("ev") == "PETTED" for c in fallback_calls)
