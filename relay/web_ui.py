"""Zero-dependency asyncio HTTP dashboard for Relay setup and live robot control."""

from __future__ import annotations

import asyncio
import json
import logging
import urllib.parse
from typing import TYPE_CHECKING, Any

from music import ALLOWED_COOKIE_BROWSERS

if TYPE_CHECKING:
    from server import RelayServer

logger = logging.getLogger("grace.web")

DASHBOARD_HTML = r"""<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1" />
  <title>Grace Companion</title>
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
      font-size: 14px;
      line-height: 1.45;
    }
    .wrap { max-width: 600px; margin: 0 auto; display: grid; gap: 14px; }
    header {
      display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 10px;
      padding: 14px 16px; background: var(--card); border: 1px solid var(--border); border-radius: 14px;
    }
    .title { font-size: 18px; font-weight: 700; display: flex; align-items: center; gap: 10px; }
    .dot { width: 10px; height: 10px; border-radius: 50%; background: var(--warn); display: inline-block; }
    .dot.ok { background: var(--ok); box-shadow: 0 0 8px var(--ok); }
    .badges { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; font-size: 12px; }
    .badge {
      padding: 4px 10px; border-radius: 999px; border: 1px solid var(--border);
      background: rgba(255,255,255,0.03); color: var(--muted);
    }
    .card {
      background: var(--card); border: 1px solid var(--border); border-radius: 14px;
      padding: 16px; display: flex; flex-direction: column; gap: 12px;
    }
    h1, h2 { margin: 0; }
    h2 { font-size: 17px; font-weight: 700; color: var(--fg); }
    .sub { font-size: 12px; color: var(--muted); margin: 0; }
    .row { display: flex; flex-wrap: wrap; gap: 8px; align-items: center; }
    .between { display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center; gap: 10px; }
    .cards2 { display: grid; gap: 8px; }
    .choice {
      text-align: left; padding: 12px 14px; border-radius: 12px; border: 1px solid var(--border);
      background: #0d131a; color: var(--fg); cursor: pointer; display: flex; flex-direction: column; gap: 3px;
    }
    .choice:hover { border-color: var(--accent); }
    .choice.sel { border-color: var(--accent); background: rgba(0,229,255,0.12); }
    .choice strong { font-size: 14px; }
    .choice span { font-size: 12px; color: var(--muted); }
    button {
      cursor: pointer; border: 1px solid var(--border); background: #1a2430; color: var(--fg);
      padding: 8px 14px; border-radius: 10px; font-size: 13px; font-weight: 500;
    }
    button:hover { border-color: var(--accent); }
    button.primary { background: var(--accent); color: #041016; border-color: transparent; font-weight: 700; }
    button.active { border-color: var(--accent); background: rgba(0,229,255,0.16); color: var(--accent); }
    .swatch { width: 34px; height: 34px; border-radius: 50%; padding: 0; border: 2px solid var(--border); }
    label { display: flex; flex-direction: column; gap: 5px; font-size: 12px; color: var(--muted); width: 100%; }
    input, select {
      background: #0d131a; color: var(--fg); border: 1px solid var(--border);
      border-radius: 10px; padding: 9px 12px; font-size: 13px; width: 100%;
    }
    input[type="color"] { padding: 2px; height: 36px; width: 52px; cursor: pointer; }
    .cpill {
      display: inline-flex; flex-direction: row; align-items: center; gap: 7px; cursor: pointer;
      border: 1px solid var(--border); background: #1a2430; color: var(--fg);
      padding: 6px 12px; border-radius: 999px; font-size: 12px; width: auto; position: relative;
    }
    .cpill:hover { border-color: var(--accent); }
    .cdot { width: 14px; height: 14px; border-radius: 50%; border: 1px solid rgba(255,255,255,0.35); display: inline-block; }
    .cpill input[type="color"] { position: absolute; opacity: 0; width: 0; height: 0; padding: 0; border: 0; }
    .batw { display: inline-flex; align-items: center; gap: 6px; }
    .bat { width: 24px; height: 12px; border: 1.5px solid var(--muted); border-radius: 3px; padding: 1.5px; position: relative; display: inline-flex; align-items: center; }
    .bat::after { content: ""; position: absolute; right: -4px; top: 2px; width: 2.5px; height: 5px; background: var(--muted); border-radius: 0 1px 1px 0; }
    .bf { height: 100%; border-radius: 1px; background: var(--ok); transition: width 0.3s; }
    input[type="range"] { padding: 0; }
    .steps { display: flex; align-items: center; gap: 8px; }
    .step-pill {
      padding: 4px 10px; border-radius: 999px; font-size: 12px; border: 1px solid var(--border); color: var(--muted);
    }
    .step-pill.cur { border-color: var(--accent); color: var(--accent); background: rgba(0,229,255,0.1); }
    .step-pill.done { border-color: var(--ok); color: var(--ok); }
    .recap {
      background: #0d131a; border: 1px solid var(--border); border-radius: 12px; padding: 14px;
      display: grid; gap: 8px; font-size: 13px;
    }
    .recap-row { display: flex; justify-content: space-between; gap: 10px; }
    .recap-row span:first-child { color: var(--muted); }
    .log {
      font-family: ui-monospace, SFMono-Regular, Menlo, monospace; font-size: 12px;
      background: #0b1016; border: 1px solid var(--border); border-radius: 10px;
      padding: 10px; max-height: 140px; overflow-y: auto; color: var(--muted);
    }
    details { border: 1px solid var(--border); border-radius: 10px; padding: 10px 12px; background: #0d131a; }
    summary { cursor: pointer; font-size: 12px; color: var(--muted); font-weight: 600; }
    .perf-grid { display: grid; grid-template-columns: repeat(2, minmax(0, 1fr)); gap: 10px; }
    @media (max-width: 500px) { .perf-grid { grid-template-columns: 1fr; } }
    .perf-card {
      background: #0b1016; border: 1px solid var(--border); border-radius: 10px;
      padding: 10px 12px; display: grid; gap: 6px;
    }
    .perf-val { font-size: 18px; font-weight: 700; color: var(--fg); }
    .pbar { width: 100%; height: 6px; border-radius: 999px; background: #1a2430; overflow: hidden; }
    .pbar > span { display: block; height: 100%; border-radius: 999px; background: var(--accent); transition: width 0.3s; }
    .spark { width: 100%; height: 28px; display: block; }
    .msg { font-size: 12px; color: var(--accent); min-height: 16px; }
    .hidden { display: none !important; }
  </style>
</head>
<body>
  <div class="wrap">
    <header>
      <div class="title"><span id="conn-dot" class="dot"></span> Grace</div>
      <div class="badges">
        <span class="badge" id="b-conn">Waiting for robot</span>
        <span class="badge batw" id="b-vbat"><span class="bat"><span id="bf" class="bf" style="width:0%"></span></span><span id="bat-txt">—</span></span>
        <button id="view-toggle" onclick="toggleView()">Setup Wizard</button>
      </div>
    </header>

    <section class="card">
      <div class="between">
        <h2>Connect to Grace</h2>
        <span class="badge" id="conn-mode-badge">Not Connected</span>
      </div>
      <div class="row">
        <input id="grace-ip" type="text" placeholder="Grace's IP (e.g. 192.168.10.18)" style="flex:1;min-width:170px" />
        <button class="primary" onclick="connectGrace()">Connect &amp; Pair</button>
        <button onclick="discoverGrace()">Auto-Find Grace</button>
      </div>
      <div class="between sub">
        <span>This PC's IP (for Grace Setup): <strong id="pc-ip" style="color:var(--fg)">—</strong></span>
        <button onclick="copyPcIp()" style="padding:4px 10px;font-size:12px">Copy PC IP</button>
      </div>
      <div class="msg" id="conn-msg"></div>
    </section>

    <!-- GUIDED STEP-BY-STEP SETUP WIZARD -->
    <section id="wizard-view" class="card hidden">
      <div class="between">
        <span id="wiz-counter" class="badge">Step 1 of 4</span>
        <span id="wiz-title" class="sub">Pick Your Look</span>
      </div>

      <!-- Step 1: Eyes -->
      <div id="wstep-1" class="card" style="padding:0;border:none;background:transparent">
        <h2>1. Pick Your Robot's Look</h2>
        <p class="sub">Tap a color or mood to see Grace react live on its screen.</p>
        <div class="row">
          <button class="swatch" style="background:#00E5FF" onclick="setColor('#00E5FF')" title="Cyan"></button>
          <button class="swatch" style="background:#00FF66" onclick="setColor('#00FF66')" title="Emerald Green"></button>
          <button class="swatch" style="background:#FFB300" onclick="setColor('#FFB300')" title="Amber"></button>
          <button class="swatch" style="background:#C060FF" onclick="setColor('#C060FF')" title="Purple"></button>
          <label class="cpill"><span class="cdot" id="cdot-w" style="background:#00E5FF"></span><span>Custom Color</span><input id="wiz-color" type="color" value="#00E5FF" onchange="setColor(this.value)" /></label>
        </div>
        <div class="row" id="wiz-mood-btns"></div>
      </div>

      <!-- Step 2: AI Assistant -->
      <div id="wstep-2" class="card hidden" style="padding:0;border:none;background:transparent">
        <h2>2. Choose Your AI Assistant</h2>
        <p class="sub">Pick who Grace talks with. You can change this anytime.</p>
        <div class="cards2" id="ai-cards">
          <button class="choice sel" data-prov="gemini_live" onclick="pickAiCard('gemini_live')">
            <strong>Google Gemini (Recommended)</strong>
            <span>Natural voice + camera vision</span>
          </button>
          <button class="choice" data-prov="openai_realtime" onclick="pickAiCard('openai_realtime')">
            <strong>OpenAI (ChatGPT Voice)</strong>
            <span>Fast conversational voice</span>
          </button>
          <button class="choice" data-prov="anthropic" onclick="pickAiCard('anthropic')">
            <strong>Anthropic Claude</strong>
            <span>Thoughtful chat &amp; personality</span>
          </button>
          <button class="choice" data-prov="offline" onclick="pickAiCard('offline')">
            <strong>Offline Pet Mode</strong>
            <span>No account needed (local reactions)</span>
          </button>
        </div>
        <div id="wiz-key-wrap">
          <label>Paste API Key <span id="key-badge" style="color:var(--ok)"></span>
            <input id="cfg-key" type="password" placeholder="Paste your API key (saved safely in relay/.env)" autocomplete="off" />
          </label>
          <p class="sub" id="ai-hint">Get a free Gemini key in Google AI Studio (aistudio.google.com).</p>
        </div>
        <details>
          <summary>Advanced options (Custom AI / Local Ollama / Model)</summary>
          <div style="display:grid;gap:10px;margin-top:10px">
            <label>Provider Mode
              <select id="cfg-provider" onchange="onProvSelectChange()">
                <option value="gemini_live">Gemini Live (Native Audio + Vision)</option>
                <option value="openai_realtime">OpenAI Realtime (Native Audio)</option>
                <option value="openai_compat">OpenAI-Compatible (OpenRouter / Groq / Ollama)</option>
                <option value="anthropic">Anthropic Claude</option>
                <option value="offline">Offline (Local Fallback Only)</option>
              </select>
            </label>
            <label>Custom Base URL (only for Ollama / OpenRouter / Groq)
              <input id="cfg-url" type="text" placeholder="http://localhost:11434/v1" />
            </label>
            <label>Model Override (optional)
              <input id="cfg-model" type="text" placeholder="Leave blank for recommended default" />
            </label>
          </div>
        </details>
      </div>

      <!-- Step 3: Music Account -->
      <div id="wstep-3" class="card hidden" style="padding:0;border:none;background:transparent">
        <h2>3. Connect Your Music</h2>
        <p class="sub">Sign in happens through your browser — never enter your Google or Spotify password here.</p>
        <div class="cards2" id="mus-cards">
          <button class="choice sel" data-svc="ytmusic" onclick="pickMusicCard('ytmusic')">
            <strong>YouTube Premium / YT Music</strong>
            <span>Source: music.youtube.com &middot; Ad-free with Premium (free tier may include ads on PC)</span>
          </button>
          <button class="choice" data-svc="spotify" onclick="pickMusicCard('spotify')">
            <strong>Spotify</strong>
            <span>Source: open.spotify.com &middot; Ad-free with Premium; ads &amp; shuffle limits on Free</span>
          </button>
          <button class="choice" data-svc="pandora" onclick="pickMusicCard('pandora')">
            <strong>Pandora</strong>
            <span>Source: pandora.com (PC browser) &middot; Ads occur on Pandora Free; Plus/Premium removes ads</span>
          </button>
          <button class="choice" data-svc="auto" onclick="pickMusicCard('auto')">
            <strong>Free Radio / Skip</strong>
            <span>Source: somafm.com (100% ad-free radio) or free YouTube search (ads may occur on PC)</span>
          </button>
          <button class="choice" data-svc="bluetooth" onclick="pickMusicCard('bluetooth')">
            <strong>Bluetooth from Phone (Phone &rarr; Grace)</strong>
            <span>Stream from your phone via Grace-Audio &middot; Ads depend on your phone's music plan</span>
          </button>
        </div>

        <div id="yt-auth-box" class="recap">
          <div class="between">
            <div style="font-weight:600">YouTube Music Account</div>
            <span id="yt-auth-badge" class="badge">Not signed in</span>
          </div>
          <span class="sub">Pick your browser to open YouTube Music and sign in (no API keys needed):</span>
          <div class="row" id="browser-btns">
            <button class="primary" onclick="pickBrowser('chrome', true)" data-br="chrome">Sign in with Chrome</button>
            <button onclick="pickBrowser('edge', true)" data-br="edge">Edge</button>
            <button onclick="pickBrowser('firefox', true)" data-br="firefox">Firefox</button>
            <button onclick="pickBrowser('brave', true)" data-br="brave">Brave</button>
            <button onclick="pickBrowser('', true)" data-br="">None (Free YT)</button>
          </div>
          <a href="https://music.youtube.com" target="_blank" rel="noopener" style="color:var(--accent);font-size:12px">Open YouTube Music manually &#8599;</a>
          <details>
            <summary>Advanced: TV Device Code Sign-In (requires Google Cloud OAuth key)</summary>
            <div style="display:grid;gap:8px;margin-top:8px">
              <div id="yt-signed-out" class="row">
                <button onclick="startYtLogin()">Sign in with YouTube Music</button>
                <span class="sub">TV-style sign-in at google.com/device</span>
              </div>
              <div id="yt-pending" class="hidden" style="display:grid;gap:8px">
                <div class="between">
                  <span class="sub">Enter this code at <a id="yt-dev-link" href="https://www.google.com/device" target="_blank" style="color:var(--accent)">google.com/device</a>:</span>
                  <strong id="yt-code" style="font-size:16px;letter-spacing:2px;color:var(--accent)">—</strong>
                </div>
                <span class="sub" id="yt-poll-msg">Waiting for approval on your phone or browser...</span>
              </div>
              <div id="yt-signed-in" class="hidden between">
                <span style="color:var(--ok);font-weight:600">Signed in &middot; YouTube Music</span>
                <button onclick="disconnectMusicAuth('ytmusic')">Sign Out</button>
              </div>
              <details>
                <summary>First-time Google App Key (only if not in .env)</summary>
                <div style="display:grid;gap:8px;margin-top:8px">
                  <input id="yt-cid" placeholder="YTMUSIC_CLIENT_ID" />
                  <input id="yt-csec" type="password" placeholder="YTMUSIC_CLIENT_SECRET" />
                </div>
              </details>
            </div>
          </details>
          <div class="row" style="margin-top:4px">
            <span class="sub">Play music on:</span>
            <button id="w-out-robot" onclick="pickWizOutput('robot')">Grace's Speaker</button>
            <button id="w-out-pc" onclick="pickWizOutput('pc')">PC Speakers</button>
          </div>
        </div>
        <div id="sp-auth-box" class="recap hidden">
          <div class="between">
            <div style="font-weight:600">Spotify Account</div>
            <span id="sp-auth-badge" class="badge">Not signed in</span>
          </div>
          <div id="sp-signed-out" class="row">
            <button class="primary" onclick="startSpLogin()">Sign in with Spotify</button>
            <span class="sub">Opens official Spotify OAuth page &middot; Plays on PC speakers</span>
          </div>
          <div id="sp-signed-in" class="hidden between">
            <span style="color:var(--ok);font-weight:600">Signed in &middot; Spotify</span>
            <button onclick="disconnectMusicAuth('spotify')">Sign Out</button>
          </div>
          <details>
            <summary>First-time Spotify App Key (only if not in .env)</summary>
            <div style="display:grid;gap:8px;margin-top:8px">
              <input id="sp-cid" placeholder="SPOTIFY_CLIENT_ID" />
              <input id="sp-csec" type="password" placeholder="SPOTIFY_CLIENT_SECRET" />
            </div>
          </details>
        </div>
        <div id="pc-music-note" class="recap hidden">
          <div style="font-weight:600">Pandora via PC browser</div>
          <p class="sub">Source: pandora.com. Opens in your signed-in PC browser and uses Play/Pause/Skip media keys. Ads occur on free Pandora accounts.</p>
        </div>
        <div id="bt-music-note" class="recap hidden">
          <div style="font-weight:600">Stream straight from your phone</div>
          <p class="sub">Pair your phone with <strong>Grace-Audio</strong> in Bluetooth settings to play YouTube Premium, Spotify, or Apple Music directly to Grace — no PC needed.</p>
        </div>
        <div class="msg" id="auth-msg"></div>
      </div>

      <!-- Step 4: Finish -->
      <div id="wstep-4" class="card hidden" style="padding:0;border:none;background:transparent">
        <h2>4. All Set!</h2>
        <p class="sub">Review your choices, then click Save &amp; Start.</p>
        <div class="recap">
          <div class="recap-row"><span>Eye Color</span><strong id="recap-color">#00E5FF</strong></div>
          <div class="recap-row"><span>AI Assistant</span><strong id="recap-ai">Google Gemini</strong></div>
          <div class="recap-row"><span>Music Service</span><strong id="recap-music">YouTube Premium</strong></div>
          <div class="recap-row"><span>Default Speaker</span><strong id="recap-speaker">Grace's Speaker</strong></div>
        </div>
        <div class="msg" id="cfg-msg"></div>
      </div>

      <div class="between">
        <button id="wiz-back" onclick="wizStep(-1)">Back</button>
        <div class="row">
          <button id="wiz-next" class="primary" onclick="wizStep(1)">Next</button>
          <button id="wiz-finish" class="primary hidden" onclick="finishSetup()">Save &amp; Start Using Grace</button>
        </div>
      </div>
    </section>

    <!-- EVERYDAY HOME VIEW -->
    <div id="home-view" class="hidden" style="display:grid;gap:16px">
      <section class="card">
        <div class="between">
          <h2>Mood &amp; Eyes</h2>
          <div class="row">
            <button class="swatch" style="background:#00E5FF" onclick="setColor('#00E5FF')" title="Cyan"></button>
            <button class="swatch" style="background:#00FF66" onclick="setColor('#00FF66')" title="Emerald Green"></button>
            <button class="swatch" style="background:#FFB300" onclick="setColor('#FFB300')" title="Amber"></button>
            <button class="swatch" style="background:#C060FF" onclick="setColor('#C060FF')" title="Purple"></button>
            <label class="cpill"><span class="cdot" id="cdot-h" style="background:#00E5FF"></span><span>Custom Color</span><input id="color-pick" type="color" value="#00E5FF" onchange="setColor(this.value)" /></label>
          </div>
        </div>
        <div class="row" id="mood-btns"></div>
        <div class="msg" id="face-msg"></div>
      </section>

      <section class="card">
        <div class="between">
          <h2>Music</h2>
          <span class="badge" id="mus-acct-badge">YouTube Music</span>
        </div>
        <div class="row">
          <input id="mus-q" type="text" placeholder="What would you like to hear?" style="flex:1;min-width:170px" />
          <select id="mus-src" style="width:140px">
            <option value="auto">Default</option>
            <option value="ytmusic">YT Music</option>
            <option value="youtube">YouTube</option>
            <option value="spotify">Spotify</option>
            <option value="pandora">Pandora</option>
            <option value="radio">Radio URL</option>
          </select>
          <button class="primary" onclick="playMusic()">Play</button>
        </div>
        <div class="row">
          <button onclick="musicAction('previous')">Prev</button>
          <button onclick="musicAction('pause')">Pause</button>
          <button onclick="musicAction('next')">Next</button>
          <button onclick="musicAction('stop')">Stop</button>
          <span style="margin-left:auto" class="sub">Vol <span id="vol-val">70</span>%</span>
        </div>
        <input id="vol-slider" type="range" min="0" max="100" value="70" onchange="setMusicVol(this.value)" />
        <div class="row">
          <span class="sub">Speaker:</span>
          <button id="out-robot" onclick="setMusicOutput('robot')">Grace Speaker</button>
          <button id="out-pc" onclick="setMusicOutput('pc')">PC Speakers</button>
        </div>
        <div class="msg" id="mus-msg"></div>
      </section>

      <section class="card">
        <div class="between">
          <h2>Wake Word ("Hey Grace")</h2>
          <span class="badge" id="ww-badge">Always Listening</span>
        </div>
        <div class="row">
          <button id="ww-toggle" onclick="toggleWakeWord()">Enable "Hey Grace" Gate</button>
          <input id="ww-phrase" type="text" value="Hey Grace" placeholder="Wake phrase" style="flex:1;min-width:130px" onchange="saveWakePhrase()" />
          <button class="primary" onclick="wakeGraceNow()">Wake Grace</button>
        </div>
        <div class="msg" id="ww-msg"></div>
      </section>

      <details id="adv-details">
        <summary>Advanced &amp; Diagnostics</summary>
        <div style="display:grid;gap:12px;margin-top:10px">
          <div class="between">
            <span class="sub" id="b-prov">AI: —</span>
            <button onclick="sendCmd({op:'stop'})">Emergency Stop Treads</button>
          </div>

          <div id="perf-panel" style="display:grid;gap:10px;border-top:1px solid var(--border);padding-top:10px">
            <div class="between">
              <strong style="font-size:13px">ESP32 Performance (Task Manager)</strong>
              <span class="row" style="gap:6px">
                <span class="badge" id="perf-chip">—</span>
                <span class="badge" id="perf-src">Offline</span>
              </span>
            </div>
            <div class="perf-grid">
              <div class="perf-card">
                <div class="between"><span class="sub">CPU</span><span class="sub" id="perf-cores">C0 — / C1 —</span></div>
                <div class="between"><span class="perf-val" id="perf-cpu">—%</span><span class="sub" id="perf-fps">FPS: —</span></div>
                <div class="pbar"><span id="perf-cpu-bar" style="width:0%"></span></div>
                <svg class="spark" viewBox="0 0 120 28" preserveAspectRatio="none"><polyline id="spark-cpu" fill="none" stroke="#00e5ff" stroke-width="1.8" points=""/></svg>
              </div>
              <div class="perf-card">
                <div class="between"><span class="sub">RAM (SRAM)</span><span class="sub" id="perf-ram-min">Min Free: —</span></div>
                <div class="perf-val" id="perf-ram">—</div>
                <div class="pbar"><span id="perf-ram-bar" style="width:0%;background:var(--ok)"></span></div>
                <span class="sub" id="perf-ram-pct">—% used</span>
              </div>
              <div class="perf-card">
                <div class="between"><span class="sub">PSRAM</span><span class="sub" id="perf-psram-pct">—%</span></div>
                <div class="perf-val" id="perf-psram">—</div>
                <div class="pbar"><span id="perf-psram-bar" style="width:0%;background:#a855f7"></span></div>
                <span class="sub">Octal PSRAM</span>
              </div>
              <div class="perf-card">
                <div class="between"><span class="sub">Chip Temp</span><span class="sub" id="perf-temp-f">— &deg;F</span></div>
                <div class="perf-val" id="perf-temp">— &deg;C</div>
                <div class="pbar"><span id="perf-temp-bar" style="width:0%;background:var(--ok)"></span></div>
                <svg class="spark" viewBox="0 0 120 28" preserveAspectRatio="none"><polyline id="spark-temp" fill="none" stroke="#f59e0b" stroke-width="1.8" points=""/></svg>
              </div>
            </div>
            <div class="between sub" id="perf-meta">
              <span id="perf-flash">Flash: —</span>
              <span id="perf-rssi">Wi-Fi: —</span>
              <span id="perf-tasks">Tasks: —</span>
              <span id="perf-up">Uptime: —</span>
            </div>
          </div>

          <div id="grace-extras" style="display:grid;gap:10px;border-top:1px solid var(--border);padding-top:10px">
            <div class="between">
              <strong style="font-size:13px">Grace On-Device Controls (Power, Display, Memory &amp; Backup)</strong>
              <button onclick="loadGraceExtras()">Sync</button>
            </div>
            <div class="row" style="gap:6px">
              <span class="sub">Power:</span>
              <button id="gpwr-performance" onclick="setGracePower('performance')">Performance</button>
              <button id="gpwr-balanced" onclick="setGracePower('balanced')">Balanced</button>
              <button id="gpwr-battery_saver" onclick="setGracePower('battery_saver')">Battery Saver</button>
              <label class="sub" style="display:flex;align-items:center;gap:4px;cursor:pointer">
                <input id="gpwr-auto20" type="checkbox" onchange="setGraceAuto20(this.checked)" /> Auto &le;20%
              </label>
            </div>
            <div class="row" style="gap:6px">
              <span class="sub">Subtitles:</span>
              <button id="gspd-slow" onclick="setGraceReadSpd('slow')">Slow</button>
              <button id="gspd-normal" onclick="setGraceReadSpd('normal')">Normal</button>
              <button id="gspd-fast" onclick="setGraceReadSpd('fast')">Fast</button>
              <label class="sub" style="display:flex;align-items:center;gap:4px;cursor:pointer">
                <input id="gdclk-cb" type="checkbox" onchange="setGraceDeskClk(this.checked)" /> Desk Clock
              </label>
            </div>
            <div class="row" style="gap:6px">
              <input id="gmem-k" placeholder="Memory key" style="flex:1" />
              <input id="gmem-v" placeholder="Memory value" style="flex:1" />
              <button onclick="saveGraceMem()">Save</button>
            </div>
            <div id="gmem-list" class="sub">Connect Grace and tap Sync to view NVS memories.</div>
            <div class="row" style="gap:6px">
              <input id="gcron-sec" type="number" min="1" placeholder="Sec" style="width:70px" />
              <input id="gcron-msg" placeholder="Timer reminder" style="flex:1" />
              <button onclick="addGraceTimer()">+ Timer</button>
            </div>
            <div class="row" style="gap:6px">
              <input id="gcron-hm" placeholder="HH:MM" style="width:70px" />
              <input id="gcron-dmsg" placeholder="Daily reminder" style="flex:1" />
              <button onclick="addGraceDaily()">+ Daily</button>
            </div>
            <div id="gcron-list" class="sub">No schedules loaded.</div>
            <div class="row" style="gap:6px">
              <button onclick="downloadGraceBackup()">Download Backup (.json)</button>
              <input id="gbak-file" type="file" accept=".json" style="display:none" onchange="restoreGraceBackup(this)" />
              <button onclick="document.getElementById('gbak-file').click()">Restore Backup</button>
              <a id="g-ota-link" href="#" target="_blank" rel="noopener" style="color:var(--accent);font-size:12px">Open Grace OTA Page &#8599;</a>
            </div>
            <div id="gextra-msg" class="sub"></div>
          </div>

          <div class="log" id="evt-log">Waiting for Node B telemetry...</div>
        </div>
      </details>
    </div>
  </div>

  <script>
    const MOODS = ["neutral","happy","excited","love","curious","confused","listening","speaking","sleepy","sad","frustrated","hungry","startled","angry"];
    const AI_HINTS = {
      gemini_live: "Get a free Gemini key in Google AI Studio (aistudio.google.com).",
      openai_realtime: "Create an API key in your OpenAI Platform dashboard.",
      anthropic: "Create an API key in console.anthropic.com.",
      openai_compat: "Enter your provider API key (or leave blank for local Ollama).",
      offline: ""
    };

    let curStep = 1;
    let inWizard = false;
    let selColor = "#00E5FF";
    let selMusicSvc = "ytmusic";
    let selBrowser = "chrome";
    let selOut = "robot";
    let ytSignedIn = false;
    let spSignedIn = false;

    const moodBtns = [];
    ["mood-btns", "wiz-mood-btns"].forEach(id => {
      const box = document.getElementById(id);
      MOODS.forEach(m => {
        const b = document.createElement("button");
        b.textContent = m;
        b.style.textTransform = "capitalize";
        b.onclick = () => sendCmd({op:"emote", val:m, ms:4000});
        box.appendChild(b);
        moodBtns.push({ btn: b, mood: m });
      });
    });

    async function api(path, body) {
      const opts = body !== undefined
        ? { method: "POST", headers: {"Content-Type":"application/json"}, body: JSON.stringify(body) }
        : { method: "GET" };
      const r = await fetch(path, opts);
      return r.json();
    }

    function showView(wizard) {
      inWizard = wizard;
      document.getElementById("wizard-view").classList.toggle("hidden", !wizard);
      document.getElementById("home-view").classList.toggle("hidden", wizard);
      document.getElementById("view-toggle").textContent = wizard ? "Exit to Home" : "Setup Wizard";
      if (wizard) renderWizardStep();
    }

    function toggleView() {
      showView(!inWizard);
    }

    function renderWizardStep() {
      const titles = ["Pick Your Look", "Robot Brain", "Connect Music", "Ready!"];
      for (let i = 1; i <= 4; i++) {
        document.getElementById("wstep-" + i).classList.toggle("hidden", i !== curStep);
      }
      document.getElementById("wiz-counter").textContent = "Step " + curStep + " of 4";
      document.getElementById("wiz-title").textContent = titles[curStep - 1];
      document.getElementById("wiz-back").classList.toggle("hidden", curStep === 1);
      document.getElementById("wiz-next").classList.toggle("hidden", curStep === 4);
      document.getElementById("wiz-finish").classList.toggle("hidden", curStep !== 4);
      if (curStep === 4) updateRecap();
    }

    function wizStep(delta) {
      curStep = Math.max(1, Math.min(4, curStep + delta));
      renderWizardStep();
    }

    function pickAiCard(prov) {
      document.getElementById("cfg-provider").value = prov;
      onProvSelectChange(true);
    }

    function onProvSelectChange(fromUser) {
      const prov = document.getElementById("cfg-provider").value;
      document.querySelectorAll("#ai-cards .choice").forEach(c => {
        c.classList.toggle("sel", c.dataset.prov === prov);
      });
      if (fromUser) {
        document.getElementById("cfg-model").value = "";
        if (prov !== "openai_compat") {
          document.getElementById("cfg-url").value = "";
        }
      }
      document.getElementById("wiz-key-wrap").classList.toggle("hidden", prov === "offline");
      document.getElementById("ai-hint").textContent = AI_HINTS[prov] || "";
    }

    function pickMusicCard(svc) {
      selMusicSvc = svc;
      document.querySelectorAll("#mus-cards .choice").forEach(c => {
        c.classList.toggle("sel", c.dataset.svc === svc);
      });
      const isYt = svc === "ytmusic" || svc === "youtube";
      document.getElementById("yt-auth-box").classList.toggle("hidden", !isYt);
      document.getElementById("sp-auth-box").classList.toggle("hidden", svc !== "spotify");
      document.getElementById("pc-music-note").classList.toggle("hidden", svc !== "pandora");
      document.getElementById("bt-music-note").classList.toggle("hidden", svc !== "bluetooth");
      if (svc === "spotify" || svc === "pandora") pickWizOutput("pc");
    }

    function updateYtAuthBadge() {
      const b = document.getElementById("yt-auth-badge");
      if (!b) return;
      b.textContent = ytSignedIn
        ? "Signed in"
        : (selBrowser ? ("Connected via " + selBrowser[0].toUpperCase() + selBrowser.slice(1)) : "Not signed in");
    }

    async function pickBrowser(br, userClick = false) {
      selBrowser = br;
      document.querySelectorAll("#browser-btns button").forEach(b => {
        b.className = (b.dataset.br === br) ? "active" : "";
      });
      updateYtAuthBadge();
      if (userClick) {
        if (br) window.open("https://music.youtube.com", "_blank", "noopener");
        const res = await api("/api/music/auth/browser/connect", { browser: br });
        document.getElementById("auth-msg").textContent = res.message || res.error || "";
        refreshStatus();
      }
    }

    function pickWizOutput(out) {
      selOut = out;
      document.getElementById("w-out-robot").className = out === "robot" ? "active" : "";
      document.getElementById("w-out-pc").className = out === "pc" ? "active" : "";
    }

    function updateRecap() {
      const prov = document.getElementById("cfg-provider").value;
      const provNames = {
        gemini_live: "Google Gemini", openai_realtime: "OpenAI (ChatGPT)",
        anthropic: "Anthropic Claude", openai_compat: "Custom / Ollama", offline: "Offline Pet Mode"
      };
      const svcNames = {
        ytmusic: ytSignedIn
          ? "YouTube Premium (Signed in)"
          : (selBrowser ? `YouTube Premium (${selBrowser})` : "YouTube (Free — ads on PC)"),
        youtube: "YouTube" + (selBrowser ? " (" + selBrowser + ")" : ""),
        spotify: spSignedIn ? "Spotify (Signed in)" : "Spotify (PC)",
        pandora: "Pandora (PC)",
        auto: "Free Radio (SomaFM) / Skip",
        bluetooth: "Bluetooth (Phone -> Grace)"
      };
      document.getElementById("recap-color").textContent = selColor;
      document.getElementById("recap-ai").textContent = provNames[prov] || prov;
      document.getElementById("recap-music").textContent = svcNames[selMusicSvc] || selMusicSvc;
      document.getElementById("recap-speaker").textContent = selOut === "robot" ? "Grace's Speaker" : "PC Speakers";
    }

    async function finishSetup() {
      const provider = document.getElementById("cfg-provider").value;
      const key = document.getElementById("cfg-key").value.trim();
      const base_url = document.getElementById("cfg-url").value.trim();
      const model = document.getElementById("cfg-model").value.trim();
      const payload = {
        ai_provider: provider,
        ai_base_url: base_url,
        ai_model: model,
        music_service: selMusicSvc,
        music_cookies_browser: selBrowser,
        music_default_output: selOut,
        setup_complete: true
      };
      if (key) payload.api_key = key;
      const res = await api("/api/config", payload);
      if (res.error) {
        document.getElementById("cfg-msg").textContent = res.error;
        return;
      }
      document.getElementById("cfg-key").value = "";
      document.getElementById("cfg-msg").textContent = "Saved!";
      await loadConfig();
      await refreshStatus();
      showView(false);
    }

    async function sendCmd(payload) {
      const res = await api("/api/command", payload);
      document.getElementById("face-msg").textContent = res.delivered
        ? "Sent to Grace!"
        : "Saved locally (connect Grace to see it live)";
      refreshStatus();
    }

    function setColor(hex) {
      selColor = hex;
      document.getElementById("color-pick").value = hex;
      document.getElementById("wiz-color").value = hex;
      document.getElementById("cdot-w").style.background = hex;
      document.getElementById("cdot-h").style.background = hex;
      sendCmd({op:"color", hex});
    }

    async function loadConfig() {
      const c = await api("/api/config");
      document.getElementById("cfg-provider").value = c.ai_provider || "gemini_live";
      document.getElementById("cfg-url").value = c.ai_base_url || "";
      document.getElementById("cfg-model").value = c.ai_model || "";
      const anyKey = c.gemini_key_set || c.openai_key_set || c.anthropic_key_set || c.ai_key_set;
      document.getElementById("key-badge").textContent = anyKey ? "(saved)" : "(required for cloud AI)";
      onProvSelectChange();

      const svc = (c.music_service && (c.setup_complete || c.music_service !== "auto")) ? c.music_service : "ytmusic";
      pickMusicCard(svc);
      pickBrowser(c.music_cookies_browser != null ? c.music_cookies_browser : "chrome");
      pickWizOutput(c.music_default_output || "robot");
      const musSel = document.getElementById("mus-src");
      const wantSrc = c.music_service || "auto";
      musSel.value = Array.from(musSel.options).some(o => o.value === wantSrc) ? wantSrc : "auto";
      renderMusicAuth(c.music_auth || {});
      renderWakeWord(c.wake_word || {});
      return c;
    }

    let wwEnabled = false;
    function renderWakeWord(w) {
      if (!w) return;
      wwEnabled = !!w.enabled;
      const b = document.getElementById("ww-badge");
      b.textContent = wwEnabled ? (w.awake ? "Awake & Listening" : ("Waiting for \"" + (w.phrase || "Hey Grace") + "\"")) : "Always Listening";
      const t = document.getElementById("ww-toggle");
      t.textContent = wwEnabled ? "Gate: ON" : "Gate: OFF";
      t.className = wwEnabled ? "active" : "";
      if (w.phrase && document.activeElement !== document.getElementById("ww-phrase")) {
        document.getElementById("ww-phrase").value = w.phrase;
      }
    }

    async function toggleWakeWord() {
      const res = await api("/api/config", {
        wake_word_enabled: !wwEnabled,
        wake_word_phrase: document.getElementById("ww-phrase").value.trim() || "Hey Grace",
      });
      renderWakeWord(res.wake_word || {});
      document.getElementById("ww-msg").textContent = wwEnabled ? "Wake-word gate enabled." : "Always listening (no wake word required).";
    }

    async function saveWakePhrase() {
      const res = await api("/api/config", {
        wake_word_phrase: document.getElementById("ww-phrase").value.trim() || "Hey Grace",
      });
      renderWakeWord(res.wake_word || {});
      document.getElementById("ww-msg").textContent = "Saved wake phrase.";
    }

    async function wakeGraceNow() {
      const res = await api("/api/wake", {});
      renderWakeWord(res.wake_word || {});
      document.getElementById("ww-msg").textContent = "Grace is awake and listening!";
    }

    let ytPollTimer = null;
    function renderMusicAuth(a) {
      if (!a) return;
      const ytOk = !!a.ytmusic_connected;
      ytSignedIn = ytOk;
      updateYtAuthBadge();
      document.getElementById("yt-signed-out").classList.toggle("hidden", ytOk || !!a.ytmusic_pending_code);
      document.getElementById("yt-pending").classList.toggle("hidden", ytOk || !a.ytmusic_pending_code);
      document.getElementById("yt-signed-in").classList.toggle("hidden", !ytOk);
      if (a.ytmusic_pending_code) {
        document.getElementById("yt-code").textContent = a.ytmusic_pending_code;
        document.getElementById("yt-dev-link").href = a.ytmusic_verification_url || "https://www.google.com/device";
      }
      const spOk = !!a.spotify_connected;
      spSignedIn = spOk;
      document.getElementById("sp-auth-badge").textContent = spOk ? "Signed in" : "Not signed in";
      document.getElementById("sp-signed-out").classList.toggle("hidden", spOk);
      document.getElementById("sp-signed-in").classList.toggle("hidden", !spOk);
      if (curStep === 4) updateRecap();
    }

    async function startYtLogin() {
      const body = {
        client_id: document.getElementById("yt-cid").value.trim(),
        client_secret: document.getElementById("yt-csec").value.trim()
      };
      const res = await api("/api/music/auth/ytmusic/start", body);
      if (res.error) {
        document.getElementById("auth-msg").textContent = res.error;
        return;
      }
      document.getElementById("auth-msg").textContent = "";
      renderMusicAuth({
        ytmusic_connected: false,
        ytmusic_pending_code: res.user_code,
        ytmusic_verification_url: res.verification_url,
        spotify_connected: spSignedIn
      });
      if (ytPollTimer) clearInterval(ytPollTimer);
      ytPollTimer = setInterval(async () => {
        try {
          const p = await api("/api/music/auth/ytmusic/poll", {});
          if (p.status === "connected") {
            clearInterval(ytPollTimer); ytPollTimer = null;
            const st = await api("/api/music/auth/status");
            renderMusicAuth(st);
            refreshStatus();
          } else if (p.status === "error" || p.status === "idle" || p.status === "expired") {
            clearInterval(ytPollTimer); ytPollTimer = null;
            document.getElementById("auth-msg").textContent = p.error || "Sign-in cancelled or expired";
            const st = await api("/api/music/auth/status");
            renderMusicAuth(st);
          }
        } catch (_) {}
      }, Math.max(2000, (res.interval || 5) * 1000));
    }

    async function startSpLogin() {
      const body = {
        client_id: document.getElementById("sp-cid").value.trim(),
        client_secret: document.getElementById("sp-csec").value.trim()
      };
      const res = await api("/api/music/auth/spotify/start", body);
      if (res.error) {
        document.getElementById("auth-msg").textContent = res.error;
        return;
      }
      if (res.auth_url) window.open(res.auth_url, "_blank");
    }

    async function disconnectMusicAuth(svc) {
      await api("/api/music/auth/" + svc + "/disconnect", {});
      const st = await api("/api/music/auth/status");
      renderMusicAuth(st);
      refreshStatus();
    }

    async function setMusicOutput(out) {
      const res = await api("/api/music", { action: "set_output", output: out });
      document.getElementById("mus-msg").textContent = "Playing on " + (res.output === "pc" ? "PC Speakers" : "Grace Speaker");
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
      document.getElementById("mus-msg").textContent = res.playing
        ? "Playing: " + res.playing
        : (res.url ? "Opened in browser!" : JSON.stringify(res));
    }

    async function musicAction(action) {
      const res = await api("/api/music", { action });
      document.getElementById("mus-msg").textContent = "Music: " + (res.action || action);
    }

    function battPct(v) {
      if (!v || v <= 0) return 0;
      const c = v > 5 ? v / 2 : v;
      const pts = [[3.3,0],[3.5,10],[3.7,35],[3.85,60],[4.0,82],[4.2,100]];
      if (c <= 3.3) return 0;
      if (c >= 4.2) return 100;
      for (let i = 1; i < pts.length; i++) {
        if (c <= pts[i][0]) {
          const [v0, p0] = pts[i - 1], [v1, p1] = pts[i];
          return Math.round(p0 + (c - v0) / (v1 - v0) * (p1 - p0));
        }
      }
      return 100;
    }

    async function connectGrace() {
      const ip = document.getElementById("grace-ip").value.trim();
      const msg = document.getElementById("conn-msg");
      msg.textContent = "Connecting to Grace...";
      const res = await api("/api/grace/connect", { host: ip });
      if (res.ok) {
        msg.textContent = res.paired
          ? `Connected & paired! Grace (${res.grace_ip}) -> PC (${res.pc_ip}).`
          : `Connected to Grace at ${res.grace_ip} (Direct LAN).`;
        refreshStatus();
      } else {
        msg.textContent = res.error || "Could not connect to Grace.";
      }
    }

    async function discoverGrace() {
      const msg = document.getElementById("conn-msg");
      msg.textContent = "Scanning Wi-Fi for Grace...";
      const res = await api("/api/grace/discover", {});
      if (res.ok) {
        document.getElementById("grace-ip").value = res.grace_ip || "";
        msg.textContent = `Found & paired Grace at ${res.grace_ip}!`;
        refreshStatus();
      } else {
        msg.textContent = res.error || "Could not find Grace on Wi-Fi.";
      }
    }

    function copyPcIp() {
      const ip = document.getElementById("pc-ip").textContent;
      if (!ip || ip === "—") return;
      if (navigator.clipboard) navigator.clipboard.writeText(ip).catch(() => {});
      document.getElementById("conn-msg").textContent = `Copied PC IP (${ip}).`;
    }

    async function refreshStatus() {
      try {
        const s = await api("/api/status");
        document.getElementById("conn-dot").className = s.connected ? "dot ok" : "dot";
        const cm = s.connection_mode || (s.connected ? "websocket" : "offline");
        document.getElementById("b-conn").textContent =
          cm === "websocket" ? "Grace Online (WS)" : (cm === "http" ? "Grace Online (LAN)" : "Waiting for Grace");
        document.getElementById("conn-mode-badge").textContent =
          cm === "websocket" ? "Connected (Live WS)" : (cm === "http" ? "Connected (Direct LAN)" : "Not Connected");
        if (s.pc_ip) document.getElementById("pc-ip").textContent = s.pc_ip;
        const gEl = document.getElementById("grace-ip");
        if (s.grace_ip && document.activeElement !== gEl && !gEl.value) gEl.value = s.grace_ip;
        const otaLink = document.getElementById("g-ota-link");
        if (otaLink && s.grace_ip) otaLink.href = "http://" + s.grace_ip + "/";
        document.getElementById("b-prov").textContent = "AI: " + s.provider;
        const st = s.last_stat || {};
        if (st.vbat !== undefined) {
          const v = Number(st.vbat);
          const p = battPct(v);
          const bf = document.getElementById("bf");
          bf.style.width = p + "%";
          bf.style.background = p >= 50 ? "var(--ok)" : p >= 20 ? "var(--warn)" : "#ef4444";
          document.getElementById("bat-txt").textContent = `${p}% · ${v.toFixed(2)}V`;
        } else {
          document.getElementById("bat-txt").textContent = "—";
        }
        moodBtns.forEach(x => {
          x.btn.className = (s.current_mood === x.mood) ? "active" : "";
        });
        document.getElementById("out-robot").className = s.music_output === "robot" ? "active" : "";
        document.getElementById("out-pc").className = s.music_output === "pc" ? "active" : "";
        if (s.wake_word) renderWakeWord(s.wake_word);
        const svc = s.music_service || "auto";
        const br = s.music_cookies_browser;
        const ma = s.music_auth || {};
        document.getElementById("mus-acct-badge").textContent =
          svc === "bluetooth"
            ? "Bluetooth (Phone -> Grace)"
            : (svc === "ytmusic" || svc === "youtube")
              ? (ma.ytmusic_connected ? "YouTube Premium · Signed in" : ("YouTube Premium" + (br ? " · " + br : "")))
              : (svc === "spotify" && ma.spotify_connected ? "Spotify · Signed in" : svc.toUpperCase());
        if (s.recent_events && s.recent_events.length) {
          document.getElementById("evt-log").textContent =
            s.recent_events.slice().reverse().map(e => JSON.stringify(e)).join("\n");
        }
        if (s.perf && s.perf.t === "perf") {
          renderPerf(s.perf, s.perf_history || [], cm === "websocket" ? "WebSocket Live" : "Direct LAN");
        } else {
          document.getElementById("perf-src").textContent = "Offline";
        }
      } catch (e) {}
    }

    function drawSpark(id, vals, minV, maxV) {
      const el = document.getElementById(id);
      if (!el || !vals.length) return;
      const n = vals.length;
      const span = Math.max(1, maxV - minV);
      const pts = vals.map((v, i) => {
        const x = n === 1 ? 120 : (i / (n - 1)) * 120;
        const y = 26 - Math.max(0, Math.min(1, (v - minV) / span)) * 24;
        return `${x.toFixed(1)},${y.toFixed(1)}`;
      });
      el.setAttribute("points", pts.join(" "));
    }

    function fmtUptime(sec) {
      sec = Math.max(0, Math.floor(Number(sec || 0)));
      const h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = sec % 60;
      return h > 0 ? `${h}h ${m}m` : (m > 0 ? `${m}m ${s}s` : `${s}s`);
    }

    function renderPerf(p, hist, srcLabel) {
      document.getElementById("perf-chip").textContent = `${p.chip || "ESP32"} · ${p.cpu_mhz || 240} MHz`;
      document.getElementById("perf-src").textContent = srcLabel;

      const cpu = Number(p.cpu_pct || 0);
      document.getElementById("perf-cpu").textContent = `${cpu}%`;
      document.getElementById("perf-cores").textContent = `C0 ${p.core0_pct ?? 0}% / C1 ${p.core1_pct ?? 0}%`;
      document.getElementById("perf-fps").textContent = `FPS: ${p.fps ?? 0}`;
      const cpuBar = document.getElementById("perf-cpu-bar");
      cpuBar.style.width = `${Math.min(100, cpu)}%`;
      cpuBar.style.background = cpu >= 85 ? "#ef4444" : cpu >= 60 ? "var(--warn)" : "var(--accent)";

      const hTot = Math.max(1, Number(p.heap_total || 1)), hUsed = Number(p.heap_used || 0);
      const hPct = Math.round((hUsed / hTot) * 100);
      document.getElementById("perf-ram").textContent = `${Math.round(hUsed / 1024)} / ${Math.round(hTot / 1024)} KB`;
      document.getElementById("perf-ram-pct").textContent = `${hPct}% used`;
      document.getElementById("perf-ram-min").textContent = `Min Free: ${Math.round(Number(p.heap_min_free || 0) / 1024)} KB`;
      const ramBar = document.getElementById("perf-ram-bar");
      ramBar.style.width = `${Math.min(100, hPct)}%`;
      ramBar.style.background = hPct >= 85 ? "#ef4444" : hPct >= 70 ? "var(--warn)" : "var(--ok)";

      const pTot = Number(p.psram_total || 0), pUsed = Number(p.psram_used || 0);
      const pPct = pTot > 0 ? Math.round((pUsed / pTot) * 100) : 0;
      document.getElementById("perf-psram").textContent = pTot > 0
        ? `${(pUsed / 1048576).toFixed(2)} / ${(pTot / 1048576).toFixed(1)} MB`
        : "None";
      document.getElementById("perf-psram-pct").textContent = `${pPct}%`;
      document.getElementById("perf-psram-bar").style.width = `${Math.min(100, pPct)}%`;

      const tc = Number(p.temp_c || 0), tf = (tc * 9 / 5 + 32).toFixed(1);
      document.getElementById("perf-temp").textContent = `${tc.toFixed(1)} °C`;
      document.getElementById("perf-temp-f").textContent = `${tf} °F`;
      const tBar = document.getElementById("perf-temp-bar");
      tBar.style.width = `${Math.max(5, Math.min(100, ((tc - 20) / 70) * 100))}%`;
      tBar.style.background = tc >= 72 ? "#ef4444" : tc >= 55 ? "var(--warn)" : "var(--ok)";

      const fTot = Number(p.flash_total || 0), fUsed = Number(p.flash_used || 0);
      document.getElementById("perf-flash").textContent = fTot > 0
        ? `Flash: ${(fUsed / 1048576).toFixed(1)}/${(fTot / 1048576).toFixed(1)} MB`
        : "Flash: —";
      document.getElementById("perf-rssi").textContent = `Wi-Fi: ${p.wifi_rssi || 0} dBm`;
      document.getElementById("perf-tasks").textContent = `Tasks: ${p.tasks ?? "—"}`;
      document.getElementById("perf-up").textContent = `Uptime: ${fmtUptime(p.uptime_s)}`;

      drawSpark("spark-cpu", hist.map(x => Number(x.cpu || 0)), 0, 100);
      drawSpark("spark-temp", hist.map(x => Number(x.temp || 0)), 20, 85);
    }

    async function loadGraceExtras() {
      const msg = document.getElementById("gextra-msg");
      try {
        const [pw, dp, mm, cr] = await Promise.all([
          api("/api/grace/power"),
          api("/api/grace/display"),
          api("/api/grace/memory"),
          api("/api/grace/cron")
        ]);
        if (pw.error) { msg.textContent = pw.error; return; }
        msg.textContent = "";
        ["performance", "balanced", "battery_saver"].forEach(m => {
          const b = document.getElementById("gpwr-" + m);
          if (b) b.className = (pw.profile === m) ? "active" : "";
        });
        const cb20 = document.getElementById("gpwr-auto20");
        if (cb20) cb20.checked = !!pw.auto_battery_saver;
        ["slow", "normal", "fast"].forEach(s => {
          const b = document.getElementById("gspd-" + s);
          if (b) b.className = (dp.reading_speed === s) ? "active" : "";
        });
        const dclk = document.getElementById("gdclk-cb");
        if (dclk) dclk.checked = !!dp.desk_clock;
        const mEl = document.getElementById("gmem-list");
        const items = mm.memories || [];
        mEl.textContent = "";
        if (!items.length) {
          mEl.textContent = "No memories saved on Grace.";
        } else {
          items.forEach(x => {
            const row = document.createElement("div"); row.className = "between";
            const span = document.createElement("span");
            const b = document.createElement("b"); b.textContent = String(x.key || "");
            span.appendChild(b);
            span.appendChild(document.createTextNode(": " + String(x.value || "")));
            const btn = document.createElement("button"); btn.textContent = "x";
            btn.addEventListener("click", () => delGraceMem(String(x.key || "")));
            row.appendChild(span); row.appendChild(btn); mEl.appendChild(row);
          });
        }
        const cEl = document.getElementById("gcron-list");
        const jobs = cr.jobs || [];
        cEl.textContent = "";
        if (!jobs.length) {
          cEl.textContent = "No active timers or schedules.";
        } else {
          jobs.forEach(j => {
            const when = j.kind === "daily" ? (String(j.hour).padStart(2,"0")+":"+String(j.minute).padStart(2,"0")+" daily") : (j.remaining_s+"s left");
            const row = document.createElement("div"); row.className = "between";
            const span = document.createElement("span");
            span.textContent = `#${j.id} [${when}] ${String(j.message || "")}`;
            const btn = document.createElement("button"); btn.textContent = "x";
            btn.addEventListener("click", () => delGraceCron(j.id));
            row.appendChild(span); row.appendChild(btn); cEl.appendChild(row);
          });
        }
      } catch (e) { if (msg) msg.textContent = "Could not sync with Grace."; }
    }
    async function setGracePower(profile) { await api("/api/grace/power", {profile}); loadGraceExtras(); }
    async function setGraceAuto20(enabled) { await api("/api/grace/power", {auto_battery_saver: !!enabled}); loadGraceExtras(); }
    async function setGraceReadSpd(reading_speed) { await api("/api/grace/display", {reading_speed}); loadGraceExtras(); }
    async function setGraceDeskClk(desk_clock) { await api("/api/grace/display", {desk_clock: !!desk_clock}); loadGraceExtras(); }
    async function saveGraceMem() {
      const k = document.getElementById("gmem-k").value.trim(), v = document.getElementById("gmem-v").value.trim();
      if (!k || !v) return;
      await api("/api/grace/memory", {action: "set", key: k, value: v});
      document.getElementById("gmem-k").value = ""; document.getElementById("gmem-v").value = "";
      loadGraceExtras();
    }
    async function delGraceMem(key) { await api("/api/grace/memory", {action: "delete", key}); loadGraceExtras(); }
    async function addGraceTimer() {
      const delay_seconds = parseInt(document.getElementById("gcron-sec").value || "0", 10);
      const message = document.getElementById("gcron-msg").value.trim();
      if (!delay_seconds || !message) return;
      await api("/api/grace/cron", {action: "timer", delay_seconds, message});
      document.getElementById("gcron-msg").value = "";
      loadGraceExtras();
    }
    async function addGraceDaily() {
      const hm = (document.getElementById("gcron-hm").value || "").split(":");
      const message = document.getElementById("gcron-dmsg").value.trim();
      if (hm.length !== 2 || !message) return;
      await api("/api/grace/cron", {action: "daily", hour: parseInt(hm[0], 10), minute: parseInt(hm[1], 10), message});
      document.getElementById("gcron-dmsg").value = "";
      loadGraceExtras();
    }
    async function delGraceCron(id) { await api("/api/grace/cron", {action: "delete", id}); loadGraceExtras(); }
    async function downloadGraceBackup() {
      const res = await api("/api/grace/backup");
      if (res.error) { document.getElementById("gextra-msg").textContent = res.error; return; }
      const blob = new Blob([JSON.stringify(res, null, 2)], {type: "application/json"});
      const a = document.createElement("a"); a.href = URL.createObjectURL(blob); a.download = "grace-backup.json"; a.click();
    }
    async function restoreGraceBackup(inp) {
      const f = inp.files && inp.files[0]; if (!f) return;
      const d = await api("/api/grace/backup", JSON.parse(await f.text()));
      document.getElementById("gextra-msg").textContent = d.ok ? `Restored ${d.restored_memories||0} memories & ${d.restored_schedules||0} schedules!` : (d.error || "Restore failed.");
      inp.value = ""; loadGraceExtras();
    }

    (async function init() {
      const c = await loadConfig();
      await refreshStatus();
      showView(!c.setup_complete);
      setInterval(refreshStatus, 2500);
    })();
  </script>
</body>
</html>
"""

