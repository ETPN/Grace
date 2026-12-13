#include "setup_portal.h"
#include "config.h"
#include "uart_bridge.h"
#include "ws_client.h"
#include "direct_ai.h"

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ArduinoJson.h>

namespace {

Preferences prefs;
WebServer server(80);
DNSServer dns;
DeviceConfig cfg;

bool sta_connected = false;
bool ap_active = false;
uint32_t reboot_at_ms = 0;

float last_vbat = 0.0f;
String last_node_a_mode = "OFFLINE";

const char PORTAL_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>WannaBeVector Setup</title>
<style>
:root{color-scheme:dark;--bg:#0b0f14;--card:#131a22;--b:#233040;--fg:#e6edf3;--m:#8b9bb0;--a:#00e5ff;--ok:#22c55e}
*{box-sizing:border-box}body{margin:0;font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--fg);padding:14px}
.w{max-width:680px;margin:0 auto;display:grid;gap:14px}
.c{background:var(--card);border:1px solid var(--b);border-radius:12px;padding:14px;display:grid;gap:10px}
h1{margin:0;font-size:18px;display:flex;justify-content:space-between;align-items:center}
h2{margin:0;font-size:13px;text-transform:uppercase;letter-spacing:.06em;color:var(--m)}
.r{display:flex;flex-wrap:wrap;gap:8px;align-items:center}
button{cursor:pointer;border:1px solid var(--b);background:#1a2430;color:var(--fg);padding:7px 11px;border-radius:8px;font-size:13px}
button.p{background:var(--a);color:#041016;border-color:transparent;font-weight:700}
button.sw{width:26px;height:26px;border-radius:50%;padding:0}
input,select{width:100%;padding:8px 10px;border-radius:8px;border:1px solid var(--b);background:#0d131a;color:var(--fg);font-size:13px}
input[type=color]{width:44px;height:32px;padding:2px}
label{display:grid;gap:4px;font-size:12px;color:var(--m)}
.nets{display:grid;gap:6px;max-height:170px;overflow-y:auto}
.net{display:flex;justify-content:space-between;padding:8px 10px;border:1px solid var(--b);border-radius:8px;background:#0d131a;cursor:pointer;font-size:13px}
.net:hover{border-color:var(--a)}
.msg{font-size:12px;color:var(--a);min-height:16px}
.tag{font-size:11px;padding:3px 8px;border-radius:999px;border:1px solid var(--b);color:var(--m)}
</style>
</head>
<body>
<div class="w">
  <div class="c">
    <h1>WannaBeVector <span id="st" class="tag">Loading...</span></h1>
    <div id="sub" style="font-size:12px;color:var(--m)"></div>
  </div>

  <div class="c">
    <h2>1. Eyes &amp; Color Studio (Works Offline)</h2>
    <div class="r" id="moods"></div>
    <div class="r">
      <button class="sw" style="background:#00E5FF" onclick="face(null,'#00E5FF')"></button>
      <button class="sw" style="background:#00FF66" onclick="face(null,'#00FF66')"></button>
      <button class="sw" style="background:#FFB300" onclick="face(null,'#FFB300')"></button>
      <button class="sw" style="background:#C060FF" onclick="face(null,'#C060FF')"></button>
      <input id="cp" type="color" value="#00E5FF" onchange="face(null,this.value)"/>
    </div>
    <div id="fmsg" class="msg"></div>
  </div>

  <div class="c">
    <h2>2. 2.4 GHz Wi-Fi Network</h2>
    <div class="r">
      <button onclick="scanWifi()">Scan Wi-Fi</button>
      <span id="scmsg" style="font-size:12px;color:var(--m)"></span>
    </div>
    <div id="nets" class="nets"></div>
    <label>SSID <input id="ssid" placeholder="Select from scan or type SSID"/></label>
    <label>Password <span id="pwtag" style="color:var(--ok)"></span><input id="pass" type="password" placeholder="Leave blank to keep saved"/></label>
  </div>

  <div class="c">
    <h2>3. AI Connection Mode</h2>
    <label>Mode
      <select id="mode" onchange="toggleMode()">
        <option value="direct">Standalone Direct-Cloud (No PC Required)</option>
        <option value="relay">Optional LAN Relay (PC / Ollama / PC Music)</option>
      </select>
    </label>
    <div id="relay-box" style="display:grid;gap:8px">
      <label>Relay PC IP / Host <input id="rhost" placeholder="192.168.1.100"/></label>
      <label>Relay WebSocket Port <input id="rport" type="number" value="8765"/></label>
    </div>
    <div id="direct-box" style="display:grid;gap:8px">
      <label>AI Provider
        <select id="aprov" onchange="pickProv()">
          <option value="gemini">Google Gemini (Default)</option>
          <option value="openai">OpenAI</option>
          <option value="anthropic">Anthropic Claude</option>
          <option value="openrouter">OpenRouter</option>
          <option value="groq">Groq</option>
          <option value="deepseek">DeepSeek</option>
          <option value="xai">xAI (Grok)</option>
          <option value="custom">Custom OpenAI-Compatible</option>
        </select>
      </label>
      <label>API Base URL
        <input id="aurl" placeholder="https://generativelanguage.googleapis.com/v1beta/openai"/>
      </label>
      <label>Model <input id="amod" placeholder="gemini-2.5-flash"/></label>
      <label>API Key <span id="aktag" style="color:var(--ok)"></span>
        <input id="akey" type="password" placeholder="Leave blank to keep saved key"/>
      </label>
    </div>
    <div class="r">
      <button class="p" onclick="saveCfg()">Save &amp; Reboot</button>
      <span id="smsg" class="msg"></span>
    </div>
  </div>

  <div class="c" id="chat-box">
    <h2>4. Standalone Quick Chat (Direct-Cloud)</h2>
    <div class="r">
      <input id="chat-in" placeholder="Say hi or ask Vector to smile..." style="flex:1"/>
      <button class="p" onclick="sendChat()">Send</button>
    </div>
    <div id="chat-out" class="msg"></div>
  </div>
</div>
<script>
const M=["neutral","happy","curious","listening","speaking","sleepy","startled","angry"];
const mb=document.getElementById("moods");
M.forEach(m=>{const b=document.createElement("button");b.textContent=m;b.onclick=()=>face(m,null);mb.appendChild(b);});
const PRESETS={
  gemini:["https://generativelanguage.googleapis.com/v1beta/openai","gemini-2.5-flash"],
  openai:["https://api.openai.com/v1","gpt-4o-mini"],
  anthropic:["https://api.anthropic.com","claude-sonnet-4-20250514"],
  openrouter:["https://openrouter.ai/api/v1","google/gemini-2.5-flash"],
  groq:["https://api.groq.com/openai/v1","llama-3.3-70b-versatile"],
  deepseek:["https://api.deepseek.com/v1","deepseek-chat"],
  xai:["https://api.x.ai/v1","grok-3-mini"]
};
function pickProv(){
  const p=document.getElementById("aprov").value;
  if(PRESETS[p]){document.getElementById("aurl").value=PRESETS[p][0];document.getElementById("amod").value=PRESETS[p][1];}
}
function toggleMode(){
  const d=document.getElementById("mode").value==="direct";
  document.getElementById("direct-box").style.display=d?"grid":"none";
  document.getElementById("relay-box").style.display=d?"none":"grid";
}
async function face(mood,color){
  const body={};if(mood)body.mood=mood;if(color){body.color=color;document.getElementById("cp").value=color;}
  const r=await fetch("/api/face",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(body)});
  const d=await r.json();document.getElementById("fmsg").textContent=d.ok?"Updated Node A eyes":"Failed";
}
async function scanWifi(){
  document.getElementById("scmsg").textContent="Scanning...";
  const r=await fetch("/api/scan");const list=await r.json();
  const box=document.getElementById("nets");box.innerHTML="";
  document.getElementById("scmsg").textContent=list.length+" networks found";
  list.forEach(n=>{
    const d=document.createElement("div");d.className="net";
    d.innerHTML=`<span>${n.ssid}</span><span>${n.rssi} dBm ${n.secure?"🔒":"🔓"}</span>`;
    d.onclick=()=>{document.getElementById("ssid").value=n.ssid;};
    box.appendChild(d);
  });
}
async function loadCfg(){
  const c=await (await fetch("/api/config")).json();
  document.getElementById("ssid").value=c.wifi_ssid||"";
  document.getElementById("pwtag").textContent=c.wifi_pass_set?"(saved)":"";
  document.getElementById("mode").value=c.conn_mode||"relay";
  document.getElementById("rhost").value=c.relay_host||"";
  document.getElementById("rport").value=c.relay_port||8765;
  document.getElementById("aprov").value=c.ai_provider||"gemini";
  document.getElementById("aurl").value=c.ai_base_url||"https://generativelanguage.googleapis.com/v1beta/openai";
  document.getElementById("amod").value=c.ai_model||"gemini-2.5-flash";
  document.getElementById("aktag").textContent=c.api_key_set?"(saved)":"";
  if(c.eye_color)document.getElementById("cp").value=c.eye_color;
  toggleMode();
}
async function saveCfg(){
  const p={
    wifi_ssid:document.getElementById("ssid").value.trim(),
    conn_mode:document.getElementById("mode").value,
    relay_host:document.getElementById("rhost").value.trim(),
    relay_port:Number(document.getElementById("rport").value||8765),
    ai_provider:document.getElementById("aprov").value,
    ai_base_url:document.getElementById("aurl").value.trim(),
    ai_model:document.getElementById("amod").value.trim(),
    eye_color:document.getElementById("cp").value
  };
  const pw=document.getElementById("pass").value;if(pw)p.wifi_pass=pw;
  const ak=document.getElementById("akey").value.trim();if(ak)p.ai_api_key=ak;
  await fetch("/api/save",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(p)});
  document.getElementById("smsg").textContent="Saved! Rebooting...";
}
async function sendChat(){
  const t=document.getElementById("chat-in").value.trim();if(!t)return;
  document.getElementById("chat-out").textContent="Thinking...";
  const r=await fetch("/api/chat",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({prompt:t})});
  const d=await r.json();document.getElementById("chat-out").textContent=d.reply||d.error||"Done";
}
async function loadStatus(){
  try{
    const s=await (await fetch("/api/status")).json();
    document.getElementById("st").textContent=s.ap_mode?"AP Setup":"Wi-Fi OK";
    document.getElementById("sub").textContent=`IP: ${s.ip} | Mode: ${s.conn_mode} | Node A: ${s.node_a_mode} | VBAT: ${s.vbat}V`;
  }catch(e){}
}
loadCfg();loadStatus();setInterval(loadStatus,3000);
</script>
</body>
</html>)rawliteral";

void load_config_from_nvs() {
    prefs.begin("wv_cfg", true);
    cfg.wifi_ssid   = prefs.getString("ssid", "");
    cfg.wifi_pass   = prefs.getString("pass", "");
    cfg.conn_mode   = prefs.getString("mode", "relay");
    cfg.relay_host  = prefs.getString("rhost", RELAY_HOST);
    cfg.relay_port  = prefs.getUShort("rport", RELAY_PORT);
    cfg.ai_provider = prefs.getString("aprov", "gemini");
    cfg.ai_api_key  = prefs.getString("akey", "");
    cfg.ai_base_url = prefs.getString("aurl", "https://generativelanguage.googleapis.com/v1beta/openai");
    cfg.ai_model    = prefs.getString("amod", "gemini-2.5-flash");
    cfg.eye_color   = prefs.getString("color", "#00E5FF");
    prefs.end();

    if (cfg.wifi_ssid.isEmpty() && strcmp(WIFI_SSID, "YOUR_WIFI_SSID") != 0) {
        cfg.wifi_ssid = WIFI_SSID;
        cfg.wifi_pass = WIFI_PASSWORD;
    }
    if (cfg.conn_mode != "direct" && cfg.conn_mode != "relay") {
        cfg.conn_mode = "relay";
    }
}

void save_config_to_nvs() {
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
    prefs.end();
}

void handle_root() {
    server.send_P(200, "text/html", PORTAL_HTML);
}

void handle_scan() {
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
    JsonDocument doc;
    doc["wifi_ssid"]     = cfg.wifi_ssid;
    doc["wifi_pass_set"] = !cfg.wifi_pass.isEmpty();
    doc["conn_mode"]     = cfg.conn_mode;
    doc["relay_host"]    = cfg.relay_host;
    doc["relay_port"]    = cfg.relay_port;
    doc["ai_provider"]   = cfg.ai_provider;
    doc["ai_base_url"]   = cfg.ai_base_url;
    doc["ai_model"]      = cfg.ai_model;
    doc["api_key_set"]   = !cfg.ai_api_key.isEmpty();
    doc["eye_color"]     = cfg.eye_color;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handle_get_status() {
    JsonDocument doc;
    doc["ap_mode"]      = ap_active;
    doc["sta_ok"]       = sta_connected;
    doc["ip"]           = sta_connected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    doc["ssid"]         = cfg.wifi_ssid;
    doc["conn_mode"]    = cfg.conn_mode;
    doc["ws_connected"] = ws_client_is_connected();
    doc["vbat"]         = last_vbat;
    doc["node_a_mode"]  = last_node_a_mode;
    String out;
    serializeJson(doc, out);
    server.send(200, "application/json", out);
}

void handle_face() {
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false}");
        return;
    }
    if (!doc["color"].isNull()) {
        String c = doc["color"].as<String>();
        if (c.length() == 7 && c[0] == '#') {
            cfg.eye_color = c;
            prefs.begin("wv_cfg", false);
            prefs.putString("color", cfg.eye_color);
            prefs.end();
            uart_send_color(c.c_str());
        }
    }
    if (!doc["mood"].isNull()) {
        uart_send_emote(doc["mood"].as<const char*>(), 4000);
    }
    server.send(200, "application/json", "{\"ok\":true}");
}

