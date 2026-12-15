#include "setup_portal.h"
#include "config.h"
#include "uart_bridge.h"
#include "ws_client.h"
#include "direct_ai.h"
#include "grace_cron.h"
#include "grace_memory.h"
#include "grace_ota.h"
#include "grace_power.h"
#include "grace_voice.h"
#include "sys_perf.h"

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <ArduinoJson.h>

namespace {

Preferences prefs;
WebServer server(80);
DNSServer dns;
DeviceConfig cfg;
SemaphoreHandle_t cfg_mutex = nullptr;
volatile bool cfg_is_direct = false;
volatile bool cfg_has_api_key = false;

void ensure_cfg_mutex() {
    if (!cfg_mutex) cfg_mutex = xSemaphoreCreateRecursiveMutex();
}

void lock_cfg() {
    ensure_cfg_mutex();
    if (cfg_mutex) xSemaphoreTakeRecursive(cfg_mutex, portMAX_DELAY);
}

void unlock_cfg() {
    if (cfg_mutex) xSemaphoreGiveRecursive(cfg_mutex);
}

void sync_cfg_flags() {
    cfg_is_direct = (cfg.conn_mode == "direct");
    cfg_has_api_key = !cfg.ai_api_key.isEmpty();
}

bool sta_connected = false;
bool ap_active = false;
bool mdns_started = false;
volatile bool mdns_needs_restart = false;
uint32_t reboot_at_ms = 0;

float last_vbat = 0.0f;
String last_node_a_mode = "OFFLINE";
SemaphoreHandle_t stat_mutex = nullptr;

void ensure_stat_mutex() {
    if (!stat_mutex) stat_mutex = xSemaphoreCreateMutex();
}

void lock_stat() {
    ensure_stat_mutex();
    if (stat_mutex) xSemaphoreTake(stat_mutex, portMAX_DELAY);
}

void unlock_stat() {
    if (stat_mutex) xSemaphoreGive(stat_mutex);
}

const char PORTAL_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>Grace Setup</title>
<style>
:root{color-scheme:dark;--bg:#0b0f14;--card:#131a22;--b:#233040;--fg:#e6edf3;--m:#8b9bb0;--a:#00e5ff;--ok:#22c55e;--wn:#f59e0b}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--fg);padding:14px;font-size:14px}
.w{max-width:600px;margin:0 auto;display:grid;gap:14px}
.c{background:var(--card);border:1px solid var(--b);border-radius:14px;padding:16px;display:grid;gap:12px}
h1{margin:0;font-size:18px;display:flex;justify-content:space-between;align-items:center}
h2{margin:0;font-size:17px;color:var(--fg)}
.sub{font-size:12px;color:var(--m);margin:0}
.r,.row{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
.bw{display:flex;justify-content:space-between;align-items:center;gap:8px}
button{cursor:pointer;border:1px solid var(--b);background:#1a2430;color:var(--fg);padding:8px 13px;border-radius:10px;font-size:13px}
button.p{background:var(--a);color:#041016;border-color:transparent;font-weight:700}
button.on{border-color:var(--a);background:rgba(0,229,255,.16);color:var(--a)}
button.sw{width:32px;height:32px;border-radius:50%;padding:0}
.ch{width:100%;text-align:left;padding:11px 13px;border-radius:10px;border:1px solid var(--b);background:#0d131a;display:grid;gap:2px}
.ch.sel{border-color:var(--a);background:rgba(0,229,255,.12)}
.ch span{font-size:12px;color:var(--m)}
input,select{width:100%;padding:9px 11px;border-radius:10px;border:1px solid var(--b);background:#0d131a;color:var(--fg);font-size:13px}
input[type=color]{width:46px;height:34px;padding:2px}
.cpill{display:inline-flex;align-items:center;gap:7px;cursor:pointer;border:1px solid var(--b);background:#1a2430;color:var(--fg);padding:6px 11px;border-radius:999px;font-size:12px;width:auto}
.cpill:hover{border-color:var(--a)}
.cdot{width:14px;height:14px;border-radius:50%;border:1px solid rgba(255,255,255,.35);display:inline-block}
.cpill input[type=color]{position:absolute;opacity:0;width:0;height:0;padding:0;border:0}
.batw{display:inline-flex;align-items:center;gap:6px}
.bat{width:24px;height:12px;border:1.5px solid var(--m);border-radius:3px;padding:1.5px;position:relative;display:inline-flex;align-items:center}
.bat::after{content:"";position:absolute;right:-4px;top:2px;width:2.5px;height:5px;background:var(--m);border-radius:0 1px 1px 0}
.bf{height:100%;border-radius:1px;background:var(--ok);transition:width .3s}
label{display:grid;gap:4px;font-size:12px;color:var(--m)}
.nets{display:grid;gap:6px;max-height:175px;overflow-y:auto}
.net{display:flex;justify-content:space-between;padding:9px 11px;border:1px solid var(--b);border-radius:10px;background:#0d131a;cursor:pointer;font-size:13px}
.net:hover{border-color:var(--a)}
.msg{font-size:12px;color:var(--a);min-height:16px}
.tag{font-size:12px;padding:3px 9px;border-radius:999px;border:1px solid var(--b);color:var(--m)}
.recap{background:#0d131a;border:1px solid var(--b);border-radius:10px;padding:12px;display:grid;gap:6px;font-size:13px}
.hid{display:none!important}
details{border:1px solid var(--b);border-radius:10px;padding:8px 10px;background:#0d131a}
summary{cursor:pointer;font-size:12px;color:var(--m)}
</style>
</head>
<body>
<div class="w">
  <div class="c">
    <h1>Grace <span class="r"><span id="st" class="tag">Loading...</span><button id="vtog" onclick="togView()">Setup</button></span></h1>
    <div class="bw sub"><span id="sub">IP: —</span><span id="batw" class="batw"><span class="bat"><span id="bf" class="bf" style="width:0%"></span></span><span id="bat-txt">—</span></span></div>
  </div>

  <!-- 5-STEP CONSUMER SETUP WIZARD -->
  <div id="wiz" class="c hid">
    <div class="bw"><span id="wcnt" class="tag">Step 1 of 5</span><span id="wtit" class="sub">Pick Your Look</span></div>

    <div id="ws1" style="display:grid;gap:12px">
      <h2>1. Pick Your Robot's Look</h2>
      <p class="sub">Tap a color or mood to test Grace's eyes live.</p>
      <div class="r">
        <button class="sw" style="background:#00E5FF" onclick="face(null,'#00E5FF')"></button>
        <button class="sw" style="background:#00FF66" onclick="face(null,'#00FF66')"></button>
        <button class="sw" style="background:#FFB300" onclick="face(null,'#FFB300')"></button>
        <button class="sw" style="background:#C060FF" onclick="face(null,'#C060FF')"></button>
        <label class="cpill"><span class="cdot" id="cdot-w" style="background:#00E5FF"></span><span>Custom Color</span><input id="cp" type="color" value="#00E5FF" onchange="face(null,this.value)"/></label>
      </div>
      <div class="r" id="wmoods"></div>
      <div id="fmsg" class="msg"></div>
    </div>

    <div id="ws2" class="hid" style="display:grid;gap:10px">
      <h2>2. Connect to Wi-Fi</h2>
      <p class="sub">Pick your home 2.4 GHz Wi-Fi network.</p>
      <div class="r"><button onclick="scanWifi()">Rescan Wi-Fi</button><span id="scmsg" class="sub"></span></div>
      <div id="nets" class="nets"></div>
      <label>Network Name (SSID)<input id="ssid" placeholder="Tap a network above or type name" oninput="showPw()"/></label>
      <div id="pwwrap" class="hid">
        <label>Wi-Fi Password <span id="pwtag" style="color:var(--ok)"></span><input id="pass" type="password" placeholder="Enter Wi-Fi password (blank keeps saved)"/></label>
      </div>
    </div>

    <div id="ws3" class="hid" style="display:grid;gap:10px">
      <h2>3. Choose Your Robot's Brain</h2>
      <p class="sub">Use cloud AI directly on the robot, or pair with your PC Companion.</p>
      <button class="ch sel" id="br-gemini" onclick="pickBrain('direct','gemini')"><strong>Google Gemini (Recommended)</strong><span>Works directly over Wi-Fi — no PC needed</span></button>
      <button class="ch" id="br-openai" onclick="pickBrain('direct','openai')"><strong>ChatGPT (OpenAI)</strong><span>Direct cloud voice/chat</span></button>
      <button class="ch" id="br-anthropic" onclick="pickBrain('direct','anthropic')"><strong>Claude (Anthropic)</strong><span>Direct cloud chat</span></button>
      <button class="ch" id="br-relay" onclick="pickBrain('relay','')"><strong>PC Companion (Relay)</strong><span>Best for YouTube Premium music &amp; local AI</span></button>

      <div id="direct-box" style="display:grid;gap:8px">
        <label>Paste API Key <span id="aktag" style="color:var(--ok)"></span><input id="akey" type="password" placeholder="Blank keeps saved key"/></label>
        <details><summary>More providers &amp; custom URL</summary>
          <div style="display:grid;gap:8px;margin-top:8px">
            <label>Provider<select id="aprov" onchange="pickProv()">
              <option value="gemini">Google Gemini</option><option value="openai">OpenAI</option><option value="anthropic">Anthropic Claude</option>
              <option value="openrouter">OpenRouter</option><option value="groq">Groq</option><option value="deepseek">DeepSeek</option><option value="xai">xAI (Grok)</option><option value="custom">Custom</option>
            </select></label>
            <label>Base URL<input id="aurl"/></label>
            <label>Model<input id="amod"/></label>
          </div>
        </details>
      </div>
      <div id="relay-box" class="hid" style="display:grid;gap:8px">
        <p class="sub">Start Grace Companion on your PC (<code>Start Grace Companion.bat</code> or <code>python relay/server.py</code>) and enter the PC IP it prints below.</p>
        <label>PC Companion Address<input id="rhost" placeholder="192.168.10.97" oninput="syncHubIp(this.value)"/></label>
        <details><summary>Port (default 8765)</summary>
          <label style="margin-top:6px">WebSocket Port<input id="rport" type="number" value="8765"/></label>
        </details>
      </div>
      <select id="mode" class="hid"><option value="direct">direct</option><option value="relay">relay</option></select>
    </div>

    <div id="ws4" class="hid" style="display:grid;gap:10px">
      <h2>4. Connect Your Music</h2>
      <div class="r">
        <button id="mt-hub" class="on" onclick="showMusTab('hub')">YouTube Premium / Spotify Login</button>
        <button id="mt-free" onclick="showMusTab('free')">Free Radio &amp; Bluetooth</button>
      </div>

      <div id="mus-standalone" class="hid" style="display:grid;gap:10px">
        <p class="sub">Free radio stations stream directly from somafm.com — no PC needed.</p>
        <button class="ch sel" id="rs-lofi" onclick="pickRadio('lofi')"><strong>SomaFM — Groove Salad (Lofi / Chill)</strong><span>Source: somafm.com &middot; 100% commercial-free (no ads)</span></button>
        <button class="ch" id="rs-chill" onclick="pickRadio('chill')"><strong>SomaFM — Drone Zone (Focus)</strong><span>Source: somafm.com &middot; 100% commercial-free (no ads)</span></button>
        <button class="ch" id="rs-jazz" onclick="pickRadio('jazz')"><strong>SomaFM — Sonic Universe (Jazz)</strong><span>Source: somafm.com &middot; 100% commercial-free (no ads)</span></button>
        <button class="ch" id="rs-custom" onclick="pickRadio('custom')"><strong>Custom Radio Stream URL</strong><span>Direct MP3 / AAC URL &middot; Ads may occur depending on station</span></button>
        <button class="ch" id="rs-none" onclick="pickRadio('none')"><strong>No Music / Skip</strong><span>Voice &amp; expressions only</span></button>
        <button class="ch" id="rs-bluetooth" onclick="pickRadio('bluetooth')"><strong>Bluetooth from Phone (Phone &rarr; Grace)</strong><span>Stream from your phone &middot; Ads depend on your phone's plan</span></button>
        <input id="rurl" class="hid" placeholder="https://.../stream.mp3"/>
        <div id="bt-tip-s" class="recap hid">
          <span class="sub">Pair your phone with <strong>Grace-Audio</strong> in Bluetooth settings to play YouTube Premium, Spotify, or Apple Music straight to Grace's speaker.</span>
        </div>
        <div class="recap">
          <span class="sub">Want YouTube Premium, Spotify, or Pandora sign-in? Choose Companion Hub (PC / Pi) in Step 3.</span>
          <div><button onclick="pickBrain('relay','');wgo(-1)">Switch to Companion Hub</button></div>
        </div>
      </div>

      <div id="mus-companion" style="display:grid;gap:10px">
        <div class="recap">
          <div class="bw"><strong>Companion Hub Required for Account Login</strong><span id="hub-st" class="tag">Not connected</span></div>
          <ol class="sub" style="margin:0;padding-left:18px;display:grid;gap:2px">
            <li>Connect Grace to your home Wi-Fi first (finish Step 5 if still on <strong>Grace-Setup</strong>).</li>
            <li>Start <strong>Grace Companion</strong> on your PC (<code>Start Grace Companion.bat</code>).</li>
            <li>Enter your PC's IP below &amp; tap <strong>Check Hub</strong> (or switch to <strong>Free Radio &amp; Bluetooth</strong> above for no-PC mode).</li>
          </ol>
          <div class="r">
            <input id="hub-ip" placeholder="PC IP (e.g. 192.168.10.97)" style="flex:1;min-width:150px" oninput="syncHubIp(this.value)"/>
            <button onclick="checkHub()">Check Hub</button>
          </div>
          <div id="hub-msg" class="msg"></div>
        </div>
        <button class="ch sel" id="ms-ytmusic" onclick="pickMus('ytmusic')"><strong>YouTube Premium / YT Music</strong><span>Source: music.youtube.com &middot; Ad-free with Premium (free tier may show ads on PC)</span></button>
        <button class="ch" id="ms-spotify" onclick="pickMus('spotify')"><strong>Spotify</strong><span>Source: open.spotify.com &middot; Ad-free with Premium; ads occur on Spotify Free</span></button>
        <button class="ch" id="ms-pandora" onclick="pickMus('pandora')"><strong>Pandora</strong><span>Source: pandora.com &middot; Ads occur on Pandora Free; Plus/Premium removes ads</span></button>
        <button class="ch" id="ms-auto" onclick="pickMus('auto')"><strong>Free Radio / Skip</strong><span>Source: somafm.com (100% ad-free) or free YouTube (ads may occur on PC)</span></button>
        <button class="ch" id="ms-bluetooth" onclick="pickMus('bluetooth')"><strong>Bluetooth from Phone (Phone &rarr; Grace)</strong><span>Stream from your phone &middot; Ads depend on your phone's plan</span></button>

        <div id="bt-tip-c" class="recap hid">
          <span class="sub">Pair your phone with <strong>Grace-Audio</strong> in Bluetooth settings to stream music directly from your phone to Grace.</span>
        </div>

        <div id="sp-tip-c" class="recap hid">
          <div class="r">
            <button class="p" onclick="startHubSpLogin()">Sign in with Spotify</button>
            <span class="sub">Opens official Spotify OAuth on your Companion Hub</span>
          </div>
          <div id="nb-sp-msg" class="msg"></div>
        </div>

        <div id="yt-box" class="recap">
          <div class="bw"><div style="font-weight:600">YouTube Music Account</div><span id="nb-yt-badge" class="tag">Not signed in</span></div>
          <span class="sub">Pick your browser to open YouTube Music and sign in (no API keys needed):</span>
          <div class="r" id="mbrs">
            <button class="p" onclick="pickBr('chrome', true)" data-br="chrome">Sign in with Chrome</button>
            <button onclick="pickBr('edge', true)" data-br="edge">Edge</button>
            <button onclick="pickBr('firefox', true)" data-br="firefox">Firefox</button>
            <button onclick="pickBr('brave', true)" data-br="brave">Brave</button>
            <button onclick="pickBr('', true)" data-br="">None</button>
          </div>
          <a href="https://music.youtube.com" target="_blank" style="color:var(--a);font-size:12px">Open YouTube Music &#8599;</a>
          <div id="nb-yt-msg" class="msg"></div>
          <details>
            <summary>Advanced: TV Device Code Sign-In</summary>
            <div style="display:grid;gap:8px;margin-top:8px">
              <div id="nb-yt-out" class="r">
                <button onclick="startHubYtLogin()">Sign in with YouTube Music</button>
                <span class="sub">TV code at google.com/device</span>
              </div>
              <div id="nb-yt-pend" class="hid" style="display:grid;gap:6px">
                <div class="bw"><span class="sub">Enter code at <a id="nb-yt-url" href="https://www.google.com/device" target="_blank" style="color:var(--a)">google.com/device</a>:</span><strong id="nb-yt-code" style="font-size:16px;letter-spacing:2px;color:var(--a)">—</strong></div>
                <span class="sub">Waiting for phone approval...</span>
              </div>
              <div id="nb-yt-in" class="hid bw">
                <span style="color:var(--ok);font-weight:600">Signed in &middot; YouTube Music</span>
                <button onclick="disconnectHubAuth('ytmusic')">Sign Out</button>
              </div>
            </div>
          </details>
          <div class="r">
            <span class="sub">Play on:</span>
            <button id="mo-robot" onclick="pickOut('robot')">Grace Speaker</button>
            <button id="mo-pc" onclick="pickOut('pc')">PC Speakers</button>
          </div>
        </div>
      </div>
    </div>

    <div id="ws5" class="hid" style="display:grid;gap:10px">
      <h2>5. Ready to Go!</h2>
      <div class="recap">
        <div class="bw"><span class="sub">Eye Color</span><strong id="rc-col">#00E5FF</strong></div>
        <div class="bw"><span class="sub">Wi-Fi</span><strong id="rc-net">—</strong></div>
        <div class="bw"><span class="sub">Brain</span><strong id="rc-ai">Google Gemini</strong></div>
        <div class="bw"><span class="sub">Music</span><strong id="rc-mus">YouTube Premium</strong></div>
      </div>
      <div id="smsg" class="msg"></div>
    </div>

    <div class="bw">
      <button id="wbk" onclick="wgo(-1)">Back</button>
      <div class="r">
        <button id="wnx" class="p" onclick="wgo(1)">Next</button>
        <button id="wfn" class="p hid" onclick="saveCfg()">Finish &amp; Connect</button>
      </div>
    </div>
  </div>

  <!-- EVERYDAY HOME VIEW -->
  <div id="home" class="c">
    <div class="bw"><h2>Mood &amp; Chat</h2><span id="hm-mus" class="tag">YouTube Premium</span></div>
    <div class="r" id="moods"></div>
    <div class="r">
      <button class="sw" style="background:#00E5FF" onclick="face(null,'#00E5FF')"></button>
      <button class="sw" style="background:#00FF66" onclick="face(null,'#00FF66')"></button>
      <button class="sw" style="background:#FFB300" onclick="face(null,'#FFB300')"></button>
      <button class="sw" style="background:#C060FF" onclick="face(null,'#C060FF')"></button>
      <label class="cpill"><span class="cdot" id="cdot-h" style="background:#00E5FF"></span><span>Custom Color</span><input id="cp-h" type="color" value="#00E5FF" onchange="face(null,this.value)"/></label>
    </div>
    <div class="r" id="chat-box">
      <input id="chat-in" placeholder="Say hi or ask Grace to smile..." style="flex:1"/>
      <button class="p" onclick="sendChat()">Send</button>
      <button onclick="showOnScreen()" title="Show text under Grace's eyes">Display</button>
    </div>
    <div id="chat-out" class="msg"></div>
    <details id="perf-box" ontoggle="if(this.open)loadPerf()">
      <summary>System Performance &amp; Power Tuning</summary>
      <div id="perf-grid" class="sub" style="display:grid;gap:6px;margin-top:8px">Loading telemetry...</div>
      <div class="r" style="gap:6px;margin-top:8px">
        <button id="pwr-performance" onclick="setPower('performance')">Performance</button>
        <button id="pwr-balanced" onclick="setPower('balanced')">Balanced</button>
        <button id="pwr-battery_saver" onclick="setPower('battery_saver')">Battery Saver</button>
      </div>
      <label class="sub" style="display:flex;align-items:center;gap:6px;margin-top:8px;cursor:pointer">
        <input id="pwr-auto20" type="checkbox" onchange="setAuto20(this.checked)"/>
        Auto Battery Saver at &le;20% battery
      </label>
    </details>
    <details id="agent-box" ontoggle="if(this.open)loadAgent()">
      <summary>Memory &amp; Schedules (NVS / NTP Cron)</summary>
      <div style="display:grid;gap:8px;margin-top:8px">
        <div id="agent-time" class="sub">Time: loading...</div>
        <div class="row" style="gap:6px">
          <input id="tz-in" placeholder="POSIX TZ (e.g. EST5EDT,M3.2.0,M11.1.0)" style="flex:1">
          <button class="btn-sec" onclick="saveTz()">Set TZ</button>
        </div>
        <div class="sub" style="font-weight:600;margin-top:4px">Saved Memories</div>
        <div id="mem-list" class="sub">No memories yet.</div>
        <div class="row" style="gap:6px">
          <input id="mem-k" placeholder="Key (e.g. favorite_cookie)" style="flex:1">
          <input id="mem-v" placeholder="Value" style="flex:1">
          <button class="btn-sec" onclick="saveMem()">Save</button>
          <button class="btn-sec" onclick="clearMem()">Clear</button>
        </div>
        <div class="sub" style="font-weight:600;margin-top:4px">Timers &amp; Daily Schedules</div>
        <div id="cron-list" class="sub">No active timers or schedules.</div>
        <div class="row" style="gap:6px">
          <input id="cron-sec" type="number" min="1" placeholder="Sec (e.g. 30)" style="width:110px">
          <input id="cron-msg" placeholder="Reminder message" style="flex:1">
          <button class="btn-sec" onclick="addTimer()">+ Timer</button>
        </div>
        <div class="row" style="gap:6px">
          <input id="cron-hm" placeholder="HH:MM (24h)" style="width:110px">
          <input id="cron-dmsg" placeholder="Daily reminder message" style="flex:1">
          <button class="btn-sec" onclick="addDaily()">+ Daily</button>
        </div>
      </div>
    </details>
    <details id="maint-box" ontoggle="if(this.open){loadDisplay();loadGhOta();}">
      <summary>Display, Backup &amp; OTA Update</summary>
      <div style="display:grid;gap:8px;margin-top:8px">
        <div class="sub" style="font-weight:600">Subtitle Reading Speed</div>
        <div class="r" style="gap:6px">
          <button id="spd-slow" onclick="setReadSpd('slow')">Slow</button>
          <button id="spd-normal" onclick="setReadSpd('normal')">Normal</button>
          <button id="spd-fast" onclick="setReadSpd('fast')">Fast</button>
        </div>
        <label class="sub" style="display:flex;align-items:center;gap:6px;cursor:pointer">
          <input id="dclk-cb" type="checkbox" onchange="setDeskClk(this.checked)"/>
          Show Desk Clock / Glance when idle
        </label>
        <div class="sub" style="font-weight:600;margin-top:4px">Hybrid Voice (Companion + Standalone)</div>
        <div id="vox-status" class="sub">Voice: loading...</div>
        <div class="r" style="gap:6px">
          <button class="p" onclick="tapToTalk()">Tap to Talk</button>
          <label class="sub" style="display:flex;align-items:center;gap:4px;cursor:pointer"><input id="vox-hyb" type="checkbox" onchange="saveVoiceCfg()"/> Hybrid Fallback</label>
          <label class="sub" style="display:flex;align-items:center;gap:4px;cursor:pointer"><input id="vox-tts" type="checkbox" onchange="saveVoiceCfg()"/> Speak (TTS)</label>
          <label class="sub" style="display:flex;align-items:center;gap:4px;cursor:pointer"><input id="vox-vad" type="checkbox" onchange="saveVoiceCfg()"/> Hands-Free VAD</label>
        </div>
        <div class="sub" style="font-weight:600;margin-top:4px">Backup &amp; Restore (Memories &amp; Schedules)</div>
        <div class="r" style="gap:6px">
          <button class="btn-sec" onclick="downloadBackup()">Download Backup (.json)</button>
          <input id="bak-file" type="file" accept=".json" style="display:none" onchange="restoreBackup(this)"/>
          <button class="btn-sec" onclick="document.getElementById('bak-file').click()">Restore Backup</button>
        </div>
        <div id="bak-msg" class="sub"></div>
        <div class="sub" style="font-weight:600;margin-top:4px">GitHub Releases Update (Dual-Node OTA)</div>
        <div id="gh-ota-info" class="sub">Firmware: loading...</div>
        <div class="r" style="gap:6px">
          <button class="btn-sec" onclick="checkGhOta()">Check GitHub</button>
          <button id="gh-ota-btn" class="p" onclick="installGhOta()" style="display:none">Install Update</button>
        </div>
        <progress id="gh-ota-prog" value="0" max="100" style="width:100%;display:none"></progress>
        <div id="gh-ota-msg" class="sub"></div>
        <div class="sub" style="font-weight:600;margin-top:4px">Manual Firmware Upload (OTA .bin)</div>
        <div class="r" style="gap:6px">
          <input id="ota-file" type="file" accept=".bin" style="flex:1"/>
          <button class="p" onclick="uploadOta()">Upload Firmware</button>
        </div>
        <progress id="ota-prog" value="0" max="100" style="width:100%;display:none"></progress>
        <div id="ota-msg" class="sub"></div>
      </div>
    </details>
  </div>
</div>
<script>
const M=["neutral","happy","excited","love","curious","confused","listening","speaking","sleepy","sad","frustrated","hungry","startled","angry"];
const mBtns=[];
function drawMoods(){mBtns.forEach(x=>x.b.className=x.m===curMood?"on":"");}
let curMood="neutral",msvc="ytmusic",mbr="chrome",mout="robot",rsta="lofi",musTab="free",ytAuthOk=false,spAuthOk=false;
["moods","wmoods"].forEach(id=>{
  const box=document.getElementById(id);
  M.forEach(m=>{const b=document.createElement("button");b.textContent=m;b.style.textTransform="capitalize";b.onclick=()=>face(m,null);box.appendChild(b);mBtns.push({b,m});});
});
drawMoods();
const PRESETS={
  gemini:["https://generativelanguage.googleapis.com/v1beta/openai","gemini-3.5-flash-lite"],
  openai:["https://api.openai.com/v1","gpt-4o-mini"],
  anthropic:["https://api.anthropic.com","claude-sonnet-4-20250514"],
  openrouter:["https://openrouter.ai/api/v1","google/gemini-2.5-flash"],
  groq:["https://api.groq.com/openai/v1","llama-3.3-70b-versatile"],
  deepseek:["https://api.deepseek.com/v1","deepseek-chat"],
  xai:["https://api.x.ai/v1","grok-3-mini"]
};
let wstep=1,inWiz=false,scanned=false;
function setView(w){
  inWiz=w;
  document.getElementById("wiz").classList.toggle("hid",!w);
  document.getElementById("home").classList.toggle("hid",w);
  document.getElementById("vtog").textContent=w?"Home":"Run Setup";
  if(w)drawStep();
}
function togView(){setView(!inWiz);}
function drawStep(){
  const titles=["Pick Your Look","Connect Wi-Fi","Robot Brain","Music Login","Ready!"];
  for(let i=1;i<=5;i++)document.getElementById("ws"+i).classList.toggle("hid",i!==wstep);
  document.getElementById("wcnt").textContent="Step "+wstep+" of 5";
  document.getElementById("wtit").textContent=titles[wstep-1];
  document.getElementById("wbk").classList.toggle("hid",wstep===1);
  document.getElementById("wnx").classList.toggle("hid",wstep===5);
  document.getElementById("wfn").classList.toggle("hid",wstep!==5);
  if(wstep===2&&!scanned){scanned=true;scanWifi();}
  if(wstep===5){
    document.getElementById("rc-col").textContent=document.getElementById("cp").value;
    document.getElementById("rc-net").textContent=document.getElementById("ssid").value||"Not set";
    document.getElementById("rc-ai").textContent=document.getElementById("mode").value==="relay"?"PC Companion":document.getElementById("aprov").value;
    document.getElementById("rc-mus").textContent=musLabel();
  }
}
function wgo(d){wstep=Math.max(1,Math.min(5,wstep+d));drawStep();}
function musLabel(){
  if(musTab==="free"){
    const u=document.getElementById("rurl").value.trim();
    return {lofi:"SomaFM: Groove Salad",chill:"SomaFM: Drone Zone",jazz:"SomaFM: Sonic Universe",custom:(u||"Custom Radio URL"),none:"No Music",bluetooth:"Bluetooth (Phone -> Grace)"}[rsta]||rsta;
  }
  if(msvc==="bluetooth")return "Bluetooth (Phone -> Grace)";
  if(msvc==="spotify")return spAuthOk?"Spotify (Signed in)":"Spotify (PC)";
  if(msvc==="pandora")return "Pandora (PC)";
  if(msvc==="auto")return "Free Radio / Skip";
  return ytAuthOk?"YouTube Premium (Signed in)":("YouTube Premium"+(mbr?" ("+mbr+")":" (Free YT)"));
}
function syncMusUi(){
  const lbl=musLabel();
  document.getElementById("hm-mus").textContent=lbl;
  const rc=document.getElementById("rc-mus");if(rc)rc.textContent=lbl;
}
function pickRadio(r){
  musTab="free";rsta=r;
  ["lofi","chill","jazz","custom","none","bluetooth"].forEach(k=>document.getElementById("rs-"+k).classList.toggle("sel",k===r));
  document.getElementById("rurl").classList.toggle("hid",r!=="custom");
  document.getElementById("bt-tip-s").classList.toggle("hid",r!=="bluetooth");
  syncMusUi();
}
function pickMus(s){
  musTab="hub";msvc=s;
  ["ytmusic","spotify","pandora","auto","bluetooth"].forEach(k=>document.getElementById("ms-"+k).classList.toggle("sel",k===s));
  document.getElementById("yt-box").classList.toggle("hid",s!=="ytmusic"&&s!=="youtube");
  document.getElementById("sp-tip-c").classList.toggle("hid",s!=="spotify");
  document.getElementById("bt-tip-c").classList.toggle("hid",s!=="bluetooth");
  if(s==="spotify"||s==="pandora")pickOut("pc");
  syncMusUi();
}
function openExternal(u){
  if(!u||!/^https?:\/\//i.test(String(u)))return;
  let w=null;
  try{w=window.open(u,"_blank");}catch(e){}
  if(w){try{w.opener=null;}catch(e){}}
  else{window.location.href=u;}
}
function pickBr(b,userClick=false){
  mbr=b;
  document.querySelectorAll("#mbrs button").forEach(el=>el.className=el.dataset.br===b?"on":"");
  const bg=document.getElementById("nb-yt-badge");
  if(bg&&!ytAuthOk)bg.textContent=b?("Connected via "+b[0].toUpperCase()+b.slice(1)):"Not signed in";
  syncMusUi();
  if(userClick){
    const msg=document.getElementById("nb-yt-msg");
    if(b){
      openExternal("https://music.youtube.com");
      msg.textContent="Opened music.youtube.com — sign in there if needed, then tap Next.";
    }else{
      msg.textContent="Using free YouTube without account login.";
    }
    const base=hubBase();
    if(!isApMode&&base){
      fetchJsonTimeout(base+"/api/music/auth/browser/connect",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({browser:b})}).catch(()=>{});
    }
  }
}
function pickOut(o){
  mout=o;
  document.getElementById("mo-robot").className=o==="robot"?"on":"";
  document.getElementById("mo-pc").className=o==="pc"?"on":"";
}
function showPw(){document.getElementById("pwwrap").classList.toggle("hid",!document.getElementById("ssid").value.trim());}
function pickBrain(mode,prov){
  document.getElementById("mode").value=mode;
  if(prov){document.getElementById("aprov").value=prov;pickProv();}
  ["gemini","openai","anthropic","relay"].forEach(k=>{
    document.getElementById("br-"+k).classList.toggle("sel",mode==="relay"?k==="relay":prov===k);
  });
  toggleMode();
}
function pickProv(){
  const p=document.getElementById("aprov").value;
  if(PRESETS[p]){document.getElementById("aurl").value=PRESETS[p][0];document.getElementById("amod").value=PRESETS[p][1];}
}
function showMusTab(t){
  musTab=t;
  const isHub=t==="hub";
  document.getElementById("mt-hub").className=isHub?"on":"";
  document.getElementById("mt-free").className=isHub?"":"on";
  document.getElementById("mus-companion").classList.toggle("hid",!isHub);
  document.getElementById("mus-standalone").classList.toggle("hid",isHub);
  syncMusUi();
}
let hubYtTimer=null,isApMode=false;
function syncHubIp(v){
  document.getElementById("rhost").value=v;
  const hi=document.getElementById("hub-ip");
  if(hi&&hi.value!==v)hi.value=v;
}
function hubBase(){
  let h=document.getElementById("rhost").value.trim().replace(/^https?:\/\//i,"").split("/")[0];
  if(h.includes(":")&&!h.startsWith("["))h=h.split(":")[0];
  return h?"http://"+h+":8080":"";
}
async function fetchJsonTimeout(url,opts,ms=3000){
  const ac=new AbortController();
  const id=setTimeout(()=>ac.abort(),ms);
  try{const r=await fetch(url,{...opts,signal:ac.signal});return await r.json();}
  finally{clearTimeout(id);}
}
async function checkHub(){
  const st=document.getElementById("hub-st"),msg=document.getElementById("hub-msg");
  if(isApMode){st.textContent="Wi-Fi needed";st.style.color="var(--wn)";msg.textContent="Finish Step 5 so Grace joins your Wi-Fi first, then check again.";return;}
  const base=hubBase();
  if(!base){st.textContent="Enter PC IP";st.style.color="var(--wn)";msg.textContent="Enter your PC's IP address (printed by Start Grace Companion.bat).";return;}
  st.textContent="Checking...";st.style.color="var(--m)";msg.textContent="";
  try{
    const d=await fetchJsonTimeout(base+"/api/music/auth/status",{});
    if(d.error)throw new Error(d.error);
    st.textContent="Connected";st.style.color="var(--ok)";
    msg.textContent="Companion Hub is online at "+base+".";
    if(d.ytmusic_connected){
      ytAuthOk=true;
      document.getElementById("nb-yt-out").classList.add("hid");
      document.getElementById("nb-yt-pend").classList.add("hid");
      document.getElementById("nb-yt-in").classList.remove("hid");
      document.getElementById("nb-yt-badge").textContent="Signed in";
      syncMusUi();
    }
    if(d.spotify_connected){spAuthOk=true;syncMusUi();}
  }catch(e){
    st.textContent="Offline";st.style.color="var(--wn)";
    msg.textContent="Could not reach "+base+". Make sure Start Grace Companion.bat is running on that PC.";
  }
}
async function startHubYtLogin(){
  const msg=document.getElementById("nb-yt-msg");
  if(isApMode){msg.textContent="Finish Step 5 so Grace joins your Wi-Fi first, then sign in at http://grace.local or your Companion Hub.";return;}
  const base=hubBase();
  if(!base){msg.textContent="Enter your PC's IP above and tap Check Hub first (after starting Start Grace Companion on your PC).";return;}
  msg.textContent="Contacting Companion Hub...";
  try{
    const d=await fetchJsonTimeout(base+"/api/music/auth/ytmusic/start",{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"});
    if(d.error){msg.textContent=d.error;return;}
    msg.textContent="";
    document.getElementById("nb-yt-out").classList.add("hid");
    document.getElementById("nb-yt-pend").classList.remove("hid");
    document.getElementById("nb-yt-code").textContent=d.user_code;
    const vUrl=(d.verification_url&&/^https?:\/\//i.test(String(d.verification_url)))?d.verification_url:"https://www.google.com/device";
    document.getElementById("nb-yt-url").href=vUrl;
    if(hubYtTimer)clearInterval(hubYtTimer);
    hubYtTimer=setInterval(async()=>{
      try{
        const p=await fetchJsonTimeout(base+"/api/music/auth/ytmusic/poll",{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"});
        if(p.status==="connected"){
          clearInterval(hubYtTimer);hubYtTimer=null;ytAuthOk=true;
          document.getElementById("nb-yt-pend").classList.add("hid");
          document.getElementById("nb-yt-in").classList.remove("hid");
          document.getElementById("nb-yt-badge").textContent="Signed in";
          syncMusUi();
        }else if(p.error||p.status==="expired"){
          clearInterval(hubYtTimer);hubYtTimer=null;
          msg.textContent=p.error||"Device code expired. Tap Sign in to try again.";
        }
      }catch(e){}
    },Math.max(2000,(d.interval||5)*1000));
  }catch(e){msg.textContent="Could not reach Companion Hub ("+base+"). Follow steps 1-3 above and tap Check Hub.";}
}
async function startHubSpLogin(){
  const msg=document.getElementById("nb-sp-msg");
  if(isApMode){msg.textContent="Finish Step 5 so Grace joins your Wi-Fi first, then sign in at http://grace.local or your Companion Hub.";return;}
  const base=hubBase();
  if(!base){msg.textContent="Enter your PC's IP above and tap Check Hub first (after starting Start Grace Companion on your PC).";return;}
  msg.textContent="Opening Spotify...";
  try{
    const d=await fetchJsonTimeout(base+"/api/music/auth/spotify/start",{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"});
    if(d.error){msg.textContent=d.error;return;}
    if(d.auth_url)openExternal(d.auth_url);
    msg.textContent="";
  }catch(e){msg.textContent="Could not reach Companion Hub ("+base+"). Follow steps 1-3 above and tap Check Hub.";}
}
async function disconnectHubAuth(svc){
  try{await fetch(hubBase()+"/api/music/auth/"+svc+"/disconnect",{method:"POST",headers:{"Content-Type":"application/json"},body:"{}"});}catch(e){}
  if(svc==="ytmusic")ytAuthOk=false;
  if(svc==="spotify")spAuthOk=false;
  document.getElementById("nb-yt-in").classList.add("hid");
  document.getElementById("nb-yt-out").classList.remove("hid");
  document.getElementById("nb-yt-badge").textContent="Not signed in";
  syncMusUi();
}
function toggleMode(){
  const d=document.getElementById("mode").value==="direct";
  document.getElementById("direct-box").style.display=d?"grid":"none";
  document.getElementById("relay-box").style.display=d?"none":"grid";
  showMusTab(d?"free":"hub");
  document.getElementById("hm-mus").textContent=musLabel();
}
function syncCol(c){
  document.getElementById("cp").value=c;document.getElementById("cp-h").value=c;
  document.getElementById("cdot-w").style.background=c;document.getElementById("cdot-h").style.background=c;
}
async function face(mood,color){
  const body={};if(mood){curMood=mood;drawMoods();body.mood=mood;}if(color){body.color=color;syncCol(color);}
  const r=await fetch("/api/face",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(body)});
  const d=await r.json();document.getElementById("fmsg").textContent=d.ok?"Updated Grace's eyes!":"Failed";
}
async function scanWifi(){
  document.getElementById("scmsg").textContent="Scanning...";
  const r=await fetch("/api/scan");const list=await r.json();
  const box=document.getElementById("nets");box.textContent="";
  document.getElementById("scmsg").textContent=list.length+" networks found";
  list.forEach(n=>{
    const d=document.createElement("div");d.className="net";
    const s1=document.createElement("span");s1.textContent=String(n.ssid||"");
    const s2=document.createElement("span");s2.textContent=`${n.rssi} dBm ${n.secure?"🔒":"🔓"}`;
    d.appendChild(s1);d.appendChild(s2);
    d.onclick=()=>{document.getElementById("ssid").value=n.ssid;showPw();};
    box.appendChild(d);
  });
}
async function loadCfg(){
  const c=await (await fetch("/api/config")).json();
  document.getElementById("ssid").value=c.wifi_ssid||"";showPw();
  document.getElementById("pwtag").textContent=c.wifi_pass_set?"(saved)":"";
  document.getElementById("rhost").value=c.relay_host||"";
  document.getElementById("hub-ip").value=c.relay_host||"";
  document.getElementById("rport").value=c.relay_port||8765;
  document.getElementById("aprov").value=c.ai_provider||"gemini";
  if(c.eye_color)syncCol(c.eye_color);
  pickBrain(c.conn_mode||"relay",c.ai_provider||"gemini");
  document.getElementById("aurl").value=c.ai_base_url||"https://generativelanguage.googleapis.com/v1beta/openai";
  document.getElementById("amod").value=c.ai_model||"gemini-3.5-flash-lite";
  document.getElementById("aktag").textContent=c.api_key_set?"(saved)":"";
  const rs=c.radio_station||"lofi";
  if(rs.startsWith("http")){document.getElementById("rurl").value=rs;pickRadio("custom");}
  else{pickRadio(rs);}
  pickMus(c.music_service||"ytmusic");
  pickBr(c.music_browser!==undefined?c.music_browser:"chrome");
  pickOut(c.music_output||"robot");
  const isRadio=c.music_service==="radio"||(c.conn_mode==="direct"&&c.music_service!=="ytmusic"&&c.music_service!=="spotify"&&c.music_service!=="pandora");
  showMusTab(isRadio?"free":"hub");
  return c;
}
async function saveCfg(){
  const svc=(musTab==="hub")?msvc:(rsta==="bluetooth"?"bluetooth":"radio");
  const p={
    wifi_ssid:document.getElementById("ssid").value.trim(),
    conn_mode:document.getElementById("mode").value,
    relay_host:document.getElementById("rhost").value.trim(),
    relay_port:Number(document.getElementById("rport").value||8765),
    ai_provider:document.getElementById("aprov").value,
    ai_base_url:document.getElementById("aurl").value.trim(),
    ai_model:document.getElementById("amod").value.trim(),
    eye_color:document.getElementById("cp").value,
    music_service:svc,
    music_browser:mbr,
    music_output:mout,
    radio_station:(rsta==="custom"?(document.getElementById("rurl").value.trim()||"lofi"):rsta)
  };
  const pw=document.getElementById("pass").value;if(pw)p.wifi_pass=pw;
  const ak=document.getElementById("akey").value.trim();if(ak)p.ai_api_key=ak;
  try{
    const r=await fetch("/api/save",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(p)});
    const d=await r.json().catch(()=>({}));
    document.getElementById("smsg").textContent=r.ok?"Saving & connecting to Wi-Fi...":(d.error||"Failed to save settings.");
  }catch(e){document.getElementById("smsg").textContent="Save failed.";}
}
async function sendChat(){
  const t=document.getElementById("chat-in").value.trim();if(!t)return;
  document.getElementById("chat-out").textContent="Thinking...";
  const r=await fetch("/api/chat",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({prompt:t})});
  const d=await r.json();document.getElementById("chat-out").textContent=d.reply||d.error||"Done";
}
async function showOnScreen(){
  const t=document.getElementById("chat-in").value.trim();if(!t)return;
  await fetch("/api/say",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({text:t})});
  document.getElementById("chat-out").textContent="Displayed under Grace's eyes!";
}
function battPct(v){
  if(!v||v<=0)return 0;
  const c=v>5?v/2:v;
  const pts=[[3.3,0],[3.5,10],[3.7,35],[3.85,60],[4.0,82],[4.2,100]];
  if(c<=3.3)return 0;if(c>=4.2)return 100;
  for(let i=1;i<pts.length;i++){if(c<=pts[i][0]){const[v0,p0]=pts[i-1],[v1,p1]=pts[i];return Math.round(p0+(c-v0)/(v1-v0)*(p1-p0));}}
  return 100;
}
async function loadStatus(){
  try{
    const s=await (await fetch("/api/status")).json();
    isApMode=!!s.ap_mode;
    document.getElementById("st").textContent=s.ap_mode?"Setup Needed":"Connected";
    document.getElementById("sub").textContent=`IP: ${s.ip}`;
    const v=Number(s.vbat||0);
    if(v>0){
      const p=battPct(v),bf=document.getElementById("bf");
      bf.style.width=p+"%";bf.style.background=p>=50?"var(--ok)":p>=20?"#f59e0b":"#ef4444";
      document.getElementById("bat-txt").textContent=`${p}% · ${v.toFixed(2)}V`;
    }else{document.getElementById("bat-txt").textContent="—";}
    return s;
  }catch(e){return null;}
}
async function loadPerf(){
  const box=document.getElementById("perf-box"),grid=document.getElementById("perf-grid");
  if(!box||!box.open||!grid)return;
  try{
    const p=await (await fetch("/api/perf")).json();
    const hp=p.heap_total?Math.round(p.heap_used*100/p.heap_total):0;
    const pp=p.psram_total?Math.round(p.psram_used*100/p.psram_total):0;
    const tf=(p.temp_c*9/5+32).toFixed(1);
    grid.textContent="";
    const addLine=(parts)=>{const d=document.createElement("div");parts.forEach(x=>{if(typeof x==="string")d.appendChild(document.createTextNode(x));else{const s=document.createElement("strong");s.textContent=String(x.b);d.appendChild(s);}});grid.appendChild(d);};
    addLine([{b:p.chip},` · ${p.cpu_mhz} MHz · Tasks: ${p.tasks} · FPS: ${p.fps} (SPI: ${p.spi_mhz} MHz)`]);
    addLine(["CPU: ",{b:`${p.cpu_pct}%`},` (C0 ${p.core0_pct}% / C1 ${p.core1_pct}%) · Temp: `,{b:`${p.temp_c}°C`},` (${tf}°F)`]);
    addLine(["RAM: ",{b:`${Math.round(p.heap_used/1024)}/${Math.round(p.heap_total/1024)} KB`},` (${hp}%) · PSRAM: `,{b:`${(p.psram_used/1048576).toFixed(1)}/${(p.psram_total/1048576).toFixed(1)} MB`},` (${pp}%)`]);
    addLine(["Power: ",{b:p.effective_profile||"balanced"},p.auto_saver_active?" (Auto <=20%)":"",` · Backlight: ${p.backlight_pct}% · Wi-Fi: ${p.wifi_rssi} dBm (${p.wifi_tx_dbm} dBm${p.wifi_sleep?", sleep":""}) · Up: ${p.uptime_s}s`]);
    ["performance","balanced","battery_saver"].forEach(m=>{
      const b=document.getElementById("pwr-"+m);
      if(b)b.className=(p.power_profile===m)?"p":"";
    });
    const cb=document.getElementById("pwr-auto20");
    if(cb)cb.checked=!!p.auto_battery_saver;
  }catch(e){}
}
async function setPower(profile){
  await fetch("/api/power",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({profile})});
  loadPerf();
}
async function setAuto20(enabled){
  await fetch("/api/power",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({auto_battery_saver:!!enabled})});
  loadPerf();
}
async function loadAgent(){
  const box=document.getElementById("agent-box");
  if(!box||!box.open)return;
  try{
    const [mRes,cRes]=await Promise.all([fetch("/api/memory"),fetch("/api/cron")]);
    const mj=await mRes.json(),cj=await cRes.json();
    const tEl=document.getElementById("agent-time");
    if(tEl)tEl.textContent="Local Time: "+(cj.time||"unsynced")+" ("+(cj.tz||"")+")";
    const tzEl=document.getElementById("tz-in");
    if(tzEl&&!tzEl.value&&cj.tz)tzEl.value=cj.tz;
    const mEl=document.getElementById("mem-list");
    if(mEl){
      const items=mj.memories||[];
      mEl.textContent="";
      if(!items.length){mEl.textContent="No memories saved.";}
      else{items.forEach(x=>{
        const row=document.createElement("div");row.className="row";row.style.cssText="justify-content:space-between;padding:3px 0";
        const sp=document.createElement("span");
        const b=document.createElement("b");b.textContent=String(x.key||"");
        sp.appendChild(b);sp.appendChild(document.createTextNode(": "+String(x.value||"")));
        const btn=document.createElement("button");btn.className="btn-sec";btn.style.cssText="padding:2px 8px";btn.textContent="x";
        btn.addEventListener("click",()=>delMem(String(x.key||"")));
        row.appendChild(sp);row.appendChild(btn);mEl.appendChild(row);
      });}
    }
    const cEl=document.getElementById("cron-list");
    if(cEl){
      const jobs=cj.jobs||[];
      cEl.textContent="";
      if(!jobs.length){cEl.textContent="No active timers or schedules.";}
      else{jobs.forEach(j=>{
        const when=j.kind==="daily"?(String(j.hour).padStart(2,"0")+":"+String(j.minute).padStart(2,"0")+" daily"):(j.remaining_s+"s left");
        const row=document.createElement("div");row.className="row";row.style.cssText="justify-content:space-between;padding:3px 0";
        const sp=document.createElement("span");sp.textContent=`#${j.id} [${when}] ${String(j.message||"")}`;
        const btn=document.createElement("button");btn.className="btn-sec";btn.style.cssText="padding:2px 8px";btn.textContent="x";
        btn.addEventListener("click",()=>delCron(j.id));
        row.appendChild(sp);row.appendChild(btn);cEl.appendChild(row);
      });}
    }
  }catch(e){}
}
async function saveTz(){
  const tz=document.getElementById("tz-in").value.trim();
  if(!tz)return;
  await fetch("/api/cron",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"tz",tz})});
  loadAgent();
}
async function saveMem(){
  const key=document.getElementById("mem-k").value.trim(),value=document.getElementById("mem-v").value.trim();
  if(!key||!value)return;
  await fetch("/api/memory",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"set",key,value})});
  document.getElementById("mem-k").value="";document.getElementById("mem-v").value="";
  loadAgent();
}
async function delMem(key){
  await fetch("/api/memory",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"delete",key})});
  loadAgent();
}
async function clearMem(){
  await fetch("/api/memory",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"clear"})});
  loadAgent();
}
async function addTimer(){
  const delay_seconds=parseInt(document.getElementById("cron-sec").value||"0",10);
  const message=document.getElementById("cron-msg").value.trim();
  if(!delay_seconds||!message)return;
  await fetch("/api/cron",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"timer",delay_seconds,message})});
  document.getElementById("cron-msg").value="";
  loadAgent();
}
async function addDaily(){
  const hm=(document.getElementById("cron-hm").value||"").split(":");
  const message=document.getElementById("cron-dmsg").value.trim();
  if(hm.length!==2||!message)return;
  const hour=parseInt(hm[0],10),minute=parseInt(hm[1],10);
  await fetch("/api/cron",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"daily",hour,minute,message})});
  document.getElementById("cron-dmsg").value="";
  loadAgent();
}
async function delCron(id){
  await fetch("/api/cron",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"delete",id})});
  loadAgent();
}
async function loadDisplay(){
  try{
    const [d,v]=await Promise.all([(await fetch("/api/display")).json(),(await fetch("/api/voice")).json()]);
    ["slow","normal","fast"].forEach(s=>{
      const b=document.getElementById("spd-"+s);
      if(b)b.className=(d.reading_speed===s)?"p":"";
    });
    const cb=document.getElementById("dclk-cb");
    if(cb)cb.checked=!!d.desk_clock;
    const vs=document.getElementById("vox-status");
    if(vs)vs.textContent=`Mode: ${v.active_mode} | Hardware Audio: ${v.audio_hw?"Ready":"Not Wired"} | State: ${v.state}`;
    const vh=document.getElementById("vox-hyb"),vt=document.getElementById("vox-tts"),vv=document.getElementById("vox-vad");
    if(vh)vh.checked=!!v.hybrid_enabled;
    if(vt)vt.checked=!!v.tts_enabled;
    if(vv)vv.checked=!!v.vad_enabled;
  }catch(e){}
}
async function tapToTalk(){
  const r=await fetch("/api/voice",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({action:"listen"})});
  const d=await r.json();
  const vs=document.getElementById("vox-status");
  if(vs&&!d.ok)vs.textContent="Tap to Talk requires I2S mic/amp + Wi-Fi + API key.";
  else loadDisplay();
}
async function saveVoiceCfg(){
  await fetch("/api/voice",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({
    hybrid_enabled:!!document.getElementById("vox-hyb").checked,
    tts_enabled:!!document.getElementById("vox-tts").checked,
    vad_enabled:!!document.getElementById("vox-vad").checked
  })});
  loadDisplay();
}
async function setReadSpd(reading_speed){
  await fetch("/api/display",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({reading_speed})});
  loadDisplay();
}
async function setDeskClk(desk_clock){
  await fetch("/api/display",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({desk_clock:!!desk_clock})});
  loadDisplay();
}
async function downloadBackup(){
  const msg=document.getElementById("bak-msg");
  try{
    const a=document.createElement("a");
    a.href="/api/backup?download=1";
    a.download="grace-backup.json";
    document.body.appendChild(a);
    a.click();
    a.remove();
    if(msg)msg.textContent="Backup downloaded!";
  }catch(e){
    try{
      const res=await fetch("/api/backup");
      const txt=await res.text();
      const blob=new Blob([txt],{type:"application/json"});
      const url=URL.createObjectURL(blob);
      const a=document.createElement("a");
      a.href=url;
      a.download="grace-backup.json";
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(()=>URL.revokeObjectURL(url),1000);
      if(msg)msg.textContent="Backup downloaded!";
    }catch(e2){if(msg)msg.textContent="Backup failed.";}
  }
}
async function restoreBackup(inp){
  const f=inp.files&&inp.files[0];if(!f)return;
  const msg=document.getElementById("bak-msg");
  try{
    const txt=await f.text();
    const r=await fetch("/api/backup",{method:"POST",headers:{"Content-Type":"application/json"},body:txt});
    const d=await r.json();
    if(msg)msg.textContent=d.ok?`Restored ${d.restored_memories||0} memories and ${d.restored_schedules||0} schedules!`:"Restore failed.";
    loadDisplay();loadAgent();loadPerf();loadCfg();
  }catch(e){if(msg)msg.textContent="Invalid backup file.";}
  inp.value="";
}
let ghOtaPoll=null;
function renderGhOta(d){
  const info=document.getElementById("gh-ota-info"),msg=document.getElementById("gh-ota-msg"),btn=document.getElementById("gh-ota-btn"),prog=document.getElementById("gh-ota-prog");
  if(!d)return;
  const na=d.node_a_attached?` · Node A: v${d.node_a_fw} (${d.node_a_target})`:" · Single-ESP32";
  if(info)info.textContent=`Node B: v${d.fw_version} (${d.fw_target})${na}`;
  if(msg)msg.textContent=d.message||"";
  if(btn)btn.style.display=(d.update_available&&!d.busy)?"inline-block":"none";
  if(prog){prog.style.display=d.busy?"block":"none";prog.value=d.progress||0;}
  if(d.busy&&!ghOtaPoll){ghOtaPoll=setInterval(loadGhOta,1200);}
  else if(!d.busy&&ghOtaPoll){clearInterval(ghOtaPoll);ghOtaPoll=null;}
}
async function loadGhOta(){try{const r=await fetch("/api/ota/status");renderGhOta(await r.json());}catch(e){}}
async function checkGhOta(){
  const msg=document.getElementById("gh-ota-msg");
  if(msg)msg.textContent="Checking GitHub Releases...";
  try{const r=await fetch("/api/ota/check",{method:"POST"});const d=await r.json();renderGhOta(d.status||d);}
  catch(e){if(msg)msg.textContent="GitHub check failed.";}
}
async function installGhOta(){
  if(!confirm("Install GitHub firmware update? Grace will reboot when finished."))return;
  const msg=document.getElementById("gh-ota-msg");
  if(msg)msg.textContent="Starting update...";
  try{const r=await fetch("/api/ota/install",{method:"POST"});const d=await r.json();renderGhOta(d.status||d);}
  catch(e){if(msg)msg.textContent="Failed to start update.";}
}
function uploadOta(){
  const inp=document.getElementById("ota-file"),msg=document.getElementById("ota-msg"),prog=document.getElementById("ota-prog");
  const f=inp.files&&inp.files[0];
  if(!f){if(msg)msg.textContent="Choose a firmware .bin file first.";return;}
  if(prog){prog.style.display="block";prog.value=0;}
  if(msg)msg.textContent="Uploading "+f.name+"...";
  const xhr=new XMLHttpRequest();
  xhr.open("POST","/update",true);
  xhr.upload.onprogress=e=>{if(e.lengthComputable&&prog)prog.value=Math.round(e.loaded*100/e.total);};
  xhr.onload=()=>{
    if(xhr.status===200){if(msg)msg.textContent="Update complete! Rebooting Grace...";}
    else{if(msg)msg.textContent="OTA failed: "+xhr.responseText;}
  };
  xhr.onerror=()=>{if(msg)msg.textContent="OTA upload error.";};
  const fd=new FormData();fd.append("update",f,f.name);
  xhr.send(fd);
}
(async()=>{const c=await loadCfg();const s=await loadStatus();setView(!c.wifi_ssid||(s&&s.ap_mode));setInterval(loadStatus,3000);setInterval(loadPerf,3000);setInterval(loadAgent,3000);})();
</script>
</body>
</html>)rawliteral";

