"""Unit and WebSocket integration tests for the multi-provider WannaBeVector relay."""

from __future__ import annotations

import asyncio
import base64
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

from providers import (  # noqa: E402
    PROVIDER_REGISTRY,
    AudioChunkEvent,
    ToolCallEvent,
    create_provider_session,
    list_providers,
    register_provider,
)
from providers.anthropic_api import AnthropicProvider  # noqa: E402
from providers.openai_compat import OpenAICompatProvider  # noqa: E402
from providers.openai_realtime import parse_realtime_message  # noqa: E402
from server import (  # noqa: E402
    FRAME_JPEG,
    FRAME_PCM,
    LiveAudioChunk,
    LiveToolCall,
    RelayServer,
)
from tools import (  # noqa: E402
    ROBOT_TOOLS,
    get_anthropic_tools,
    get_gemini_tools,
    get_openai_realtime_tools,
    get_openai_tools,
    translate_tool_call,
)


class MockLiveSession:
    """In-memory mock of AIProvider for deterministic relay tests."""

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


def test_schema_and_all_tool_formats_in_sync() -> None:
    schema_path = ROOT_DIR / "protocol" / "schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    mood_enum = set(schema["$defs"]["mood_enum"]["enum"])
    expected_names = {"set_expression", "move_treads", "move_head_and_lift"}

    # Gemini format
    gemini_decls = {d["name"]: d for d in get_gemini_tools()[0]["function_declarations"]}
    assert set(gemini_decls.keys()) == expected_names
    assert set(gemini_decls["set_expression"]["parameters"]["properties"]["mood"]["enum"]).issubset(mood_enum)
    assert ROBOT_TOOLS == get_gemini_tools()

    # OpenAI Chat Completions format
    openai_decls = {t["function"]["name"]: t["function"] for t in get_openai_tools()}
    assert set(openai_decls.keys()) == expected_names
    assert set(openai_decls["set_expression"]["parameters"]["properties"]["mood"]["enum"]).issubset(mood_enum)

    # OpenAI Realtime format
    rt_decls = {t["name"]: t for t in get_openai_realtime_tools()}
    assert set(rt_decls.keys()) == expected_names

    # Anthropic Messages format
    ant_decls = {t["name"]: t for t in get_anthropic_tools()}
    assert set(ant_decls.keys()) == expected_names
    assert set(ant_decls["set_expression"]["input_schema"]["properties"]["mood"]["enum"]).issubset(mood_enum)


def test_provider_registry_and_custom_registration() -> None:
    available = set(list_providers())
    assert {"gemini_live", "openai_realtime", "openai_compat", "anthropic"}.issubset(available)

    mock_session = MockLiveSession()

    @asynccontextmanager
    async def custom_factory():
        try:
            yield mock_session
        finally:
            mock_session.close()

    try:
        register_provider("custom_ai", custom_factory)
        assert "custom_ai" in list_providers()
        ctx = create_provider_session("custom_ai")
        assert ctx is not None
    finally:
        PROVIDER_REGISTRY.pop("custom_ai", None)

    with pytest.raises(ValueError, match="Unknown AI_PROVIDER"):
        create_provider_session("nonexistent_provider")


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


def test_openai_realtime_message_parser() -> None:
    pcm = b"\x01\x02\x03\x04"
    audio_evt = parse_realtime_message(
        {"type": "response.audio.delta", "delta": base64.b64encode(pcm).decode("ascii")}
    )
    assert audio_evt == AudioChunkEvent(data=pcm)

    tool_evt = parse_realtime_message(
        {
            "type": "response.function_call_arguments.done",
            "call_id": "call_1",
            "name": "move_treads",
            "arguments": '{"left": 100, "right": 100, "duration_ms": 500}',
        }
    )
    assert tool_evt == ToolCallEvent(
        call_id="call_1",
        name="move_treads",
        args={"left": 100, "right": 100, "duration_ms": 500},
    )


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
async def test_openai_compat_provider_end_to_end() -> None:
    captured_requests: list[tuple[str, dict[str, str], dict[str, Any]]] = []

    async def fake_http_post(url: str, headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        captured_requests.append((url, headers, payload))
        return {
            "choices": [
                {
                    "message": {
                        "role": "assistant",
                        "content": "Happy to roll!",
                        "tool_calls": [
                            {
                                "id": "tc_1",
                                "type": "function",
                                "function": {
                                    "name": "move_treads",
                                    "arguments": json.dumps({"left": 100, "right": 100, "duration_ms": 5000}),
                                },
                            }
                        ],
                    }
                }
            ]
        }

    @asynccontextmanager
    async def compat_factory():
        provider = OpenAICompatProvider(
            base_url="http://localhost:11434/v1",
            api_key="",
            model="qwen2.5:7b",
            http_post=fake_http_post,
        )
        try:
            yield provider
        finally:
            provider.close()

    relay = RelayServer(session_factory=compat_factory)

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            await client.send(bytes([FRAME_JPEG]) + b"\xff\xd8JPEG")
            await asyncio.sleep(0.02)
            await client.send(json.dumps({"t": "evt", "ev": "PETTED", "ms": 600}))

            cmd = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert cmd == {"t": "cmd", "seq": 1, "op": "drive", "l": 100, "r": 100, "ms": 2000}

    assert len(captured_requests) == 1
    url, _headers, body = captured_requests[0]
    assert url == "http://localhost:11434/v1/chat/completions"
    assert len(body["tools"]) == 3
    user_msg = body["messages"][-1]
    assert any(part.get("type") == "image_url" for part in user_msg["content"])


@pytest.mark.asyncio
async def test_anthropic_provider_end_to_end() -> None:
    captured_requests: list[tuple[str, dict[str, str], dict[str, Any]]] = []

    async def fake_http_post(url: str, headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        captured_requests.append((url, headers, payload))
        return {
            "content": [
                {
                    "type": "tool_use",
                    "id": "toolu_1",
                    "name": "set_expression",
                    "input": {"mood": "startled", "duration_ms": 1500},
                }
            ]
        }

    @asynccontextmanager
    async def ant_factory():
        provider = AnthropicProvider(api_key="test-key", http_post=fake_http_post)
        try:
            yield provider
        finally:
            provider.close()

    relay = RelayServer(session_factory=ant_factory)

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            await client.send(json.dumps({"t": "evt", "ev": "CLIFF", "mask": 3}))
            cmd = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert cmd == {"t": "cmd", "seq": 1, "op": "emote", "val": "startled", "ms": 1500}

    assert captured_requests[0][0] == "https://api.anthropic.com/v1/messages"
    assert captured_requests[0][1]["x-api-key"] == "test-key"


@pytest.mark.asyncio
async def test_relay_invokes_fallback_when_provider_unreachable() -> None:
    fallback_calls: list[dict[str, Any]] = []

    @asynccontextmanager
    async def failing_factory():
        raise ConnectionError("AI provider unreachable")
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
