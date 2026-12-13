"""Zero-dependency asyncio HTTP dashboard for Relay setup and live robot control."""

from __future__ import annotations

import asyncio
import json
import logging
from typing import TYPE_CHECKING, Any

if TYPE_CHECKING:
    from server import RelayServer

logger = logging.getLogger("wannabevector.web")

DASHBOARD_HTML = r"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>WannaBeVector Relay Dashboard</title>
  <style>
    :root {
      color-scheme: dark;
      --bg: #0b0f14;
      --card: #131a22;
      --border: #233040;
      --fg: #e6edf3;
      --muted: #8b9bb0;
      --accent: #00e5ff;
      --ok: #22c55e;
      --warn: #f59e0b;
    }
    * { box-sizing: border-box; }
    body {
      margin: 0;
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      background: var(--bg);
      color: var(--fg);
      padding: 16px;
    }
    .wrap { max-width: 980px; margin: 0 auto; display: grid; gap: 16px; }
    header {
      display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 12px;
      padding: 14px 18px; background: var(--card); border: 1px solid var(--border); border-radius: 12px;
    }
    .title { font-size: 18px; font-weight: 700; display: flex; align-items: center; gap: 10px; }
    .dot { width: 10px; height: 10px; border-radius: 50%; background: var(--warn); display: inline-block; }
    .dot.ok { background: var(--ok); box-shadow: 0 0 8px var(--ok); }
    .badges { display: flex; flex-wrap: wrap; gap: 8px; font-size: 12px; }
    .badge {
      padding: 4px 10px; border-radius: 999px; border: 1px solid var(--border);
      background: rgba(255,255,255,0.03); color: var(--muted);
    }
    .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(300px, 1fr)); gap: 16px; }
    .card {
      background: var(--card); border: 1px solid var(--border); border-radius: 12px;
      padding: 16px; display: flex; flex-direction: column; gap: 12px;
    }
    h2 { margin: 0; font-size: 14px; text-transform: uppercase; letter-spacing: 0.06em; color: var(--muted); }
    .row { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
    button {
      cursor: pointer; border: 1px solid var(--border); background: #1a2430; color: var(--fg);
      padding: 7px 12px; border-radius: 8px; font-size: 13px; font-weight: 500;
    }
    button:hover { border-color: var(--accent); }
    button.primary { background: var(--accent); color: #041016; border-color: transparent; font-weight: 700; }
    button.active { border-color: var(--accent); background: rgba(0,229,255,0.16); color: var(--accent); }
    .swatch { width: 26px; height: 26px; border-radius: 50%; padding: 0; border: 2px solid var(--border); }
    label { display: flex; flex-direction: column; gap: 4px; font-size: 12px; color: var(--muted); width: 100%; }
    input, select {
      background: #0d131a; color: var(--fg); border: 1px solid var(--border);
      border-radius: 8px; padding: 8px 10px; font-size: 13px; width: 100%;
    }
    input[type="color"] { padding: 2px; height: 34px; width: 48px; cursor: pointer; }
    input[type="range"] { padding: 0; }
    .log {
      font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px;
      background: #0b1016; border: 1px solid var(--border); border-radius: 8px;
      padding: 10px; max-height: 150px; overflow-y: auto; color: var(--muted);
    }
    .msg { font-size: 12px; color: var(--accent); min-height: 16px; }
  </style>
</head>
<body>
  <div class="wrap">
    <header>
      <div class="title"><span id="conn-dot" class="dot"></span> WannaBeVector Relay</div>
      <div class="badges">
        <span class="badge" id="b-conn">Disconnected</span>
        <span class="badge" id="b-prov">Provider: —</span>
        <span class="badge" id="b-vbat">VBAT: —</span>
        <span class="badge" id="b-mode">Mode: —</span>
      </div>
    </header>

    <div class="grid">
      <section class="card">
        <h2>Face &amp; Eye Color Studio</h2>
        <div class="row" id="mood-btns"></div>
        <div class="row">
          <span style="font-size:12px;color:var(--muted)">Eye Color:</span>
          <button class="swatch" style="background:#00E5FF" onclick="setColor('#00E5FF')" title="Cyan"></button>
          <button class="swatch" style="background:#00FF66" onclick="setColor('#00FF66')" title="Vector Green"></button>
          <button class="swatch" style="background:#FFB300" onclick="setColor('#FFB300')" title="Amber"></button>
          <button class="swatch" style="background:#C060FF" onclick="setColor('#C060FF')" title="Purple"></button>
          <input id="color-pick" type="color" value="#00E5FF" onchange="setColor(this.value)" />
          <button onclick="sendCmd({op:'stop'})">Stop Treads</button>
        </div>
        <div class="msg" id="face-msg"></div>
      </section>

      <section class="card">
        <h2>AI Provider &amp; API Setup</h2>
        <label>Provider
          <select id="cfg-provider">
            <option value="gemini_live">Gemini Live (Native Audio + Vision)</option>
            <option value="openai_realtime">OpenAI Realtime (Native Audio)</option>
            <option value="openai_compat">OpenAI-Compatible (OpenAI / OpenRouter / Groq / Ollama)</option>
            <option value="anthropic">Anthropic Claude</option>
            <option value="offline">Offline (Local Fallback Only)</option>
          </select>
        </label>
        <label>API Key <span id="key-badge" style="color:var(--ok)"></span>
          <input id="cfg-key" type="password" placeholder="Leave blank to keep existing key" autocomplete="off" />
        </label>
        <label>Base URL (for OpenAI-Compatible / Ollama)
          <input id="cfg-url" type="text" placeholder="https://api.openai.com/v1 or http://localhost:11434/v1" />
        </label>
        <label>Model
          <input id="cfg-model" type="text" placeholder="e.g. gpt-4o-mini, qwen2.5:7b, claude-sonnet-4-20250514" />
        </label>
        <div class="row">
          <button class="primary" onclick="saveConfig()">Save Config (.env)</button>
          <span class="msg" id="cfg-msg"></span>
        </div>
      </section>

      <section class="card">
        <h2>Switchable Music</h2>
        <div class="row">
          <button id="out-robot" onclick="setMusicOutput('robot')">Robot Speaker</button>
          <button id="out-pc" onclick="setMusicOutput('pc')">PC Speakers</button>
          <span style="font-size:12px;color:var(--muted);margin-left:auto">Vol <span id="vol-val">70</span>%</span>
        </div>
        <input id="vol-slider" type="range" min="0" max="100" value="70" onchange="setMusicVol(this.value)" />
        <div class="row">
          <input id="mus-q" type="text" placeholder="Song, artist, or stream URL" style="flex:1;min-width:140px" />
          <select id="mus-src" style="width:120px">
            <option value="auto">Auto</option>
            <option value="youtube">YouTube</option>
            <option value="ytmusic">YT Music</option>
            <option value="spotify">Spotify</option>
            <option value="pandora">Pandora</option>
            <option value="radio">Radio URL</option>
          </select>
        </div>
        <div class="row">
          <button class="primary" onclick="playMusic()">Play</button>
          <button onclick="musicAction('pause')">Pause</button>
          <button onclick="musicAction('previous')">Prev</button>
          <button onclick="musicAction('next')">Next</button>
          <button onclick="musicAction('stop')">Stop</button>
        </div>
        <div class="msg" id="mus-msg"></div>
      </section>

      <section class="card">
        <h2>Live Telemetry &amp; Events</h2>
        <div class="log" id="evt-log">Waiting for Node B telemetry...</div>
      </section>
    </div>
  </div>

  <script>
    const MOODS = ["neutral","happy","curious","listening","speaking","sleepy","startled","angry"];
    const moodBox = document.getElementById("mood-btns");
    MOODS.forEach(m => {
      const b = document.createElement("button");
      b.textContent = m;
      b.id = "m-" + m;
      b.onclick = () => sendCmd({op:"emote", val:m, ms:4000});
      moodBox.appendChild(b);
    });

    async function api(path, body) {
      const opts = body !== undefined
        ? { method: "POST", headers: {"Content-Type":"application/json"}, body: JSON.stringify(body) }
        : { method: "GET" };
      const r = await fetch(path, opts);
      return r.json();
    }

    async function sendCmd(payload) {
      const res = await api("/api/command", payload);
      document.getElementById("face-msg").textContent = res.delivered
        ? "Sent to robot: " + JSON.stringify(res.cmd)
        : "Queued locally (robot offline)";
      refreshStatus();
    }

    function setColor(hex) {
      document.getElementById("color-pick").value = hex;
      sendCmd({op:"color", hex});
    }

    async function loadConfig() {
      const c = await api("/api/config");
      document.getElementById("cfg-provider").value = c.ai_provider || "gemini_live";
      document.getElementById("cfg-url").value = c.ai_base_url || "";
      document.getElementById("cfg-model").value = c.ai_model || "";
      const anyKey = c.gemini_key_set || c.openai_key_set || c.anthropic_key_set || c.ai_key_set;
      document.getElementById("key-badge").textContent = anyKey ? "(configured)" : "(not set)";
    }

    async function saveConfig() {
      const provider = document.getElementById("cfg-provider").value;
      const key = document.getElementById("cfg-key").value.trim();
      const base_url = document.getElementById("cfg-url").value.trim();
      const model = document.getElementById("cfg-model").value.trim();
      const payload = { ai_provider: provider, ai_base_url: base_url, ai_model: model };
      if (key) payload.api_key = key;
      await api("/api/config", payload);
      document.getElementById("cfg-key").value = "";
      document.getElementById("cfg-msg").textContent = "Saved to relay/.env";
      loadConfig();
      refreshStatus();
    }

    async function setMusicOutput(out) {
      const res = await api("/api/music", { action: "set_output", output: out });
      document.getElementById("mus-msg").textContent = "Output -> " + (res.output || out);
      refreshStatus();
    }

    async function setMusicVol(v) {
      document.getElementById("vol-val").textContent = v;
      await api("/api/music", { action: "set_volume", volume: Number(v) });
    }

    async function playMusic() {
      const query = document.getElementById("mus-q").value.trim();
      const source = document.getElementById("mus-src").value;
      const res = await api("/api/music", { action: "play", query, source });
      document.getElementById("mus-msg").textContent = JSON.stringify(res);
    }

    async function musicAction(action) {
      const res = await api("/api/music", { action });
      document.getElementById("mus-msg").textContent = JSON.stringify(res);
    }

    async function refreshStatus() {
      try {
        const s = await api("/api/status");
        document.getElementById("conn-dot").className = s.connected ? "dot ok" : "dot";
        document.getElementById("b-conn").textContent = s.connected ? "Robot Online" : "Waiting for Node B";
        document.getElementById("b-prov").textContent = "AI: " + s.provider;
        const st = s.last_stat || {};
        document.getElementById("b-vbat").textContent = st.vbat !== undefined ? ("VBAT: " + st.vbat + "V") : "VBAT: —";
        document.getElementById("b-mode").textContent = st.mode ? ("Mode: " + st.mode) : "Mode: —";
        MOODS.forEach(m => {
          const el = document.getElementById("m-" + m);
          if (el) el.className = (s.current_mood === m) ? "active" : "";
        });
        document.getElementById("out-robot").className = s.music_output === "robot" ? "active" : "";
        document.getElementById("out-pc").className = s.music_output === "pc" ? "active" : "";
        if (s.recent_events && s.recent_events.length) {
          document.getElementById("evt-log").textContent =
            s.recent_events.slice().reverse().map(e => JSON.stringify(e)).join("\n");
        }
      } catch (e) {}
    }

    loadConfig();
    refreshStatus();
    setInterval(refreshStatus, 2000);
  </script>
</body>
</html>
"""


def _http_response(status: int, reason: str, content_type: str, body: bytes) -> bytes:
    header = (
        f"HTTP/1.1 {status} {reason}\r\n"
        f"Content-Type: {content_type}\r\n"
        f"Content-Length: {len(body)}\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n"
        "\r\n"
    ).encode("ascii")
    return header + body


def _json_response(status: int, reason: str, data: Any) -> bytes:
    return _http_response(
        status,
        reason,
        "application/json; charset=utf-8",
        json.dumps(data).encode("utf-8"),
    )


async def _handle_http_client(
    relay: RelayServer,
    reader: asyncio.StreamReader,
    writer: asyncio.StreamWriter,
) -> None:
    try:
        raw_head = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), timeout=5.0)
        lines = raw_head.decode("utf-8", errors="replace").split("\r\n")
        if not lines or not lines[0]:
            return
        parts = lines[0].split(" ")
        if len(parts) < 2:
            return
        method = parts[0].upper()
        path = parts[1].split("?", 1)[0]

        content_length = 0
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                if k.strip().lower() == "content-length":
                    content_length = max(0, min(65536, int(v.strip())))

        body_bytes = b""
        if content_length > 0:
            body_bytes = await asyncio.wait_for(reader.readexactly(content_length), timeout=5.0)

        if method == "GET" and path == "/":
            writer.write(_http_response(200, "OK", "text/html; charset=utf-8", DASHBOARD_HTML.encode("utf-8")))
        elif method == "GET" and path == "/api/status":
            writer.write(_json_response(200, "OK", relay.get_status()))
        elif method == "GET" and path == "/api/config":
            writer.write(_json_response(200, "OK", relay.get_masked_config()))
        elif method == "POST" and path in ("/api/config", "/api/command", "/api/music"):
            try:
                payload = json.loads(body_bytes.decode("utf-8") or "{}")
            except json.JSONDecodeError:
                writer.write(_json_response(400, "Bad Request", {"error": "Invalid JSON"}))
                await writer.drain()
                return

            if path == "/api/config":
                writer.write(_json_response(200, "OK", relay.update_config(payload)))
            elif path == "/api/command":
                try:
                    writer.write(_json_response(200, "OK", await relay.dispatch_command(payload)))
                except ValueError as err:
                    writer.write(_json_response(400, "Bad Request", {"error": str(err)}))
            else:
                writer.write(_json_response(200, "OK", await relay.dispatch_music(payload)))
        else:
            writer.write(_json_response(404, "Not Found", {"error": "Not found"}))

        await writer.drain()
    except (asyncio.IncompleteReadError, asyncio.TimeoutError, ConnectionResetError):
        pass
    except Exception as exc:
        logger.warning("Web dashboard HTTP error: %s", exc)
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except Exception:
            pass


async def start_web_dashboard(
    relay: RelayServer,
    host: str = "0.0.0.0",
    port: int = 8080,
) -> asyncio.Server:
    """Start the asyncio HTTP web dashboard server."""
    server = await asyncio.start_server(
        lambda r, w: _handle_http_client(relay, r, w),
        host,
        port,
    )
    return server