_DASHBOARD_HTML_BYTES = DASHBOARD_HTML.encode("utf-8")


def _http_response(status: int, reason: str, content_type: str, body: bytes) -> bytes:
    header = (
        f"HTTP/1.1 {status} {reason}\r\n"
        f"Content-Type: {content_type}\r\n"
        f"Content-Length: {len(body)}\r\n"
        "X-Content-Type-Options: nosniff\r\n"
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
        raw_target = parts[1]
        path, _, query_str = raw_target.partition("?")
        query_params = urllib.parse.parse_qs(query_str)

        content_length = 0
        seen_content_length = False
        content_type = ""
        host_hdr = ""
        origin_hdr = ""
        for line in lines[1:]:
            if ":" in line:
                k, v = line.split(":", 1)
                kl = k.strip().lower()
                if kl == "content-type":
                    content_type = v.strip().lower()
                elif kl == "host":
                    host_hdr = v.strip().lower()
                elif kl == "origin":
                    origin_hdr = v.strip().lower()
                elif kl == "content-length":
                    if seen_content_length:
                        writer.write(_json_response(400, "Bad Request", {"error": "Duplicate Content-Length"}))
                        await writer.drain()
                        return
                    seen_content_length = True
                    try:
                        content_length = int(v.strip())
                    except ValueError:
                        writer.write(_json_response(400, "Bad Request", {"error": "Invalid Content-Length"}))
                        await writer.drain()
                        return
                    if content_length < 0:
                        writer.write(_json_response(400, "Bad Request", {"error": "Invalid Content-Length"}))
                        await writer.drain()
                        return
                    if content_length > 65536:
                        writer.write(_json_response(413, "Payload Too Large", {"error": "Payload too large"}))
                        await writer.drain()
                        return

        sockname = writer.get_extra_info("sockname")
        bind_ip = sockname[0] if isinstance(sockname, tuple) and sockname else ""
        if bind_ip in ("127.0.0.1", "::1", "localhost") and host_hdr:
            try:
                parsed_h = urllib.parse.urlparse(f"http://{host_hdr}")
                hname = (parsed_h.hostname or "").lower()
            except ValueError:
                writer.write(_json_response(400, "Bad Request", {"error": "Malformed Host header"}))
                await writer.drain()
                return
            if hname not in ("127.0.0.1", "localhost", "::1"):
                writer.write(_json_response(403, "Forbidden", {"error": "Invalid Host header"}))
                await writer.drain()
                return

        if method == "POST" and origin_hdr:
            if origin_hdr == "null":
                writer.write(_json_response(403, "Forbidden", {"error": "Cross-origin POST rejected"}))
                await writer.drain()
                return
            try:
                orig_netloc = urllib.parse.urlparse(origin_hdr).netloc.lower()
            except ValueError:
                writer.write(_json_response(400, "Bad Request", {"error": "Malformed Origin header"}))
                await writer.drain()
                return
            if not host_hdr or orig_netloc != host_hdr:
                writer.write(_json_response(403, "Forbidden", {"error": "Cross-origin POST rejected"}))
                await writer.drain()
                return

        body_bytes = b""
        if content_length > 0:
            body_bytes = await asyncio.wait_for(reader.readexactly(content_length), timeout=5.0)

        if method == "OPTIONS":
            writer.write(_http_response(204, "No Content", "text/plain", b""))
        elif method == "GET" and path == "/":
            writer.write(_http_response(200, "OK", "text/html; charset=utf-8", _DASHBOARD_HTML_BYTES))
        elif method == "GET" and path == "/api/status":
            writer.write(_json_response(200, "OK", relay.get_status()))
        elif method == "GET" and path == "/api/config":
            writer.write(_json_response(200, "OK", relay.get_masked_config()))
        elif method == "GET" and path == "/api/music/auth/status":
            writer.write(_json_response(200, "OK", relay.music_auth.get_status()))
        elif method == "GET" and path in (
            "/api/grace/memory",
            "/api/grace/cron",
            "/api/grace/power",
            "/api/grace/display",
            "/api/grace/backup",
        ):
            grace_path = path.replace("/api/grace/", "/api/", 1)
            writer.write(_json_response(200, "OK", await relay.proxy_grace_api("GET", grace_path)))
        elif method == "GET" and path == "/api/music/auth/spotify/callback":
            code = (query_params.get("code") or [""])[0]
            state = (query_params.get("state") or [""])[0]
            try:
                await relay.music_auth.exchange_spotify_code(code, state)
                redir = (
                    "HTTP/1.1 302 Found\r\n"
                    "Location: /?spotify=connected\r\n"
                    "Content-Length: 0\r\n"
                    "Connection: close\r\n\r\n"
                ).encode("ascii")
                writer.write(redir)
            except ValueError as err:
                writer.write(_json_response(400, "Bad Request", {"error": str(err)}))
            except OSError as err:
                writer.write(_json_response(502, "Bad Gateway", {"error": str(err)}))
        elif method == "POST" and path in (
            "/api/config",
            "/api/command",
            "/api/wake",
            "/api/music",
            "/api/grace/connect",
            "/api/grace/discover",
            "/api/grace/memory",
            "/api/grace/cron",
            "/api/grace/power",
            "/api/grace/display",
            "/api/grace/backup",
            "/api/music/auth/ytmusic/start",
            "/api/music/auth/ytmusic/poll",
            "/api/music/auth/ytmusic/disconnect",
            "/api/music/auth/browser/connect",
            "/api/music/auth/spotify/start",
            "/api/music/auth/spotify/disconnect",
        ):
            if not content_type.startswith("application/json"):
                writer.write(_json_response(415, "Unsupported Media Type", {"error": "Content-Type must be application/json"}))
                await writer.drain()
                return
            try:
                payload = json.loads(body_bytes.decode("utf-8") or "{}")
            except (UnicodeDecodeError, json.JSONDecodeError):
                writer.write(_json_response(400, "Bad Request", {"error": "Invalid JSON"}))
                await writer.drain()
                return
            if not isinstance(payload, dict):
                writer.write(_json_response(400, "Bad Request", {"error": "JSON body must be an object"}))
                await writer.drain()
                return

            try:
                if path == "/api/config":
                    writer.write(_json_response(200, "OK", relay.update_config(payload)))
                elif path == "/api/command":
                    writer.write(_json_response(200, "OK", await relay.dispatch_command(payload)))
                elif path == "/api/wake":
                    writer.write(_json_response(200, "OK", await relay.trigger_wake()))
                elif path == "/api/music":
                    writer.write(_json_response(200, "OK", await relay.dispatch_music(payload)))
                elif path == "/api/grace/connect":
                    host_val = "" if payload.get("host") is None else str(payload.get("host"))
                    writer.write(_json_response(200, "OK", await relay.connect_grace(host_val)))
                elif path == "/api/grace/discover":
                    writer.write(_json_response(200, "OK", await relay.discover_grace()))
                elif path in (
                    "/api/grace/memory",
                    "/api/grace/cron",
                    "/api/grace/power",
                    "/api/grace/display",
                    "/api/grace/backup",
                ):
                    grace_path = path.replace("/api/grace/", "/api/", 1)
                    writer.write(_json_response(200, "OK", await relay.proxy_grace_api("POST", grace_path, payload)))
                elif path == "/api/music/auth/ytmusic/start":
                    cid = "" if payload.get("client_id") is None else str(payload.get("client_id"))
                    csec = "" if payload.get("client_secret") is None else str(payload.get("client_secret"))
                    relay.persist_music_oauth_client("ytmusic", cid, csec)
                    writer.write(_json_response(200, "OK", await relay.music_auth.start_ytmusic_device_login(cid, csec)))
                elif path == "/api/music/auth/ytmusic/poll":
                    writer.write(_json_response(200, "OK", await relay.music_auth.poll_ytmusic_device_login()))
                elif path == "/api/music/auth/ytmusic/disconnect":
                    writer.write(_json_response(200, "OK", relay.music_auth.disconnect_ytmusic()))
                elif path == "/api/music/auth/browser/connect":
                    browser = ("" if payload.get("browser") is None else str(payload.get("browser"))).strip().lower()
                    if browser not in ALLOWED_COOKIE_BROWSERS:
                        writer.write(_json_response(400, "Bad Request", {"error": f"Unsupported browser: {browser}"}))
                    else:
                        relay.update_config({"music_service": "ytmusic", "music_cookies_browser": browser})
                        msg = (
                            f"Opened YouTube Music — sign into your Google account in {browser.capitalize()} if you aren't already, then come back here."
                            if browser
                            else "Switched to free YouTube (no account sign-in)."
                        )
                        writer.write(_json_response(200, "OK", {
                            "status": "connected" if browser else "disconnected",
                            "browser": browser,
                            "url": "https://music.youtube.com" if browser else "",
                            "message": msg,
                        }))
                elif path == "/api/music/auth/spotify/start":
                    cid = "" if payload.get("client_id") is None else str(payload.get("client_id"))
                    csec = "" if payload.get("client_secret") is None else str(payload.get("client_secret"))
                    relay.persist_music_oauth_client("spotify", cid, csec)
                    writer.write(_json_response(200, "OK", relay.music_auth.start_spotify_login(cid, csec)))
                else:
                    writer.write(_json_response(200, "OK", relay.music_auth.disconnect_spotify()))
            except (ValueError, TypeError) as err:
                writer.write(_json_response(400, "Bad Request", {"error": str(err)}))
            except OSError as err:
                writer.write(_json_response(502, "Bad Gateway", {"error": str(err)}))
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
    host: str = "127.0.0.1",
    port: int = 8080,
) -> asyncio.Server:
    """Start the asyncio HTTP web dashboard server."""
    server = await asyncio.start_server(
        lambda r, w: _handle_http_client(relay, r, w),
        host,
        port,
    )
    return server