void load_config_from_nvs() {
    lock_cfg();
    prefs.begin("wv_cfg", true);
    cfg.wifi_ssid   = prefs.getString("ssid", "");
    cfg.wifi_pass   = prefs.getString("pass", "");
    cfg.conn_mode   = prefs.getString("mode", "relay");
    const char* def_rhost = (strcmp(RELAY_HOST, "192.168.1.100") == 0) ? "" : RELAY_HOST;
    cfg.relay_host  = prefs.getString("rhost", def_rhost);
    cfg.relay_port  = prefs.getUShort("rport", RELAY_PORT);
    cfg.ai_provider = prefs.getString("aprov", "gemini");
    cfg.ai_api_key  = prefs.getString("akey", "");
    cfg.ai_base_url = prefs.getString("aurl", "https://generativelanguage.googleapis.com/v1beta/openai");
    cfg.ai_model    = prefs.getString("amod", "gemini-3.5-flash-lite");
    cfg.eye_color     = prefs.getString("color", "#00E5FF");
    cfg.music_service = prefs.getString("msvc", "ytmusic");
    cfg.music_browser = prefs.getString("mbr", "chrome");
    cfg.music_output  = prefs.getString("mout", "robot");
    cfg.radio_station = prefs.getString("rsta", "lofi");
    prefs.end();

    if (cfg.ai_provider == "gemini" && cfg.ai_model == "gemini-2.5-flash") {
        cfg.ai_model = "gemini-3.5-flash-lite";
        prefs.begin("wv_cfg", false);
        prefs.putString("amod", cfg.ai_model);
        prefs.end();
    }

    if (cfg.wifi_ssid.isEmpty() && strcmp(WIFI_SSID, "YOUR_WIFI_SSID") != 0) {
        cfg.wifi_ssid = WIFI_SSID;
        cfg.wifi_pass = WIFI_PASSWORD;
    }
    if (cfg.conn_mode != "direct" && cfg.conn_mode != "relay") {
        cfg.conn_mode = "relay";
    }
    sync_cfg_flags();
    unlock_cfg();
}

