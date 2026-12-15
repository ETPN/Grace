"""Unit and WebSocket integration tests for the multi-provider Grace relay."""

from __future__ import annotations

import asyncio
import base64
import json
import re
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

from music import MusicController, build_service_url, build_ytdlp_command, scale_pcm16_le  # noqa: E402
from music_auth import MusicAuthManager  # noqa: E402
from wake_word import WakeWordGate  # noqa: E402
from web_ui import start_web_dashboard  # noqa: E402
from providers import (  # noqa: E402
    PROVIDER_REGISTRY,
    AudioChunkEvent,
    TextReplyEvent,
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
    _default_grace_http,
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
    expected_names = {
        "set_expression",
        "move_treads",
        "move_head_and_lift",
        "control_music",
        "save_memory",
        "forget_memory",
        "set_timer",
        "schedule_daily",
        "delete_schedule",
        "get_device_status",
    }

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
        "set_expression", {"mood": "happy", "duration_ms": 99999, "color": "#00ff66"}, next_seq
    )
    assert emote_cmds == [{"t": "cmd", "seq": 1, "op": "emote", "val": "happy", "ms": 5000, "color": "#00FF66"}]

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

    with pytest.raises(ValueError, match="Invalid hex color"):
        translate_tool_call("set_expression", {"mood": "happy", "color": "not-a-color"}, next_seq)

    with pytest.raises(ValueError):
        translate_tool_call("unknown_tool", {}, next_seq)


def test_openai_realtime_message_parser() -> None:
    pcm = b"\x01\x02\x03\x04"
    audio_evt = parse_realtime_message(
        {"type": "response.audio.delta", "delta": base64.b64encode(pcm).decode("ascii")}
    )
    assert audio_evt == AudioChunkEvent(data=pcm)

    assert parse_realtime_message(
        {
            "type": "response.function_call_arguments.done",
            "call_id": "call_1",
            "arguments": '{"left": 100, "right": 100, "duration_ms": 500}',
        }
    ) is None

    tool_evt = parse_realtime_message(
        {
            "type": "response.output_item.done",
            "item": {
                "type": "function_call",
                "call_id": "call_1",
                "name": "move_treads",
                "arguments": '{"left": 100, "right": 100, "duration_ms": 500}',
            },
        }
    )
    assert tool_evt == ToolCallEvent(
        call_id="call_1",
        name="move_treads",
        args={"left": 100, "right": 100, "duration_ms": 500},
    )


@pytest.mark.asyncio
async def test_gemini_live_provider_multi_turn_and_say_480() -> None:
    from types import SimpleNamespace
    from providers.gemini_live import GeminiLiveProvider
    from providers.base import AudioChunkEvent

    class FakeSession:
        def __init__(self) -> None:
            self.turns = [
                [SimpleNamespace(server_content=SimpleNamespace(model_turn=SimpleNamespace(parts=[SimpleNamespace(inline_data=SimpleNamespace(data=b"t1"))])), tool_call=None)],
                [SimpleNamespace(server_content=SimpleNamespace(model_turn=SimpleNamespace(parts=[SimpleNamespace(inline_data=SimpleNamespace(data=b"t2"))])), tool_call=None)],
                [],
            ]

        async def receive(self):
            items = self.turns.pop(0) if self.turns else []
            for item in items:
                yield item

    prov = GeminiLiveProvider(FakeSession())
    events = [evt async for evt in prov.receive_events()]
    assert events == [AudioChunkEvent(data=b"t1"), AudioChunkEvent(data=b"t2")]

    relay = RelayServer()
    sent: list[str] = []

    class DummyWs:
        async def send(self, msg: str) -> None:
            sent.append(msg)

    relay.active_websocket = DummyWs()
    res = await relay.dispatch_command({"op": "say", "text": "a" * 300, "ms": 0})
    assert res["cmd"]["text"] == "a" * 300
    assert res["cmd"]["ms"] == 0
    assert len(sent) == 1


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
        if len(captured_requests) > 1:
            return {"choices": [{"message": {"role": "assistant", "content": ""}}]}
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

    assert len(captured_requests) == 2
    url, _headers, body = captured_requests[0]
    assert url == "http://localhost:11434/v1/chat/completions"
    assert len(body["tools"]) == len(get_openai_tools())
    user_msg = body["messages"][-1]
    assert any(part.get("type") == "image_url" for part in user_msg["content"])