void handle_chat() {
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain")) || doc["prompt"].isNull()) {
        server.send(400, "application/json", "{\"error\":\"Missing prompt\"}");
        return;
    }
    if (cfg.conn_mode != "direct" || !sta_connected) {
        server.send(400, "application/json", "{\"error\":\"Switch to Standalone Direct-Cloud mode on Wi-Fi first\"}");
        return;
    }
    String reply = direct_ai_prompt(doc["prompt"].as<const char*>());
    JsonDocument res;
    res["reply"] = reply;
    String out;
    serializeJson(res, out);
    server.send(200, "application/json", out);
}

void handle_save() {
    JsonDocument doc;
    if (deserializeJson(doc, server.arg("plain"))) {
        server.send(400, "application/json", "{\"ok\":false}");
        return;
    }
    if (!doc["wifi_ssid"].isNull())  cfg.wifi_ssid   = doc["wifi_ssid"].as<String>();
    if (!doc["wifi_pass"].isNull() && strlen(doc["wifi_pass"] | "") > 0) cfg.wifi_pass = doc["wifi_pass"].as<String>();
    if (!doc["conn_mode"].isNull())  cfg.conn_mode   = doc["conn_mode"].as<String>();
    if (!doc["relay_host"].isNull()) cfg.relay_host  = doc["relay_host"].as<String>();
    if (!doc["relay_port"].isNull()) cfg.relay_port  = doc["relay_port"].as<uint16_t>();
    if (!doc["ai_provider"].isNull())cfg.ai_provider = doc["ai_provider"].as<String>();
    if (!doc["ai_base_url"].isNull())cfg.ai_base_url = doc["ai_base_url"].as<String>();
    if (!doc["ai_model"].isNull())   cfg.ai_model    = doc["ai_model"].as<String>();
    if (!doc["ai_api_key"].isNull() && strlen(doc["ai_api_key"] | "") > 0) cfg.ai_api_key = doc["ai_api_key"].as<String>();
    if (!doc["eye_color"].isNull())  cfg.eye_color   = doc["eye_color"].as<String>();

    save_config_to_nvs();
    server.send(200, "application/json", "{\"ok\":true}");
    reboot_at_ms = millis() + 800;
}

} // namespace