void save_config_to_nvs() {
    lock_cfg();
    prefs.begin("wv_cfg", false);
    prefs.putString("ssid", cfg.wifi_ssid);
    prefs.putString("pass", cfg.wifi_pass);
    prefs.putString("mode", cfg.conn_mode);
    prefs.putString("rhost", cfg.relay_host);
    prefs.putUShort("rport", cfg.relay_port);
    prefs.putString("aprov", cfg.ai_provider);
    prefs.putString("akey", cfg.ai_api_key);
    prefs.putString("aurl", cfg.ai_base_url);
    prefs.putString("amod", cfg.ai_model);
    prefs.putString("color", cfg.eye_color);
    prefs.putString("msvc", cfg.music_service);
    prefs.putString("mbr", cfg.music_browser);
    prefs.putString("mout", cfg.music_output);
    prefs.putString("rsta", cfg.radio_station);
    prefs.end();

    if (cfg.ai_provider == "gemini" && cfg.ai_model == "gemini-2.5-flash") {
        cfg.ai_model = "gemini-3.5-flash-lite";
        prefs.begin("wv_cfg", false);
        prefs.putString("amod", cfg.ai_model);
        prefs.end();
    }
    sync_cfg_flags();
    unlock_cfg();
}

void send_cors() {
    server.sendHeader("X-Content-Type-Options", "nosniff");
    server.sendHeader("Cache-Control", "no-store");
}