@pytest.mark.asyncio
async def test_anthropic_provider_end_to_end() -> None:
    captured_requests: list[tuple[str, dict[str, str], dict[str, Any]]] = []

    async def fake_http_post(url: str, headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        captured_requests.append((url, headers, payload))
        if len(captured_requests) > 1:
            return {"choices": [{"message": {"role": "assistant", "content": ""}}]}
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


def test_music_pcm_scaling_and_service_urls() -> None:
    raw = b"\x00\x40\x00\xc0"  # +16384, -16384
    halved = scale_pcm16_le(raw, 0.5)
    assert halved == b"\x00\x20\x00\xe0"  # +8192, -8192
    assert scale_pcm16_le(raw, 0.0) == b"\x00\x00\x00\x00"
    assert scale_pcm16_le(b"\xff\x7f", 2.0) == b"\xff\x7f"  # saturates at +32767

    assert "open.spotify.com/search/" in build_service_url("daft punk", "spotify")
    assert "pandora.com/search/" in build_service_url("chillhop", "pandora")
    assert "music.youtube.com/search" in build_service_url("lofi", "ytmusic")
    assert "youtube.com/results" in build_service_url("synthwave", "youtube")
    assert build_service_url("https://stream.example.com/radio.mp3", "radio") == "https://stream.example.com/radio.mp3"


@pytest.mark.asyncio
async def test_music_controller_switchable_robot_and_pc() -> None:
    sent_pcm: list[bytes] = []
    opened_urls: list[str] = []
    media_keys: list[str] = []
    seq = 0

    def next_seq() -> int:
        nonlocal seq
        seq += 1
        return seq

    async def on_pcm(chunk: bytes) -> None:
        sent_pcm.append(chunk)

    async def fake_stream(query: str, source: str):
        _ = (query, source)
        yield b"\x00\x40" * 4
        await asyncio.sleep(0.01)
        yield b"\x00\x40" * 4

    mc = MusicController(
        on_pcm_chunk=on_pcm,
        output_mode="robot",
        volume=50,
        duck_gain=0.2,
        media_key_fn=lambda act: (media_keys.append(act) or True),
        open_url_fn=lambda url: (opened_urls.append(url) or True),
        stream_factory=fake_stream,
    )

    # Stream to robot speaker + auto-duck when AI speaks
    mc.notify_ai_speaking(duration_s=1.0)
    res, cmds = await mc.handle_tool_call({"action": "play", "query": "lofi", "source": "youtube"}, next_seq)
    assert res["output"] == "robot"
    assert cmds[0]["op"] == "emote"
    await asyncio.sleep(0.05)
    assert len(sent_pcm) == 2
    # +16384 * 0.5 (volume) * 0.2 (duck) = +1638 (0x0666 LE -> \x66\x06)
    assert sent_pcm[0][:2] == b"\x66\x06"

    # Switch to PC speakers and control Spotify / media keys
    res2, _ = await mc.handle_tool_call({"action": "set_output", "output": "pc"}, next_seq)
    assert res2["output"] == "pc"
    res3, cmds3 = await mc.handle_tool_call({"action": "play", "query": "daft punk", "source": "spotify"}, next_seq)
    assert res3["output"] == "pc"
    assert "open.spotify.com/search/daft+punk" in opened_urls[0]
    assert cmds3[0]["val"] == "happy"

    await mc.handle_tool_call({"action": "next"}, next_seq)
    assert media_keys == ["next"]
    await mc.stop()


@pytest.mark.asyncio
async def test_relay_routes_control_music_tool_call() -> None:
    opened_urls: list[str] = []
    downlink = [
        LiveToolCall(
            call_id="m1",
            name="control_music",
            args={"action": "play", "query": "lofi beats", "source": "spotify", "output": "pc"},
        )
    ]
    mock_session = MockLiveSession(downlink_events=downlink)

    @asynccontextmanager
    async def mock_factory():
        try:
            yield mock_session
        finally:
            mock_session.close()

    relay = RelayServer(
        session_factory=mock_factory,
        music_factory=lambda send_pcm: MusicController(
            on_pcm_chunk=send_pcm,
            output_mode="pc",
            open_url_fn=lambda url: (opened_urls.append(url) or True),
        ),
    )

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            cmd = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert cmd == {"t": "cmd", "seq": 1, "op": "emote", "val": "happy", "ms": 2500}
            await asyncio.sleep(0.05)

    assert len(opened_urls) == 1
    assert "open.spotify.com/search/lofi+beats" in opened_urls[0]
    assert mock_session.tool_responses[0][0] == "m1"
    assert mock_session.tool_responses[0][2]["status"] == "ok"


@pytest.mark.asyncio
async def test_web_dashboard_config_commands_and_music(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.delenv("GEMINI_API_KEY", raising=False)
    monkeypatch.delenv("AI_API_KEY", raising=False)
    monkeypatch.delenv("OPENAI_API_KEY", raising=False)
    monkeypatch.delenv("ANTHROPIC_API_KEY", raising=False)
    monkeypatch.delenv("AI_PROVIDER", raising=False)
    monkeypatch.delenv("AI_MODEL", raising=False)
    monkeypatch.delenv("MUSIC_PREFERRED_SERVICE", raising=False)
    monkeypatch.delenv("YTDLP_COOKIES_BROWSER", raising=False)
    monkeypatch.delenv("GRACE_SETUP_COMPLETE", raising=False)
    env_file = tmp_path / ".env"

    mock_session = MockLiveSession()

    @asynccontextmanager
    async def mock_factory():
        try:
            yield mock_session
        finally:
            mock_session.close()

    relay = RelayServer(
        session_factory=mock_factory,
        music_factory=lambda send_pcm: MusicController(
            on_pcm_chunk=send_pcm,
            output_mode="robot",
            open_url_fn=lambda url: True,
        ),
        env_path=env_file,
    )

    async def http_req(port: int, method: str, path: str, body: dict[str, Any] | None = None) -> tuple[int, str]:
        reader, writer = await asyncio.open_connection("127.0.0.1", port)
        payload = json.dumps(body).encode("utf-8") if body is not None else b""
        req = (
            f"{method} {path} HTTP/1.1\r\n"
            f"Host: 127.0.0.1:{port}\r\n"
            f"Content-Type: application/json\r\n"
            f"Content-Length: {len(payload)}\r\n"
            "Connection: close\r\n\r\n"
        ).encode("ascii") + payload
        writer.write(req)
        await writer.drain()
        raw = await reader.read()
        writer.close()
        await writer.wait_closed()
        head, resp_body = raw.split(b"\r\n\r\n", 1)
        status_code = int(head.split(b" ")[1])
        return status_code, resp_body.decode("utf-8")

    web_srv = await start_web_dashboard(relay, "127.0.0.1", 0)
    web_port = web_srv.sockets[0].getsockname()[1]

    try:
        async with web_srv, serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
            ws_port = ws_server.sockets[0].getsockname()[1]

            code, html = await http_req(web_port, "GET", "/")
            assert code == 200
            assert "Grace Companion" in html

            code, cfg_raw = await http_req(web_port, "GET", "/api/config")
            assert code == 200
            cfg = json.loads(cfg_raw)
            assert cfg["gemini_key_set"] is False

            secret = "test_secret_api_key_12345"
            code, updated_raw = await http_req(
                web_port,
                "POST",
                "/api/config",
                {"ai_provider": "gemini_live", "api_key": secret, "ai_model": "gemini-test"},
            )
            assert code == 200
            assert secret not in updated_raw
            updated = json.loads(updated_raw)
            assert updated["gemini_key_set"] is True
            assert "GEMINI_API_KEY=" + secret in env_file.read_text(encoding="utf-8")

            code, mus_cfg_raw = await http_req(
                web_port,
                "POST",
                "/api/config",
                {
                    "music_service": "ytmusic",
                    "music_cookies_browser": "Chrome",
                    "setup_complete": True,
                },
            )
            assert code == 200
            mus_cfg = json.loads(mus_cfg_raw)
            assert mus_cfg["music_service"] == "ytmusic"
            assert mus_cfg["music_cookies_browser"] == "chrome"
            assert mus_cfg["setup_complete"] is True

            # Invalid browser name is ignored gracefully
            code, bad_br_raw = await http_req(
                web_port,
                "POST",
                "/api/config",
                {"music_cookies_browser": "unknown_browser"},
            )
            assert code == 200
            assert json.loads(bad_br_raw)["music_cookies_browser"] == "chrome"

            code, bt_cfg_raw = await http_req(
                web_port,
                "POST",
                "/api/config",
                {"music_service": "bluetooth"},
            )
            assert code == 200
            assert json.loads(bt_cfg_raw)["music_service"] == "bluetooth"

            async with websockets.connect(f"ws://127.0.0.1:{ws_port}", proxy=None) as client:
                await client.send(json.dumps({"t": "stat", "vbat": 3.91, "mode": "ONLINE", "head": 0, "lift": 0}))
                await asyncio.sleep(0.03)

                code, cmd_resp = await http_req(web_port, "POST", "/api/command", {"op": "color", "hex": "#00FF66"})
                assert code == 200
                assert json.loads(cmd_resp)["delivered"] is True
                ws_msg = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
                assert ws_msg == {"t": "cmd", "seq": 1, "op": "color", "hex": "#00FF66"}

                code, mus_resp = await http_req(web_port, "POST", "/api/music", {"action": "set_output", "output": "pc"})
                assert code == 200
                assert json.loads(mus_resp)["output"] == "pc"

                code, st_raw = await http_req(web_port, "GET", "/api/status")
                st = json.loads(st_raw)
                assert st["connected"] is True
                assert st["current_eye_color"] == "#00FF66"
                assert st["last_stat"]["vbat"] == 3.91
                assert st["music_output"] == "pc"
    finally:
        pass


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


def test_ytdlp_command_and_preferred_service_auth() -> None:
    cmd_browser = build_ytdlp_command("yt-dlp", "lofi beats", "ytmusic", cookies_browser="Chrome")
    assert cmd_browser == [
        "yt-dlp", "-f", "bestaudio", "-g",
        "--cookies-from-browser", "chrome",
        "--", "ytsearch1:lofi beats",
    ]

    cmd_file = build_ytdlp_command(
        "yt-dlp",
        "https://music.youtube.com/watch?v=dQw4w9WgXcQ",
        "ytmusic",
        cookies_file="/tmp/yt_cookies.txt",
    )
    assert cmd_file == [
        "yt-dlp", "-f", "bestaudio", "-g",
        "--cookies", "/tmp/yt_cookies.txt",
        "--", "https://music.youtube.com/watch?v=dQw4w9WgXcQ",
    ]

    # Radio rejects flag injection and non-HTTP queries
    with pytest.raises(ValueError):
        build_ytdlp_command("yt-dlp", "--exec=calc.exe", "radio")
    with pytest.raises(ValueError):
        build_service_url("http://127.0.0.1:8080/api/config", "pc")

    # Invalid browser falls back cleanly without injecting unknown flag
    cmd_invalid = build_ytdlp_command("yt-dlp", "chill jazz", "youtube", cookies_browser="invalid_browser")
    assert "--cookies-from-browser" not in cmd_invalid


@pytest.mark.asyncio
async def test_music_controller_uses_preferred_service_for_auto() -> None:
    async def noop(_pcm: bytes) -> None:
        return

    async def fake_stream(_q: str, _s: str):
        yield b"\x00\x00" * 10

    mc = MusicController(
        on_pcm_chunk=noop,
        output_mode="robot",
        preferred_service="ytmusic",
        cookies_browser="edge",
        stream_factory=fake_stream,
    )
    res, cmds = await mc.handle_tool_call({"action": "play", "query": "synthwave", "source": "auto"}, lambda: 1)
    await mc.stop()
    assert res["source"] == "ytmusic"
    assert res["output"] == "robot"
    assert cmds == [{"t": "cmd", "seq": 1, "op": "emote", "val": "happy", "ms": 2500}]


@pytest.mark.asyncio
async def test_music_oauth_device_and_spotify_flows(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("YTMUSIC_CLIENT_ID", "yt-client-id")
    monkeypatch.setenv("YTMUSIC_CLIENT_SECRET", "yt-client-secret")
    monkeypatch.setenv("SPOTIFY_CLIENT_ID", "sp-client-id")
    monkeypatch.setenv("SPOTIFY_CLIENT_SECRET", "sp-client-secret")

    poll_count = 0

    async def fake_http_post(url: str, form_data: dict[str, str], _headers=None):
        nonlocal poll_count
        if "device/code" in url:
            return 200, {
                "device_code": "dev_secret_123",
                "user_code": "GRAC-E42X",
                "verification_url": "https://www.google.com/device",
                "expires_in": 1800,
                "interval": 5,
            }
        if "oauth2.googleapis.com/token" in url:
            poll_count += 1
            if poll_count == 1:
                return 428, {"error": "authorization_pending"}
            return 200, {"access_token": "yt_tok_abc", "refresh_token": "yt_ref_xyz"}
        if "accounts.spotify.com/api/token" in url:
            return 200, {"access_token": "sp_tok_123", "refresh_token": "sp_ref_456"}
        return 404, {"error": "unknown"}

    mgr = MusicAuthManager(data_dir=tmp_path, http_post=fake_http_post)
    assert mgr.get_status()["ytmusic_connected"] is False

    # 1. Start YouTube Music TV device login
    start_res = await mgr.start_ytmusic_device_login()
    assert start_res["status"] == "pending"
    assert start_res["user_code"] == "GRAC-E42X"
    assert "device_code" not in start_res

    # First poll pending, second poll approved
    assert (await mgr.poll_ytmusic_device_login())["status"] == "pending"
    assert (await mgr.poll_ytmusic_device_login())["status"] == "connected"
    st = mgr.get_status()
    assert st["ytmusic_connected"] is True
    assert "yt_tok_abc" not in json.dumps(st)

    assert mgr.disconnect_ytmusic()["status"] == "disconnected"
    assert mgr.get_status()["ytmusic_connected"] is False

    # 2. Spotify OAuth URL + callback exchange + CSRF state check
    sp_start = mgr.start_spotify_login()
    assert sp_start["status"] == "redirect"
    assert "accounts.spotify.com/authorize" in sp_start["auth_url"]
    state = mgr._pending_sp_state
    assert state

    with pytest.raises(ValueError, match="Invalid Spotify OAuth state"):
        await mgr.exchange_spotify_code("code123", "wrong_state")

    ex = await mgr.exchange_spotify_code("code123", state)
    assert ex["status"] == "connected"
    assert mgr.get_status()["spotify_connected"] is True
    assert mgr.disconnect_spotify()["status"] == "disconnected"
    assert mgr.get_status()["spotify_connected"] is False


@pytest.mark.asyncio
async def test_text_reply_sends_say_command() -> None:
    class TextOnlySession:
        async def send_audio(self, pcm_bytes: bytes) -> None:
            return None

        async def send_jpeg(self, jpeg_bytes: bytes) -> None:
            return None

        async def send_event_context(self, event: dict[str, Any]) -> None:
            return None

        async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
            return None

        async def receive_events(self):
            yield TextReplyEvent(text="Hello from Grace!\nLine 2")

    @asynccontextmanager
    async def text_factory():
        yield TextOnlySession()

    relay = RelayServer(session_factory=text_factory)
    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            cmd = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert cmd == {
                "t": "cmd",
                "seq": 1,
                "op": "say",
                "text": "Hello from Grace! Line 2",
            }


def test_extended_moods_match_schema() -> None:
    schema = json.loads((ROOT_DIR / "protocol" / "schema.json").read_text(encoding="utf-8"))
    schema_moods = set(schema["$defs"]["mood_enum"]["enum"])
    assert {"sad", "frustrated", "hungry", "love", "excited", "confused"}.issubset(schema_moods)
    seq = iter(range(1, 20))
    for mood in ("sad", "frustrated", "hungry", "love", "excited", "confused"):
        cmds = translate_tool_call("set_expression", {"mood": mood}, lambda: next(seq))
        assert cmds[0]["op"] == "emote"
        assert cmds[0]["val"] == mood


def test_wake_word_gate_window() -> None:
    now = [100.0]
    gate = WakeWordGate(
        enabled=True,
        phrase="Hey Grace",
        window_s=5.0,
        detector=lambda pcm: pcm.startswith(b"WAKE"),
        clock=lambda: now[0],
    )
    assert gate.process_pcm(b"\x00\x00" * 10) == (False, False)
    assert gate.process_pcm(b"WAKE" + b"\x00" * 10) == (True, True)
    now[0] += 2.0
    assert gate.process_pcm(b"\x01\x00" * 10) == (True, False)
    now[0] += 4.0
    assert gate.process_pcm(b"\x01\x00" * 10) == (False, False)


@pytest.mark.asyncio
async def test_relay_wake_word_gates_pcm_and_notifies_grace() -> None:
    received_audio: list[bytes] = []
    got_two = asyncio.Event()

    class AudioCaptureSession:
        async def send_audio(self, pcm_bytes: bytes) -> None:
            received_audio.append(pcm_bytes)
            if len(received_audio) >= 2:
                got_two.set()

        async def send_jpeg(self, jpeg_bytes: bytes) -> None:
            return None

        async def send_event_context(self, event: dict[str, Any]) -> None:
            return None

        async def send_tool_response(self, call_id: str, name: str, result: dict[str, Any]) -> None:
            return None

        async def receive_events(self):
            await asyncio.sleep(0.5)
            if False:
                yield None

    @asynccontextmanager
    async def cap_factory():
        yield AudioCaptureSession()

    gate = WakeWordGate(enabled=True, phrase="Hey Grace", detector=lambda pcm: pcm == b"HEY_GRACE")
    relay = RelayServer(session_factory=cap_factory, wake_word=gate)

    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            await client.send(bytes([FRAME_PCM]) + b"background_noise")
            await client.send(bytes([FRAME_PCM]) + b"HEY_GRACE")
            await client.send(bytes([FRAME_PCM]) + b"whats_the_weather")

            cmd1 = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            cmd2 = json.loads(await asyncio.wait_for(client.recv(), timeout=2.0))
            assert cmd1["op"] == "emote" and cmd1["val"] == "listening"
            assert cmd2["op"] == "say" and cmd2["text"] == "Listening..."
            await asyncio.wait_for(got_two.wait(), timeout=2.0)

    assert received_audio == [b"HEY_GRACE", b"whats_the_weather"]


@pytest.mark.asyncio
async def test_web_dashboard_browser_music_connect(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("MUSIC_PREFERRED_SERVICE", "auto")
    monkeypatch.setenv("YTDLP_COOKIES_BROWSER", "")
    relay = RelayServer(env_path=tmp_path / ".env")
    server = await start_web_dashboard(relay, "127.0.0.1", 0)
    port = server.sockets[0].getsockname()[1]

    async def _post(body: dict[str, Any]) -> tuple[int, dict[str, Any]]:
        payload = json.dumps(body).encode("utf-8")
        reader, writer = await asyncio.open_connection("127.0.0.1", port)
        try:
            req = (
                f"POST /api/music/auth/browser/connect HTTP/1.1\r\n"
                f"Host: 127.0.0.1:{port}\r\n"
                f"Content-Type: application/json\r\n"
                f"Content-Length: {len(payload)}\r\n"
                f"Connection: close\r\n\r\n"
            ).encode("ascii") + payload
            writer.write(req)
            await writer.drain()
            raw = await asyncio.wait_for(reader.read(), timeout=3.0)
        finally:
            writer.close()
            await writer.wait_closed()
        head, _, resp_body = raw.partition(b"\r\n\r\n")
        status_code = int(head.split(b"\r\n", 1)[0].split(b" ")[1])
        return status_code, json.loads(resp_body.decode("utf-8"))

    try:
        st, data = await _post({"browser": "chrome"})
        assert st == 200
        assert data["status"] == "connected"
        assert data["browser"] == "chrome"
        assert data["url"] == "https://music.youtube.com"
        assert relay.get_masked_config()["music_cookies_browser"] == "chrome"

        st_bad, data_bad = await _post({"browser": "badbrowser"})
        assert st_bad == 400
        assert "Unsupported browser" in data_bad["error"]
    finally:
        server.close()
        await server.wait_closed()


@pytest.mark.asyncio
async def test_perf_telemetry_recorded_and_exposed_in_status() -> None:
    schema = json.loads((ROOT_DIR / "protocol" / "schema.json").read_text(encoding="utf-8"))
    assert {"$ref": "#/$defs/sys_perf"} in schema["oneOf"]
    assert "sys_perf" in schema["$defs"]

    @asynccontextmanager
    async def idle_factory():
        class IdleSession:
            async def send_audio(self, _p: bytes) -> None:
                return None

            async def send_jpeg(self, _j: bytes) -> None:
                return None

            async def send_event_context(self, _e: dict[str, Any]) -> None:
                return None

            async def send_tool_response(self, _id: str, _n: str, _r: dict[str, Any]) -> None:
                return None

            async def receive_events(self):
                await asyncio.sleep(0.5)
                if False:
                    yield None

        yield IdleSession()

    relay = RelayServer(session_factory=idle_factory)
    async with serve(relay.handle_client, "127.0.0.1", 0) as ws_server:
        port = ws_server.sockets[0].getsockname()[1]
        async with websockets.connect(f"ws://127.0.0.1:{port}", proxy=None) as client:
            perf_pkt = {
                "t": "perf",
                "chip": "ESP32-S3",
                "cpu_mhz": 240,
                "cpu_pct": 28,
                "core0_pct": 22,
                "core1_pct": 34,
                "temp_c": 44.5,
                "heap_used": 120000,
                "heap_total": 327680,
                "heap_min_free": 180000,
                "psram_used": 1048576,
                "psram_total": 8388608,
                "flash_used": 1270000,
                "flash_total": 6553600,
                "wifi_rssi": -52,
                "tasks": 14,
                "uptime_s": 95,
                "fps": 60,
            }
            await client.send(json.dumps(perf_pkt))
            await asyncio.sleep(0.1)

    status = relay.get_status()
    assert status["perf"]["chip"] == "ESP32-S3"
    assert status["perf"]["cpu_pct"] == 28
    assert status["perf"]["temp_c"] == 44.5
    assert len(status["perf_history"]) == 1
    assert status["perf_history"][0]["cpu"] == 28
    assert status["perf_history"][0]["temp"] == 44.5


@pytest.mark.asyncio
async def test_grace_connect_pair_and_http_command_fallback(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.delenv("GRACE_IP", raising=False)
    calls: list[tuple[str, str, str, dict[str, Any] | None]] = []

    async def fake_grace_http(host: str, method: str, path: str, payload: dict[str, Any] | None, _timeout: float):
        calls.append((host, method, path, payload))
        if method == "GET" and path == "/api/status":
            return {"ap_mode": False, "sta_ok": True, "ip": host, "node_a_mode": "ONLINE"}
        if method == "POST" and path == "/api/pair":
            return {"ok": True, "relay_host": payload["relay_host"], "relay_port": payload["relay_port"]}
        if method == "GET" and path == "/api/perf":
            return {"t": "perf", "chip": "ESP32-S3", "cpu_mhz": 240, "cpu_pct": 19, "temp_c": 41.2, "heap_used": 100000, "heap_total": 327680, "uptime_s": 12}
        if method == "POST" and path in ("/api/face", "/api/say"):
            return {"ok": True}
        return None

    relay = RelayServer(env_path=tmp_path / ".env", grace_http_fn=fake_grace_http, ws_port=8765)
    res = await relay.connect_grace("http://192.168.10.18/")
    assert res["ok"] is True
    assert res["paired"] is True
    assert res["grace_ip"] == "192.168.10.18"
    assert "GRACE_IP=192.168.10.18" in (tmp_path / ".env").read_text(encoding="utf-8")

    # WebSocket is None -> dispatch_command falls back to HTTP POST /api/face
    cmd_res = await relay.dispatch_command({"op": "emote", "val": "happy", "color": "#00FF66"})
    assert cmd_res["delivered"] is True
    assert ("192.168.10.18", "POST", "/api/face", {"mood": "happy", "color": "#00FF66"}) in calls

    status = relay.get_status()
    assert status["connected"] is True
    assert status["connection_mode"] == "http"
    assert status["grace_ip"] == "192.168.10.18"
    assert status["perf"]["cpu_pct"] == 19


@pytest.mark.asyncio
async def test_default_grace_http_handles_split_tcp_packets() -> None:
    payload = b'{"ap_mode":false,"ip":"127.0.0.1","node_a_mode":"ONLINE"}'

    async def handle_conn(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        await reader.readuntil(b"\r\n\r\n")
        head = (
            f"HTTP/1.1 200 OK\r\n"
            f"Content-Type: application/json\r\n"
            f"Content-Length: {len(payload)}\r\n"
            f"Connection: close\r\n\r\n"
        ).encode("ascii")
        writer.write(head)
        await writer.drain()
        await asyncio.sleep(0.02)
        writer.write(payload)
        await writer.drain()
        writer.close()
        await writer.wait_closed()

    srv = await asyncio.start_server(handle_conn, "127.0.0.1", 0)
    port = srv.sockets[0].getsockname()[1]
    try:
        res = await _default_grace_http("127.0.0.1", "GET", "/api/status", None, 2.0, port=port)
        assert res == {"ap_mode": False, "ip": "127.0.0.1", "node_a_mode": "ONLINE"}
    finally:
        srv.close()
        await srv.wait_closed()


@pytest.mark.asyncio
async def test_grace_device_tools_and_ws_tool_bridge(tmp_path: Path) -> None:
    calls: list[tuple[str, str, str, Any]] = []

    async def fake_http(
        host: str, method: str, path: str, payload: dict[str, Any] | None = None, timeout: float = 3.0
    ) -> dict[str, Any] | None:
        calls.append((host, method, path, payload))
        if path == "/api/perf":
            return {"t": "perf", "cpu_mhz": 240, "temp_c": 36.5}
        if path == "/api/cron" and method == "GET":
            return {"synced": True, "jobs": []}
        if path == "/api/memory" and method == "GET":
            return {"memories": [{"key": "favorite_cookie", "value": "Fig Newton"}]}
        return {"ok": True}

    session = MockLiveSession(
        downlink_events=[
            ToolCallEvent(
                call_id="c-mem-1",
                name="save_memory",
                args={"key": "favorite_cookie", "value": "Fig Newton"},
            )
        ]
    )
    @asynccontextmanager
    async def factory():
        yield session

    relay = RelayServer(
        session_factory=factory,
        env_path=tmp_path / ".env",
        grace_http_fn=fake_http,
    )
    relay.grace_ip = "192.168.10.18"

    # Direct handle_grace_device_tool calls
    timer_res = await relay.handle_grace_device_tool(
        "set_timer", {"delay_seconds": 30, "message": "Stretch"}
    )
    assert timer_res["ok"] is True
    assert (
        "192.168.10.18",
        "POST",
        "/api/cron",
        {"action": "timer", "delay_seconds": 30, "message": "Stretch", "mood": "happy"},
    ) in calls

    status_res = await relay.handle_grace_device_tool("get_device_status", {})
    assert status_res["ok"] is True
    assert status_res["perf"]["temp_c"] == 36.5
    assert status_res["memories"] == [{"key": "favorite_cookie", "value": "Fig Newton"}]

    # WebSocket ToolCallEvent -> save_memory -> send_tool_response
    ws_srv = await serve(relay.handle_client, "127.0.0.1", 0)
    ws_port = ws_srv.sockets[0].getsockname()[1]
    try:
        async with websockets.connect(f"ws://127.0.0.1:{ws_port}", proxy=None):
            await asyncio.sleep(0.15)
        assert ("192.168.10.18", "POST", "/api/memory", {"action": "set", "key": "favorite_cookie", "value": "Fig Newton"}) in calls
        assert ("c-mem-1", "save_memory", {"ok": True}) in session.tool_responses
    finally:
        session.close()
        ws_srv.close()
        await ws_srv.wait_closed()


@pytest.mark.asyncio
async def test_web_ui_grace_proxy_routes(tmp_path: Path) -> None:
    calls: list[tuple[str, str, str, Any]] = []

    async def fake_http(
        host: str, method: str, path: str, payload: dict[str, Any] | None = None, timeout: float = 3.0
    ) -> dict[str, Any] | None:
        calls.append((host, method, path, payload))
        if path == "/api/memory":
            return {"memories": [{"key": "pet", "value": "Grace"}]}
        if path == "/api/power":
            return {"profile": "balanced", "auto_battery_saver": True}
        if path == "/api/backup":
            return {"version": 1, "memories": []}
        return {"ok": True}

    @asynccontextmanager
    async def factory():
        yield MockLiveSession()

    relay = RelayServer(
        session_factory=factory,
        env_path=tmp_path / ".env",
        grace_http_fn=fake_http,
    )
    relay.grace_ip = "192.168.10.18"
    srv = await start_web_dashboard(relay, host="127.0.0.1", port=0)
    port = srv.sockets[0].getsockname()[1]

    async def http_req(method: str, path: str, body: dict[str, Any] | None = None) -> dict[str, Any]:
        reader, writer = await asyncio.open_connection("127.0.0.1", port)
        raw_body = json.dumps(body).encode("utf-8") if body is not None else b""
        req = (
            f"{method} {path} HTTP/1.1\r\n"
            f"Host: 127.0.0.1\r\n"
            f"Content-Type: application/json\r\n"
            f"Content-Length: {len(raw_body)}\r\n"
            f"Connection: close\r\n\r\n"
        ).encode("ascii") + raw_body
        writer.write(req)
        await writer.drain()
        raw = await reader.read()
        writer.close()
        await writer.wait_closed()
        _, _, resp_body = raw.partition(b"\r\n\r\n")
        return json.loads(resp_body.decode("utf-8"))

    try:
        mem = await http_req("GET", "/api/grace/memory")
        assert mem == {"memories": [{"key": "pet", "value": "Grace"}]}
        pwr = await http_req("POST", "/api/grace/power", {"profile": "battery_saver"})
        assert pwr["profile"] == "balanced"
        bak = await http_req("GET", "/api/grace/backup")
        assert bak["version"] == 1
        assert ("192.168.10.18", "POST", "/api/power", {"profile": "battery_saver"}) in calls
    finally:
        srv.close()
        await srv.wait_closed()


def test_protocol_schema_matches_firmware_sys_perf_and_cmd_say() -> None:
    schema = json.loads((ROOT_DIR / "protocol" / "schema.json").read_text(encoding="utf-8"))

    cmd_say_props = schema["$defs"]["cmd_say"]["properties"]
    assert cmd_say_props["text"]["maxLength"] == 480
    assert cmd_say_props["ms"]["minimum"] == 0

    uart_bridge = (ROOT_DIR / "firmware" / "node_b_comms" / "src" / "uart_bridge.h").read_text(encoding="utf-8")
    assert "i < 480" in uart_bridge

    sys_perf_src = (ROOT_DIR / "firmware" / "node_b_comms" / "src" / "sys_perf.cpp").read_text(encoding="utf-8")
    fw_keys = set(re.findall(r'doc\["([a-z0-9_]+)"\]\s*=', sys_perf_src))
    schema_keys = set(schema["$defs"]["sys_perf"]["properties"].keys())
    assert fw_keys == schema_keys


def test_protocol_schema_dual_ota_and_stat_version() -> None:
    schema = json.loads((ROOT_DIR / "protocol" / "schema.json").read_text(encoding="utf-8"))
    defs = schema["$defs"]
    one_of_refs = {entry["$ref"] for entry in schema["oneOf"]}

    for name in ("cmd_ota_begin", "cmd_ota_chunk", "cmd_ota_end", "cmd_ota_abort", "ota_ack"):
        assert name in defs, f"Missing schema $def: {name}"
        assert f"#/$defs/{name}" in one_of_refs, f"Missing oneOf ref: {name}"

    assert defs["cmd_ota_chunk"]["properties"]["data"]["maxLength"] <= 520
    stat_props = defs["stat_heartbeat"]["properties"]
    assert "fw" in stat_props
    assert "target" in stat_props

    # Verify relay records stat fw/target and handles ota ack packets cleanly
    relay = RelayServer()
    relay._record_incoming_json({"t": "stat", "vbat": 4.05, "mode": "ONLINE", "head": 0, "lift": 0, "fw": "0.2.0", "target": "esp32_wroom_node_a"})
    assert relay.last_stat is not None
    assert relay.last_stat["fw"] == "0.2.0"
    assert relay.last_stat["target"] == "esp32_wroom_node_a"
    relay._record_incoming_json({"t": "ota", "ok": True, "idx": -1, "msg": "ready"})


def test_build_ota_manifest_script(tmp_path: Path) -> None:
    import hashlib
    import importlib.util

    spec = importlib.util.spec_from_file_location("build_ota_manifest", ROOT_DIR / "scripts" / "build_ota_manifest.py")
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)

    payload_a = b"FAKE_NODE_A_BIN_1234"
    payload_b = b"FAKE_NODE_B_BIN_567890"
    (tmp_path / "esp32_wroom_node_a.bin").write_bytes(payload_a)
    (tmp_path / "esp32s3_node_b.bin").write_bytes(payload_b)

    manifest = mod.build_manifest("v0.3.0", "v0.3.0", "ETPN/Grace", tmp_path)
    assert manifest["version"] == "0.3.0"
    assert manifest["tag"] == "v0.3.0"
    assert set(manifest["targets"].keys()) == {"esp32_wroom_node_a", "esp32s3_node_b"}
    assert manifest["targets"]["esp32_wroom_node_a"] == {
        "url": "https://github.com/ETPN/Grace/releases/download/v0.3.0/esp32_wroom_node_a.bin",
        "sha256": hashlib.sha256(payload_a).hexdigest(),
        "size": len(payload_a),
    }
    assert manifest["targets"]["esp32s3_node_b"]["size"] == len(payload_b)


def test_firmware_ota_safety_invariants() -> None:
    uart_link = (ROOT_DIR / "firmware" / "node_a_body" / "src" / "uart_link.cpp").read_text(encoding="utf-8")
    assert uart_link.index("Serial1.setRxBufferSize(1024)") < uart_link.index("Serial1.begin(UART1_BAUD")

    motion_safety = (ROOT_DIR / "firmware" / "node_a_body" / "src" / "motion_safety.cpp").read_text(encoding="utf-8")
    assert "if (uart_ota_is_active())" in motion_safety

    grace_ota = (ROOT_DIR / "firmware" / "node_b_comms" / "src" / "grace_ota.cpp").read_text(encoding="utf-8")
    assert grace_ota.count("vTaskDelay(1);") >= 2
    assert "a_fw = g_node_a_fw;" in grace_ota
    assert "compare_versions(ver, a_fw)" in grace_ota


@pytest.mark.asyncio
async def test_relay_medium_audit_regression_fixes(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    import os
    # 1. get_masked_config() does not leak GEMINI_LIVE_MODEL into openai_compat
    monkeypatch.setenv("AI_PROVIDER", "openai_compat")
    monkeypatch.setenv("GEMINI_LIVE_MODEL", "gemini-2.5-flash-native-audio-preview-12-2025")
    monkeypatch.delenv("AI_MODEL", raising=False)
    relay = RelayServer(env_path=tmp_path / ".env")
    masked = relay.get_masked_config()
    assert masked["ai_provider"] == "openai_compat"
    assert masked["ai_model"] == ""

    # 2. JSON null values do not coerce to literal "None", and invalid ai_provider raises ValueError
    monkeypatch.setenv("AI_API_KEY", "sk-real-secret")
    relay.update_config({"api_key": None, "ai_provider": None, "ai_model": None})
    assert os.environ["AI_API_KEY"] == "sk-real-secret"
    with pytest.raises(ValueError, match="Unsupported ai_provider"):
        relay.update_config({"ai_provider": "bogus_provider"})

    # 3. Repeated offline dispatch_music() persists volume/output on relay.active_music
    res1 = await relay.dispatch_music({"action": "set_volume", "volume": 55})
    assert res1["volume"] == 55
    assert relay.active_music is not None
    assert relay.active_music.volume == 55

    # 4. AnthropicProvider handles non-dict tool_use.input without crashing
    from providers.anthropic_api import AnthropicProvider

    async def fake_post(_url: str, _headers: dict[str, Any], _payload: dict[str, Any]) -> dict[str, Any]:
        return {"content": [{"type": "tool_use", "id": "tu_1", "name": "set_expression", "input": ["bad"]}]}

    prov = AnthropicProvider(api_key="k", model="claude-3-5-sonnet-latest", http_post=fake_post)
    await prov.send_event_context({"t": "evt", "ev": "PETTED"})
    evt = await prov._queue.get()
    assert evt == ToolCallEvent(call_id="tu_1", name="set_expression", args={})


@pytest.mark.asyncio
async def test_relay_high_audit_regression_fixes(tmp_path: Path) -> None:
    # 1. H10: upsample_16k_to_24k 2:3 ratio
    import struct
    from providers.openai_realtime import upsample_16k_to_24k
    pcm_in = struct.pack("<4h", 0, 300, 600, 900)
    pcm_out, prev = upsample_16k_to_24k(pcm_in)
    assert len(pcm_out) == 6 * 2
    assert prev == 900

    # 2. H11: AnthropicProvider batches multi-tool results into 1 user turn & triggers follow-up reply
    from providers.anthropic_api import AnthropicProvider
    calls = 0

    async def ant_post(_url: str, _headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        nonlocal calls
        calls += 1
        if calls == 1:
            return {
                "content": [
                    {"type": "tool_use", "id": "t1", "name": "set_expression", "input": {"mood": "happy"}},
                    {"type": "tool_use", "id": "t2", "name": "get_device_status", "input": {}},
                ]
            }
        last_msg = payload["messages"][-1]
        assert last_msg["role"] == "user"
        assert len(last_msg["content"]) == 2
        assert {b["tool_use_id"] for b in last_msg["content"]} == {"t1", "t2"}
        return {"content": [{"type": "text", "text": "All done!"}]}

    ap = AnthropicProvider(api_key="k", http_post=ant_post)
    await ap.send_event_context({"t": "evt", "ev": "PETTED"})
    e1 = await ap._queue.get()
    e2 = await ap._queue.get()
    assert isinstance(e1, ToolCallEvent) and isinstance(e2, ToolCallEvent)
    await ap.send_tool_response("t1", "set_expression", {"ok": True})
    assert calls == 1  # waits for both tool results before follow-up
    await ap.send_tool_response("t2", "get_device_status", {"ok": True})
    assert calls == 2
    e3 = await ap._queue.get()
    assert e3 == TextReplyEvent(text="All done!")

    # 3. H12: OpenAICompatProvider follow-up completion & transient error resilience
    from providers.openai_compat import OpenAICompatProvider
    oc_calls = 0

    async def oc_post(_url: str, _headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        nonlocal oc_calls
        oc_calls += 1
        if oc_calls == 1:
            return {
                "choices": [{
                    "message": {
                        "role": "assistant",
                        "content": None,
                        "tool_calls": [{"id": "c1", "function": {"name": "get_device_status", "arguments": "{}"}}],
                    }
                }]
            }
        if oc_calls == 2:
            assert payload["messages"][-1]["role"] == "tool"
            return {"choices": [{"message": {"role": "assistant", "content": "Status good!"}}]}
        raise RuntimeError("transient 502")

    oc = OpenAICompatProvider(api_key="k", http_post=oc_post)
    await oc.send_event_context({"t": "evt", "ev": "PETTED"})
    assert isinstance(await oc._queue.get(), ToolCallEvent)
    await oc.send_tool_response("c1", "get_device_status", {"ok": True})
    assert await oc._queue.get() == TextReplyEvent(text="Status good!")
    hist_len = len(oc._history)
    await oc.send_event_context({"t": "evt", "ev": "PETTED"})
    assert len(oc._history) == hist_len  # failed user turn popped cleanly

    # 4. H15: SSRF & _is_youtube_url checks
    from music import _validate_http_url, _is_youtube_url
    for bad in (
        "http://[::ffff:127.0.0.1]:8080/x",
        "http://2130706433/x",
        "http://127.1/x",
        "http://192.168.1.10/x",
    ):
        with pytest.raises(ValueError):
            _validate_http_url(bad)
    assert not _is_youtube_url("https://evil.example/youtube.com/track")
    assert _is_youtube_url("https://music.youtube.com/watch?v=123")

    # 5. H16: web_ui rejects DNS-rebinding Host header on loopback
    from web_ui import start_web_dashboard
    relay = RelayServer(env_path=tmp_path / ".env")
    relay.grace_ip = "192.168.1.50"
    srv = await start_web_dashboard(relay, "127.0.0.1", 0)
    port = srv.sockets[0].getsockname()[1]
    try:
        r, w = await asyncio.open_connection("127.0.0.1", port)
        w.write(b"GET /api/status HTTP/1.1\r\nHost: attacker.com\r\nConnection: close\r\n\r\n")
        await w.drain()
        resp = await r.read()
        w.close()
        assert b"403 Forbidden" in resp
    finally:
        srv.close()
        await srv.wait_closed()

    # 6. H17: get_device_status reports ok=False when Grace is unreachable
    async def unreachable(_host: str, _m: str, _p: str, _b: Any, _t: float) -> None:
        return None

    relay_off = RelayServer(grace_http_fn=unreachable, env_path=tmp_path / ".env2")
    relay_off.grace_ip = "192.168.1.50"
    st = await relay_off.handle_grace_device_tool("get_device_status", {})
    assert st["ok"] is False


@pytest.mark.asyncio
async def test_provider_tool_round_cap_and_stale_tool_response() -> None:
    from providers.anthropic_api import AnthropicProvider
    from providers.openai_compat import OpenAICompatProvider

    ant_payloads: list[dict[str, Any]] = []

    async def ant_loop(_url: str, _headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        ant_payloads.append(payload)
        return {
            "content": [
                {"type": "tool_use", "id": f"tu_{len(ant_payloads)}", "name": "get_device_status", "input": {}},
            ]
        }

    ap = AnthropicProvider(api_key="k", http_post=ant_loop)
    await ap.send_tool_response("stale_id", "get_device_status", {"ok": True})
    assert len(ap._history) == 0
    assert len(ant_payloads) == 0

    await ap.send_event_context({"t": "evt", "ev": "PETTED"})
    for _ in range(4):
        evt = await ap._queue.get()
        assert isinstance(evt, ToolCallEvent)
        await ap.send_tool_response(evt.call_id, evt.name, {"ok": True})
    assert len(ant_payloads) == 5
    assert "tools" not in ant_payloads[-1]
    assert ap._history[-1]["role"] == "user"  # tool_only round-4 assistant message was stripped

    oc_payloads: list[dict[str, Any]] = []

    async def oc_loop(_url: str, _headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
        oc_payloads.append(payload)
        return {
            "choices": [{
                "message": {
                    "role": "assistant",
                    "content": None,
                    "tool_calls": [{"id": f"tc_{len(oc_payloads)}", "function": {"name": "get_device_status", "arguments": "{}"}}],
                }
            }]
        }

    oc = OpenAICompatProvider(api_key="k", http_post=oc_loop)
    await oc.send_tool_response("stale_id", "get_device_status", {"ok": True})
    assert len(oc._history) == 0
    assert len(oc_payloads) == 0

    await oc.send_event_context({"t": "evt", "ev": "PETTED"})
    for _ in range(4):
        evt = await oc._queue.get()
        assert isinstance(evt, ToolCallEvent)
        await oc.send_tool_response(evt.call_id, evt.name, {"ok": True})
    assert len(oc_payloads) == 5
    assert "tools" not in oc_payloads[-1]
    assert oc._history[-1]["role"] == "tool"  # tool_only round-4 assistant message was stripped


@pytest.mark.asyncio
async def test_handle_client_supersede_and_fallback_stream_cleanup() -> None:
    stopped = 0

    class DummyMusic:
        output_mode = "robot"
        volume = 70
        preferred_service = "auto"
        cookies_browser = ""

        async def stop_robot_stream(self) -> None:
            nonlocal stopped
            stopped += 1

    class DummyWs:
        def __init__(self, fail_recv: bool = False) -> None:
            self.closed_with: tuple[int, str] | None = None
            self.remote_address = ("127.0.0.1", 12345)
            self._fail_recv = fail_recv

        async def close(self, code: int = 1000, reason: str = "") -> None:
            self.closed_with = (code, reason)

        async def send(self, _data: Any) -> None:
            return None

        def __aiter__(self):
            return self

        async def __anext__(self):
            raise StopAsyncIteration

    @asynccontextmanager
    async def failing_factory():
        raise RuntimeError("offline")
        yield  # pragma: no cover

    relay = RelayServer(session_factory=failing_factory)
    relay.active_music = DummyMusic()  # type: ignore[assignment]
    ws1 = DummyWs()
    ws2 = DummyWs()
    relay.active_websocket = ws1  # type: ignore[assignment]

    await relay.handle_client(ws2)  # type: ignore[arg-type]
    assert ws1.closed_with == (1000, "Superseded by new connection")
    assert relay.active_websocket is None
    assert relay.active_music is not None
    assert stopped == 1


@pytest.mark.asyncio
async def test_relay_medium_batch_b_regression_fixes(tmp_path: Path) -> None:
    from web_ui import start_web_dashboard
    from music import MusicController

    # 1. Malformed perf telemetry does not crash _record_incoming_json
    relay = RelayServer(env_path=tmp_path / ".env")
    relay._record_incoming_json({"t": "perf", "vbat": "bad", "heap_total": "x", "heap_used": None, "cpu_pct": "na", "temp_c": "err"})
    assert len(relay.perf_history) == 1

    # 2. MusicController.handle_tool_call handles explicit volume: None
    async def _noop(_pcm: bytes) -> None:
        return None
    mc = MusicController(on_pcm_chunk=_noop, volume=63)
    res, _ = await mc.handle_tool_call({"action": "set_volume", "volume": None}, lambda: 1)
    assert res["volume"] == 63

    # 3. web_ui rejects duplicate Content-Length (400), malformed Host (400), and POST Origin without Host (403)
    srv = await start_web_dashboard(relay, "127.0.0.1", 0)
    port = srv.sockets[0].getsockname()[1]
    try:
        for req, expected in (
            (b"GET /api/status HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 0\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", b"400 Bad Request"),
            (b"GET /api/status HTTP/1.1\r\nHost: [bad\r\nConnection: close\r\n\r\n", b"400 Bad Request"),
            (b"POST /api/command HTTP/1.0\r\nOrigin: https://evil.example\r\nContent-Length: 2\r\n\r\n{}", b"403 Forbidden"),
        ):
            r, w = await asyncio.open_connection("127.0.0.1", port)
            w.write(req)
            await w.drain()
            resp = await r.read()
            w.close()
            assert expected in resp
    finally:
        srv.close()
        await srv.wait_closed()


@pytest.mark.asyncio
async def test_relay_medium_batch_e_regression_fixes(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    from providers.base import TextReplyEvent, ToolCallEvent
    from providers.openai_realtime import OpenAIRealtimeProvider, parse_realtime_message

    # 1. OpenAIRealtimeProvider: audio_transcript.done, error skip, and multi-tool response.create batching
    tr = parse_realtime_message({"type": "response.audio_transcript.done", "transcript": "Hello there!"})
    assert tr == TextReplyEvent(text="Hello there!")

    sent_msgs: list[dict[str, Any]] = []

    class FakeRealtimeWs:
        def __init__(self, msgs: list[str]) -> None:
            self._msgs = msgs

        async def send(self, raw: str) -> None:
            sent_msgs.append(json.loads(raw))

        def __aiter__(self):
            self._iter = iter(self._msgs)
            return self

        async def __anext__(self) -> str:
            try:
                return next(self._iter)
            except StopIteration as exc:
                raise StopAsyncIteration from exc

    ws = FakeRealtimeWs([
        json.dumps({"type": "error", "error": {"message": "minor warning"}}),
        json.dumps({"type": "response.output_item.done", "item": {"type": "function_call", "call_id": "c1", "name": "set_expression", "arguments": "{\"mood\":\"happy\"}"}}),
        json.dumps({"type": "response.output_item.done", "item": {"type": "function_call", "call_id": "c2", "name": "move_treads", "arguments": "{\"left\":10,\"right\":10}"}}),
        json.dumps({"type": "response.done"}),
    ])
    prov = OpenAIRealtimeProvider(ws)
    events = [ev async for ev in prov.receive_events()]
    assert [e.call_id for e in events if isinstance(e, ToolCallEvent)] == ["c1", "c2"]

    await prov.send_tool_response("c1", "set_expression", {"ok": True})
    assert sum(1 for m in sent_msgs if m.get("type") == "response.create") == 0
    await prov.send_tool_response("c2", "move_treads", {"ok": True})
    assert sum(1 for m in sent_msgs if m.get("type") == "response.create") == 1

    # 2. translate_tool_call handles explicit None in move_treads
    cmds = translate_tool_call("move_treads", {"left": None, "right": 50, "duration_ms": None}, lambda: 1)
    assert cmds == [{"t": "cmd", "seq": 1, "op": "drive", "l": 0, "r": 50, "ms": 200}]

    # 3. WakeWordGate._detect safely ignores odd-byte-length PCM chunks
    class DummyOww:
        def predict(self, arr: Any) -> dict[str, float]:
            return {"hey_grace": 0.9 if len(arr) > 0 else 0.0}

    gate = WakeWordGate(enabled=True)
    gate._oww_model = DummyOww()
    assert gate._detect(b"\x01") is False

    # 4. MusicAuthManager.exchange_spotify_code consumes _pending_sp_state on first attempt
    monkeypatch.setenv("SPOTIFY_CLIENT_ID", "sp-id")
    monkeypatch.setenv("SPOTIFY_CLIENT_SECRET", "sp-sec")

    async def fake_post(_url: str, _form: dict[str, str], _hdrs=None):
        return 400, {"error": "invalid_grant"}

    mgr = MusicAuthManager(data_dir=tmp_path, http_post=fake_post)
    mgr.start_spotify_login()
    st = mgr._pending_sp_state
    assert st is not None
    with pytest.raises(ValueError, match="invalid_grant"):
        await mgr.exchange_spotify_code("code1", st)
    assert mgr._pending_sp_state is None
    with pytest.raises(ValueError, match="Invalid Spotify OAuth state"):
        await mgr.exchange_spotify_code("code1", st)