void setup_portal_init() {
    load_config_from_nvs();

    if (!cfg.wifi_ssid.isEmpty()) {
        WiFi.mode(WIFI_STA);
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
        WiFi.softAP("WannaBeVector-Setup");
        dns.start(53, "*", WiFi.softAPIP());
    } else {
        ap_active = false;
        MDNS.begin("wannabevector");
    }

    server.on("/", HTTP_GET, handle_root);
    server.on("/api/scan", HTTP_GET, handle_scan);
    server.on("/api/config", HTTP_GET, handle_get_config);
    server.on("/api/status", HTTP_GET, handle_get_status);
    server.on("/api/face", HTTP_POST, handle_face);
    server.on("/api/chat", HTTP_POST, handle_chat);
    server.on("/api/save", HTTP_POST, handle_save);
    server.onNotFound([]() {
        if (ap_active) {
            server.sendHeader("Location", "http://192.168.4.1/", true);
            server.send(302, "text/plain", "");
        } else {
            server.send(404, "text/plain", "Not found");
        }
    });
    server.begin();
}

void setup_portal_loop() {
    if (ap_active) {
        dns.processNextRequest();
    }
    server.handleClient();
    if (reboot_at_ms > 0 && static_cast<int32_t>(millis() - reboot_at_ms) >= 0) {
        ESP.restart();
    }
}

bool setup_portal_sta_connected() { return sta_connected; }
bool setup_portal_ap_active() { return ap_active; }
const DeviceConfig& setup_portal_config() { return cfg; }

void setup_portal_update_node_a_stat(const char* line) {
    JsonDocument doc;
    if (deserializeJson(doc, line)) return;
    if (strcmp(doc["t"] | "", "stat") == 0) {
        last_vbat = doc["vbat"] | 0.0f;
        last_node_a_mode = doc["mode"] | "OFFLINE";
    }
}