String extract_origin_host(const String& url) {
    String u = url;
    u.trim();
    if (u.isEmpty() || u.equalsIgnoreCase("null")) return "";
    int scheme = u.indexOf("://");
    int start = (scheme >= 0) ? (scheme + 3) : 0;
    int slash = u.indexOf('/', start);
    String host = (slash >= 0) ? u.substring(start, slash) : u.substring(start);
    host.trim();
    return host;
}

bool check_same_origin_header() {
    String origin = server.header("Origin");
    String src = origin;
    if (src.isEmpty()) src = server.header("Referer");
    if (src.isEmpty()) return true; // Non-browser clients / curl / Android native HTTP
    String h = extract_origin_host(src);
    if (h.isEmpty()) return false;
    String expected = server.hostHeader();
    expected.trim();
    if (expected.isEmpty()) return false;
    if (h.endsWith(":80")) h.remove(h.length() - 3);
    if (expected.endsWith(":80")) expected.remove(expected.length() - 3);
    return h.equalsIgnoreCase(expected);
}

bool verify_csrf_post(bool require_json) {
    if (!check_same_origin_header()) {
        server.send(403, "application/json", "{\"ok\":false,\"error\":\"Cross-origin POST rejected\"}");
        return false;
    }
    if (require_json) {
        String ct = server.header("Content-Type");
        ct.trim();
        ct.toLowerCase();
        if (!ct.startsWith("application/json")) {
            server.send(415, "application/json", "{\"ok\":false,\"error\":\"Expected application/json\"}");
            return false;
        }
    }
    return true;
}

void handle_root() {
    send_cors();
    server.send_P(200, "text/html; charset=utf-8", PORTAL_HTML);
}

void handle_scan() {
    send_cors();
    int n = WiFi.scanNetworks(false, false);
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < n; ++i) {
        String ssid = WiFi.SSID(i);
        if (ssid.isEmpty()) continue;
        bool dup = false;
        for (JsonObject existing : arr) {
            if (existing["ssid"] == ssid) { dup = true; break; }
        }
        if (dup) continue;
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = ssid;
        o["rssi"] = WiFi.RSSI(i);
        o["secure"] = (WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
    }
    WiFi.scanDelete();
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handle_get_config() {
    send_cors();
    DeviceConfig snap = setup_portal_config();
    JsonDocument doc;
    doc["wifi_ssid"]     = snap.wifi_ssid;
    doc["wifi_pass_set"] = !snap.wifi_pass.isEmpty();
    doc["conn_mode"]     = snap.conn_mode;
    doc["relay_host"]    = snap.relay_host;
    doc["relay_port"]    = snap.relay_port;
    doc["ai_provider"]   = snap.ai_provider;
    doc["ai_base_url"]   = snap.ai_base_url;
    doc["ai_model"]      = snap.ai_model;
    doc["api_key_set"]   = !snap.ai_api_key.isEmpty();
    doc["eye_color"]     = snap.eye_color;
    doc["music_service"] = snap.music_service;
    doc["music_browser"] = snap.music_browser;
    doc["music_output"]  = snap.music_output;
    doc["radio_station"] = snap.radio_station;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

bool is_valid_hex_color(const String& c) {
    if (c.length() != 7 || c[0] != '#') return false;
    for (int i = 1; i < 7; ++i) {
        if (!isxdigit(static_cast<unsigned char>(c[i]))) return false;
    }
    return true;
}

void handle_options() {
    send_cors();
    server.send(204, "text/plain", "");
}

void handle_get_status() {
    send_cors();
    const bool live_sta = (WiFi.status() == WL_CONNECTED);
    sta_connected = live_sta;
    JsonDocument doc;
    doc["ap_mode"]      = ap_active;
    doc["sta_ok"]       = live_sta;
    doc["ip"]           = live_sta ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    lock_cfg();
    doc["ssid"]         = cfg.wifi_ssid;
    doc["conn_mode"]    = cfg.conn_mode;
    unlock_cfg();
    lock_stat();
    doc["node_a_mode"]  = last_node_a_mode;
    unlock_stat();
    doc["ws_connected"] = ws_client_is_connected();
    float rep_vbat = grace_power_get_vbat();
    doc["vbat"]         = roundf(rep_vbat * 100.0f) / 100.0f;
    doc["vbat_source"]  = grace_power_get_vbat_source();
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handle_get_perf() {
    send_cors();
    server.send(200, "application/json", sys_perf_json());
}

void handle_get_power() {
    send_cors();
    server.send(200, "application/json", grace_power_json());
}

void handle_post_power() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }
    bool ok = true;
    if (!doc["profile"].isNull()) {
        ok = grace_power_set_profile(doc["profile"].as<String>());
    }
    if (!doc["auto_battery_saver"].isNull()) {
        grace_power_set_auto_saver(doc["auto_battery_saver"].as<bool>());
    }
    JsonDocument res;
    res["ok"] = ok;
    res["power"] = serialized(grace_power_json());
    String out;
    serializeJson(res, out);
    server.send(ok ? 200 : 400, "application/json", out);
}

void handle_get_display() {
    send_cors();
    server.send(200, "application/json", grace_display_json());
}

void handle_post_display() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }
    bool ok = true;
    if (!doc["reading_speed"].isNull()) {
        ok = grace_power_set_reading_speed(doc["reading_speed"].as<String>());
    }
    if (!doc["desk_clock"].isNull()) {
        grace_power_set_desk_clock(doc["desk_clock"].as<bool>());
    }
    JsonDocument res;
    res["ok"] = ok;
    res["display"] = serialized(grace_display_json());
    String out;
    serializeJson(res, out);
    server.send(ok ? 200 : 400, "application/json", out);
}

void handle_get_voice() {
    send_cors();
    server.send(200, "application/json", grace_voice_status_json());
}

void handle_post_voice() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }
    bool ok = true;
    String action = doc["action"] | "";
    if (action == "listen") {
        ok = grace_voice_trigger_listen();
    } else {
        JsonDocument cur;
        deserializeJson(cur, grace_voice_status_json());
        bool hyb = doc["hybrid_enabled"].isNull() ? (cur["hybrid_enabled"] | true) : doc["hybrid_enabled"].as<bool>();
        bool tts = doc["tts_enabled"].isNull() ? (cur["tts_enabled"] | true) : doc["tts_enabled"].as<bool>();
        bool vad = doc["vad_enabled"].isNull() ? (cur["vad_enabled"] | false) : doc["vad_enabled"].as<bool>();
        grace_voice_set_config(hyb, tts, vad);
    }
    JsonDocument res;
    res["ok"] = ok;
    res["voice"] = serialized(grace_voice_status_json());
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_get_backup() {
    send_cors();
    JsonDocument doc;
    doc["version"] = 1;
    lock_cfg();
    doc["eye_color"] = cfg.eye_color;
    unlock_cfg();
    doc["reading_speed"] = grace_power_get_reading_speed();
    doc["desk_clock"] = grace_power_get_desk_clock();
    doc["tz"] = grace_cron_get_tz();

    JsonObject pwr = doc["power"].to<JsonObject>();
    pwr["profile"] = grace_power_get_profile();
    pwr["auto_battery_saver"] = grace_power_get_auto_saver();

    JsonDocument mem_doc;
    deserializeJson(mem_doc, grace_memory_list_json());
    doc["memories"] = mem_doc["memories"];

    JsonDocument cron_doc;
    deserializeJson(cron_doc, grace_cron_list_json());
    JsonArray daily = doc["daily_jobs"].to<JsonArray>();
    for (JsonObject j : cron_doc["jobs"].as<JsonArray>()) {
        if (strcmp(j["kind"] | "", "daily") == 0) {
            JsonObject dj = daily.add<JsonObject>();
            dj["hour"] = j["hour"];
            dj["minute"] = j["minute"];
            dj["message"] = j["message"];
            dj["mood"] = j["mood"];
        }
    }

    String out;
    serializeJson(doc, out);
    if (server.hasArg("download") && server.arg("download") != "0") {
        server.sendHeader("Content-Disposition", "attachment; filename=\"grace-backup.json\"");
    }
    server.send(200, "application/json", out);
}

void handle_post_backup() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    if (grace_ota_is_busy()) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"OTA in progress\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }

    bool mem_valid = false;
    bool has_mem_arr = doc["memories"].is<JsonArray>();
    if (has_mem_arr) {
        JsonArray ma = doc["memories"].as<JsonArray>();
        if (ma.size() == 0) {
            mem_valid = true;
        } else {
            for (JsonObject m : ma) {
                if (strlen(m["key"] | "") > 0 && strlen(m["value"] | "") > 0) {
                    mem_valid = true;
                    break;
                }
            }
        }
    }
    bool cron_valid = false;
    bool has_cron_arr = doc["daily_jobs"].is<JsonArray>();
    if (has_cron_arr) {
        JsonArray ca = doc["daily_jobs"].as<JsonArray>();
        if (ca.size() == 0) {
            cron_valid = true;
        } else {
            for (JsonObject j : ca) {
                int h = j["hour"] | -1;
                int m = j["minute"] | -1;
                if (h >= 0 && h <= 23 && m >= 0 && m <= 59 && strlen(j["message"] | "") > 0) {
                    cron_valid = true;
                    break;
                }
            }
        }
    }
    if ((has_mem_arr && !mem_valid) || (has_cron_arr && !cron_valid)) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid backup entries\"}");
        return;
    }

    if (!doc["eye_color"].isNull()) {
        String col = doc["eye_color"].as<String>();
        if (is_valid_hex_color(col)) {
            lock_cfg();
            cfg.eye_color = col;
            unlock_cfg();
            save_config_to_nvs();
            uart_send_color(col.c_str());
        }
    }
    if (!doc["reading_speed"].isNull()) {
        grace_power_set_reading_speed(doc["reading_speed"].as<String>());
    }
    if (!doc["desk_clock"].isNull()) {
        grace_power_set_desk_clock(doc["desk_clock"].as<bool>());
    }
    if (!doc["tz"].isNull()) {
        grace_cron_set_tz(doc["tz"].as<String>());
    }
    if (doc["power"].is<JsonObject>()) {
        JsonObject pwr = doc["power"];
        if (!pwr["profile"].isNull()) grace_power_set_profile(pwr["profile"].as<String>());
        if (!pwr["auto_battery_saver"].isNull()) grace_power_set_auto_saver(pwr["auto_battery_saver"].as<bool>());
    }

    int mem_count = 0;
    if (has_mem_arr) {
        grace_memory_clear();
        for (JsonObject m : doc["memories"].as<JsonArray>()) {
            if (grace_memory_set(m["key"] | "", m["value"] | "")) {
                mem_count++;
            }
        }
    }

    int cron_count = 0;
    if (has_cron_arr) {
        grace_cron_clear_daily();
        for (JsonObject j : doc["daily_jobs"].as<JsonArray>()) {
            if (grace_cron_add_daily(j["hour"] | -1, j["minute"] | -1, j["message"] | "", j["mood"] | "happy") > 0) {
                cron_count++;
            }
        }
    }

    JsonDocument res;
    res["ok"] = true;
    res["restored_memories"] = mem_count;
    res["restored_schedules"] = cron_count;
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_ota_status() {
    send_cors();
    server.send(200, "application/json", grace_ota_status_json());
}

void handle_ota_check() {
    send_cors();
    if (!verify_csrf_post(false)) return;
    String err;
    bool ok = grace_ota_check_now(err);
    JsonDocument doc;
    doc["ok"] = ok;
    doc["error"] = err;
    JsonDocument st_doc;
    if (deserializeJson(st_doc, grace_ota_status_json()) == DeserializationError::Ok) {
        doc["status"] = st_doc.as<JsonVariantConst>();
    }
    String out;
    serializeJson(doc, out);
    server.send(ok ? 200 : 502, "application/json", out);
}

void handle_ota_install() {
    send_cors();
    if (!verify_csrf_post(false)) return;
    String err;
    bool ok = grace_ota_start_install(err);
    JsonDocument doc;
    doc["ok"] = ok;
    doc["error"] = err;
    JsonDocument st_doc;
    if (deserializeJson(st_doc, grace_ota_status_json()) == DeserializationError::Ok) {
        doc["status"] = st_doc.as<JsonVariantConst>();
    }
    String out;
    serializeJson(doc, out);
    server.send(ok ? 200 : 409, "application/json", out);
}

static bool manual_ota_active = false;
static bool manual_ota_ok = false;

void handle_ota_done() {
    send_cors();
    if (!verify_csrf_post(false)) return;
    if (!manual_ota_active) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"OTA busy or invalid upload\"}");
        return;
    }
    bool ok = manual_ota_ok && !Update.hasError();
    manual_ota_active = false;
    manual_ota_ok = false;
    grace_ota_end_manual();
    if (ok) {
        uart_send_emote("happy", 3000);
        uart_send_say("Update complete! Rebooting...", 0);
        server.send(200, "application/json", "{\"ok\":true}");
        reboot_at_ms = millis() + 800;
    } else {
        String err = Update.errorString();
        Update.abort();
        uart_send_emote("sad", 3000);
        server.send(500, "text/plain", err);
    }
}

void handle_ota_upload() {
    HTTPUpload& upload = server.upload();
    if (upload.status == UPLOAD_FILE_START) {
        if (!check_same_origin_header()) {
            manual_ota_active = false;
            manual_ota_ok = false;
            Serial.println("[OTA] Rejected cross-origin manual upload");
            return;
        }
        manual_ota_active = grace_ota_try_begin_manual();
        manual_ota_ok = false;
        if (!manual_ota_active) {
            Serial.println("[OTA] Rejected manual upload: OTA busy");
            return;
        }
        Serial.printf("[OTA] Start: %s\n", upload.filename.c_str());
        uart_send_emote("curious", 5000);
        uart_send_say("Updating firmware...", 0);
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
        } else {
            manual_ota_ok = true;
        }
    } else if (upload.status == UPLOAD_FILE_WRITE) {
        if (!manual_ota_active || !manual_ota_ok) return;
        if (upload.totalSize == 0 && upload.currentSize > 0 && upload.buf[0] != 0xE9) {
            Serial.println("[OTA] Invalid ESP32 image magic byte");
            manual_ota_ok = false;
            Update.abort();
            return;
        }
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
            manual_ota_ok = false;
        }
    } else if (upload.status == UPLOAD_FILE_END) {
        if (!manual_ota_active || !manual_ota_ok) return;
        if (Update.end(true)) {
            Serial.printf("[OTA] Success: %u bytes\n", upload.totalSize);
        } else {
            Update.printError(Serial);
            manual_ota_ok = false;
        }
    } else if (upload.status == UPLOAD_FILE_ABORTED) {
        if (manual_ota_active) {
            Update.abort();
            manual_ota_active = false;
            manual_ota_ok = false;
            grace_ota_end_manual();
            uart_send_emote("sad", 3000);
        }
    }
}

void handle_face() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false}");
        return;
    }
    if (!doc["color"].isNull()) {
        String c = doc["color"].as<String>();
        if (is_valid_hex_color(c)) {
            lock_cfg();
            cfg.eye_color = c;
            prefs.begin("wv_cfg", false);
            prefs.putString("color", cfg.eye_color);
            prefs.end();

            if (cfg.ai_provider == "gemini" && cfg.ai_model == "gemini-2.5-flash") {
                cfg.ai_model = "gemini-3.5-flash-lite";
                prefs.begin("wv_cfg", false);
                prefs.putString("amod", cfg.ai_model);
                prefs.end();
            }
            sync_cfg_flags();
            unlock_cfg();
            uart_send_color(c.c_str());
        }
    }
    if (!doc["mood"].isNull()) {
        uart_send_emote(doc["mood"].as<const char*>(), 4000);
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

void handle_chat() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) || doc["prompt"].isNull()) {
        server.send(400, "application/json", "{\"error\":\"Missing prompt\"}");
        return;
    }
    lock_cfg();
    const bool missing_key = cfg.ai_api_key.isEmpty();
    unlock_cfg();
    if ((WiFi.status() != WL_CONNECTED) || missing_key) {
        server.send(400, "application/json", "{\"error\":\"Connect to Wi-Fi and add an AI API key first\"}");
        return;
    }
    String reply = direct_ai_prompt(doc["prompt"].as<const char*>());
    JsonDocument res;
    res["reply"] = reply;
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_say() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) || doc["text"].isNull()) {
        server.send(400, "application/json", "{\"ok\":false}");
        return;
    }
    const char* txt = doc["text"] | "";
    uint32_t ms = doc["ms"] | 0;
    uart_send_say(txt, ms);
    server.send(200, "application/json", "{\"ok\":true}");
}

void handle_pair() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    if (grace_ota_is_busy()) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"OTA in progress\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
        return;
    }
    String host = doc["relay_host"] | "";
    host.trim();
    if (host.isEmpty()) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing relay_host\"}");
        return;
    }
    uint16_t port = doc["relay_port"] | 8765;
    if (port == 0) {
        server.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid relay_port\"}");
        return;
    }
    lock_cfg();
    cfg.conn_mode = "relay";
    cfg.relay_host = host;
    cfg.relay_port = port;
    save_config_to_nvs();
    unlock_cfg();
    if (WiFi.status() == WL_CONNECTED) {
        ws_client_init(host.c_str(), port, RELAY_PATH);
    }
    JsonDocument res;
    res["ok"] = true;
    res["relay_host"] = host;
    res["relay_port"] = port;
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_get_memory() {
    send_cors();
    server.send(200, "application/json", grace_memory_list_json());
}

void handle_post_memory() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }
    String action = doc["action"] | "set";
    bool ok = false;
    if (action == "set") {
        ok = grace_memory_set(doc["key"] | "", doc["value"] | "");
    } else if (action == "delete") {
        ok = grace_memory_delete(doc["key"] | "");
    } else if (action == "clear") {
        grace_memory_clear();
        ok = true;
    }
    JsonDocument res;
    res["ok"] = ok;
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_get_cron() {
    send_cors();
    server.send(200, "application/json", grace_cron_list_json());
}

void handle_post_cron() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) != DeserializationError::Ok) {
        server.send(400, "application/json", "{\"error\":\"bad json\"}");
        return;
    }
    String action = doc["action"] | "";
    JsonDocument res;
    if (action == "timer") {
        uint32_t id = grace_cron_add_timer(doc["delay_seconds"] | 0, doc["message"] | "", doc["mood"] | "happy");
        res["ok"] = (id > 0);
        res["id"] = id;
    } else if (action == "daily") {
        uint32_t id = grace_cron_add_daily(doc["hour"] | -1, doc["minute"] | -1, doc["message"] | "", doc["mood"] | "happy");
        res["ok"] = (id > 0);
        res["id"] = id;
    } else if (action == "delete") {
        res["ok"] = grace_cron_delete(doc["id"] | 0);
    } else if (action == "tz") {
        res["ok"] = grace_cron_set_tz(doc["tz"] | "");
    } else {
        res["ok"] = false;
        res["error"] = "unknown action";
    }
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_save() {
    send_cors();
    if (!verify_csrf_post(true)) return;
    if (grace_ota_is_busy()) {
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"OTA in progress\"}");
        return;
    }
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false}");
        return;
    }
    lock_cfg();
    DeviceConfig next = cfg;
    if (!doc["wifi_ssid"].isNull())  next.wifi_ssid   = doc["wifi_ssid"].as<String>();
    if (!doc["wifi_pass"].isNull() && strlen(doc["wifi_pass"] | "") > 0) next.wifi_pass = doc["wifi_pass"].as<String>();
    if (!doc["conn_mode"].isNull())  next.conn_mode   = doc["conn_mode"].as<String>();
    if (!doc["relay_host"].isNull()) next.relay_host  = doc["relay_host"].as<String>();
    if (!doc["relay_port"].isNull()) {
        uint16_t rp = doc["relay_port"].as<uint16_t>();
        if (rp > 0) next.relay_port = rp;
    }
    if (!doc["ai_provider"].isNull())next.ai_provider = doc["ai_provider"].as<String>();
    String prev_base_url = next.ai_base_url;
    if (!doc["ai_base_url"].isNull()) {
        String burl = doc["ai_base_url"].as<String>();
        burl.trim();
        if (burl.isEmpty() || burl.startsWith("https://") || burl.startsWith("http://")) {
            next.ai_base_url = burl;
        }
    }
    if (!doc["ai_model"].isNull())   next.ai_model    = doc["ai_model"].as<String>();
    const char* new_key = doc["ai_api_key"] | "";
    if (strlen(new_key) > 0) {
        next.ai_api_key = String(new_key);
    } else if (next.ai_base_url != prev_base_url) {
        // Clear stored API key if endpoint URL changed without supplying a new key
        next.ai_api_key = "";
    }
    if (!doc["eye_color"].isNull()) {
        String ec = doc["eye_color"].as<String>();
        if (is_valid_hex_color(ec)) next.eye_color = ec;
    }
    if (!doc["music_service"].isNull()) next.music_service = doc["music_service"].as<String>();
    if (!doc["music_browser"].isNull()) next.music_browser = doc["music_browser"].as<String>();
    if (!doc["music_output"].isNull())  next.music_output  = doc["music_output"].as<String>();
    if (!doc["radio_station"].isNull()) next.radio_station = doc["radio_station"].as<String>();

    if (grace_ota_is_busy()) {
        unlock_cfg();
        server.send(409, "application/json", "{\"ok\":false,\"error\":\"OTA in progress\"}");
        return;
    }
    cfg = next;
    save_config_to_nvs();
    unlock_cfg();
    server.send(200, "application/json", "{\"ok\":true}");
    reboot_at_ms = millis() + 800;
}

void start_mdns() {
    MDNS.end();
    if (MDNS.begin("grace")) {
        MDNS.addService("http", "tcp", 80);
        mdns_started = true;
        Serial.printf("[Grace] mDNS ready: http://grace.local (%s)\n",
                      WiFi.localIP().toString().c_str());
    } else {
        mdns_started = false;
        Serial.println("[Grace] mDNS start failed");
    }
}

} // namespace

void setup_portal_init() {
    ensure_cfg_mutex();
    ensure_stat_mutex();
    load_config_from_nvs();

    WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) {
        mdns_needs_restart = true;
    }, ARDUINO_EVENT_WIFI_STA_GOT_IP);

    if (!cfg.wifi_ssid.isEmpty()) {
        WiFi.mode(WIFI_STA);
        WiFi.setHostname("grace");
        WiFi.begin(cfg.wifi_ssid.c_str(), cfg.wifi_pass.c_str());
        uint32_t start = millis();
        while (WiFi.status() != WL_CONNECTED && (millis() - start) < 12000) {
            delay(250);
        }
        sta_connected = (WiFi.status() == WL_CONNECTED);
    }

    if (!sta_connected) {
        ap_active = true;
        WiFi.mode(WIFI_AP_STA);
        WiFi.softAP("Grace-Setup");
        dns.start(53, "*", WiFi.softAPIP());
    } else {
        ap_active = false;
        mdns_needs_restart = false;
        start_mdns();
    }

    server.on("/", HTTP_GET, handle_root);
    server.on("/api/scan", HTTP_GET, handle_scan);
    server.on("/api/config", HTTP_GET, handle_get_config);
    server.on("/api/status", HTTP_GET, handle_get_status);
    server.on("/api/status", HTTP_OPTIONS, handle_options);
    server.on("/api/perf", HTTP_GET, handle_get_perf);
    server.on("/api/perf", HTTP_OPTIONS, handle_options);
    server.on("/api/power", HTTP_GET, handle_get_power);
    server.on("/api/power", HTTP_POST, handle_post_power);
    server.on("/api/power", HTTP_OPTIONS, handle_options);
    server.on("/api/display", HTTP_GET, handle_get_display);
    server.on("/api/display", HTTP_POST, handle_post_display);
    server.on("/api/display", HTTP_OPTIONS, handle_options);
    server.on("/api/voice", HTTP_GET, handle_get_voice);
    server.on("/api/voice", HTTP_POST, handle_post_voice);
    server.on("/api/voice", HTTP_OPTIONS, handle_options);
    server.on("/api/backup", HTTP_GET, handle_get_backup);
    server.on("/api/backup", HTTP_POST, handle_post_backup);
    server.on("/api/backup", HTTP_OPTIONS, handle_options);
    server.on("/api/ota/status", HTTP_GET, handle_ota_status);
    server.on("/api/ota/status", HTTP_OPTIONS, handle_options);
    server.on("/api/ota/check", HTTP_POST, handle_ota_check);
    server.on("/api/ota/check", HTTP_OPTIONS, handle_options);
    server.on("/api/ota/install", HTTP_POST, handle_ota_install);
    server.on("/api/ota/install", HTTP_OPTIONS, handle_options);
    server.on("/update", HTTP_POST, handle_ota_done, handle_ota_upload);
    server.on("/update", HTTP_OPTIONS, handle_options);
    server.on("/api/memory", HTTP_GET, handle_get_memory);
    server.on("/api/memory", HTTP_POST, handle_post_memory);
    server.on("/api/memory", HTTP_OPTIONS, handle_options);
    server.on("/api/cron", HTTP_GET, handle_get_cron);
    server.on("/api/cron", HTTP_POST, handle_post_cron);
    server.on("/api/cron", HTTP_OPTIONS, handle_options);
    server.on("/api/face", HTTP_POST, handle_face);
    server.on("/api/face", HTTP_OPTIONS, handle_options);
    server.on("/api/chat", HTTP_POST, handle_chat);
    server.on("/api/say", HTTP_POST, handle_say);
    server.on("/api/say", HTTP_OPTIONS, handle_options);
    server.on("/api/pair", HTTP_POST, handle_pair);
    server.on("/api/pair", HTTP_OPTIONS, handle_options);
    server.on("/api/save", HTTP_POST, handle_save);
    server.onNotFound([]() {
        send_cors();
        if (ap_active) {
            server.sendHeader("Location", "http://192.168.4.1/", true);
            server.send(302, "text/plain", "");
        } else {
            server.send(404, "text/plain", "Not found");
        }
    });
    const char* hdr_keys[] = {"Origin", "Referer", "Content-Type"};
    server.collectHeaders(hdr_keys, 3);
    server.begin();
}

void setup_portal_loop() {
    if (ap_active) {
        dns.processNextRequest();
        if (WiFi.status() == WL_CONNECTED) {
            lock_cfg();
            const bool has_ssid = !cfg.wifi_ssid.isEmpty();
            const String cmode = cfg.conn_mode;
            const String rhost = cfg.relay_host;
            const uint16_t rport = cfg.relay_port;
            unlock_cfg();
            if (has_ssid) {
                dns.stop();
                WiFi.softAPdisconnect(true);
                WiFi.mode(WIFI_STA);
                ap_active = false;
                sta_connected = true;
                mdns_needs_restart = false;
                start_mdns();
                if (cmode == "relay" && !rhost.isEmpty()) {
                    ws_client_init(rhost.c_str(), rport, RELAY_PATH);
                }
                if (cmode == "direct" || grace_voice_is_hybrid_ready()) {
                    direct_ai_init();
                }
            }
        }
    } else {
        const bool live_sta = (WiFi.status() == WL_CONNECTED);
        if (live_sta && (!sta_connected || mdns_needs_restart || !mdns_started)) {
            sta_connected = true;
            mdns_needs_restart = false;
            start_mdns();
        } else if (!live_sta && sta_connected) {
            sta_connected = false;
        }
    }
    server.handleClient();
    if (reboot_at_ms > 0 && static_cast<int32_t>(millis() - reboot_at_ms) >= 0) {
        ESP.restart();
    }
}

bool setup_portal_sta_connected() { return (WiFi.status() == WL_CONNECTED); }
bool setup_portal_ap_active() { return ap_active; }
DeviceConfig setup_portal_config() {
    lock_cfg();
    DeviceConfig copy = cfg;
    unlock_cfg();
    return copy;
}

bool setup_portal_is_direct_mode() { return cfg_is_direct; }
bool setup_portal_has_api_key() { return cfg_has_api_key; }

void setup_portal_update_node_a_stat(const char* line) {
    JsonDocument doc;
    if (deserializeJson(doc, line)) return;
    if (strcmp(doc["t"] | "", "stat") == 0) {
        lock_stat();
        last_vbat = doc["vbat"] | 0.0f;
        last_node_a_mode = doc["mode"] | "OFFLINE";
        const float vbat_snap = last_vbat;
        unlock_stat();
        grace_power_update_vbat(vbat_snap);
        if (vbat_snap > 0.5f) {
            float cell_v = (vbat_snap > 5.0f) ? (vbat_snap * 0.5f) : vbat_snap;
            static uint32_t last_hungry_ms = 0;
            uint32_t now = millis();
            if (cell_v < 3.55f && (now - last_hungry_ms) >= 15000U) {
                last_hungry_ms = now;
                local_eyes_set_mood("hungry", 5000);
            }
        }
    }
}
