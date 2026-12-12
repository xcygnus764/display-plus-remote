// Display Plus Remote — a Wi-Fi remote for the BLUETTI Tab5 controller.
//
// This firmware does NOT connect to the power stations. It joins the same
// Wi-Fi as the Tab5 ("Display Plus"), finds it by mDNS (bluetti.local) and
// drives the Tab5's built-in HTTP API:
//   /api/next                  -> switch the Tab5's active unit
//   /api/ac?on=1 | on=0        -> AC output on/off (of the active unit)
//   /api/dc?on=1 | on=0&confirm=1  -> DC output on/off (off needs confirm)
//   /api/led?m=0 | m=1         -> built-in LED off / on
//   /api/status                -> JSON: unit, model, soc, ac, dc, connected
//
// Controls (touch, 320x240):
//   NEXT UNIT      -> next registered unit on the Tab5
//   AC / DC / LED  -> toggle that output on the active unit
//   Hold the title bar 2 s -> clear Wi-Fi settings and reopen the setup portal
//
// First boot: the device starts a Wi-Fi AP "DisplayPlus-Remote". Connect a
// phone to it, pick your Wi-Fi and enter the password. Credentials are saved.

#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiManager.h>
#include <HTTPClient.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

static const char *AP_NAME = "DisplayPlus-Remote";

// ---- colors (RGB888) ----
#define C_BG      0x0A1016
#define C_PANEL   0x12202B
#define C_PANELBD 0x2B4150
#define C_CYAN    0x2FE6D6
#define C_GREEN   0x35D07F
#define C_AMBER   0xE6B800
#define C_DIM     0x5B7A8C
#define C_LIGHT   0xE8F1F5
#define C_BTN     0x15293A
#define C_BTN_ON  0x0E3A2A

static M5Canvas canvas(&M5.Display);

// ---- Tab5 link + live status ----
static String   g_tabIp;                 // resolved Tab5 IP ("" = not found yet)
static bool     g_ok       = false;      // last /api/status reachable + ok
static bool     g_conn     = false;      // the active unit's BLE link on the Tab5
static bool     g_ac       = false;
static bool     g_dc       = false;
static bool     g_led      = false;      // tracked locally (status has no LED field)
static int      g_unit     = 0;
static int      g_soc      = 0;
static char     g_model[24] = "";
static uint32_t g_lastPoll = 0;
static bool     g_dirty    = true;       // redraw requested

// ---- buttons ----
struct Btn { int x, y, w, h; };
static const Btn B_NEXT = {8, 124, 304, 30};
static const Btn B_AC   = {8, 158, 148, 34};
static const Btn B_DC   = {164, 158, 148, 34};
static const Btn B_LED  = {8, 196, 304, 34};

static bool inBtn(const Btn &b, int x, int y) {
  return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

// ---- HTTP ----
static String httpGet(const String &path) {
  if (g_tabIp.length() == 0) return "";
  HTTPClient http;
  http.setConnectTimeout(1500);
  http.setTimeout(2500);
  if (!http.begin("http://" + g_tabIp + path)) return "";
  int code = http.GET();
  String body = (code == 200) ? http.getString() : "";
  http.end();
  return body;
}

static bool resolveTab5() {
  if (WiFi.status() != WL_CONNECTED) return false;
  IPAddress ip = MDNS.queryHost("bluetti", 2000);
  if (ip != IPAddress(0, 0, 0, 0)) {
    g_tabIp = ip.toString();
    return true;
  }
  return false;
}

static void pollStatus() {
  String j = httpGet("/api/status");
  if (j.length() == 0) { if (g_ok) g_dirty = true; g_ok = false; g_tabIp = ""; return; }
  JsonDocument doc;
  if (deserializeJson(doc, j)) { g_ok = false; g_dirty = true; return; }
  bool ok = doc["ok"] | false;
  g_ok = ok;
  if (ok) {
    g_unit = doc["st"] | 0;
    g_soc  = doc["soc"] | 0;
    g_conn = doc["connected"] | false;
    g_ac   = ((int)(doc["ac"] | 0)) != 0;
    g_dc   = ((int)(doc["dc"] | 0)) != 0;
    strlcpy(g_model, doc["model"] | "", sizeof g_model);
  }
  g_dirty = true;
}

// Send a control request, then re-poll so the UI reflects the new state.
static void sendAndRefresh(const String &path) {
  httpGet(path);
  delay(120);
  pollStatus();
}

// ---- drawing ----
static void drawBtn(const Btn &b, const char *label, bool on, uint32_t accent) {
  canvas.fillRoundRect(b.x, b.y, b.w, b.h, 6, on ? C_BTN_ON : C_BTN);
  canvas.drawRoundRect(b.x, b.y, b.w, b.h, 6, on ? accent : C_PANELBD);
  canvas.setTextColor(on ? accent : C_LIGHT);
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(2);
  canvas.drawString(label, b.x + b.w / 2, b.y + b.h / 2);
}

static void drawUI() {
  canvas.fillSprite(C_BG);

  // header
  canvas.setTextDatum(middle_left);
  canvas.setTextSize(2);
  canvas.setTextColor(C_CYAN);
  canvas.drawString("Display Plus Remote", 8, 13);
  // link indicator (right)
  canvas.setTextDatum(middle_right);
  canvas.setTextSize(1);
  if (WiFi.status() != WL_CONNECTED) {
    canvas.setTextColor(C_AMBER);
    canvas.drawString("WiFi...", 312, 13);
  } else if (!g_ok) {
    canvas.setTextColor(C_AMBER);
    canvas.drawString("finding Tab5", 312, 13);
  } else {
    canvas.setTextColor(C_GREEN);
    canvas.drawString(g_tabIp.c_str(), 312, 13);
  }

  // status card
  canvas.fillRoundRect(8, 28, 304, 90, 8, C_PANEL);
  canvas.drawRoundRect(8, 28, 304, 90, 8, C_PANELBD);
  if (!g_ok) {
    canvas.setTextDatum(middle_center);
    canvas.setTextSize(2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(WiFi.status() != WL_CONNECTED ? "connecting Wi-Fi" : "searching Tab5...", 160, 73);
  } else {
    char hdr[40];
    snprintf(hdr, sizeof hdr, "Unit %d  %s", g_unit, g_model[0] ? g_model : "...");
    canvas.setTextDatum(top_left);
    canvas.setTextSize(2);
    canvas.setTextColor(C_LIGHT);
    canvas.drawString(hdr, 20, 38);
    // big SOC
    char soc[12];
    snprintf(soc, sizeof soc, "%d%%", g_soc);
    canvas.setTextDatum(top_left);
    canvas.setTextSize(4);
    canvas.setTextColor(g_conn ? (g_soc <= 15 ? C_AMBER : C_LIGHT) : C_DIM);
    canvas.drawString(soc, 20, 62);
    // connection + AC/DC pills (right)
    canvas.setTextDatum(top_right);
    canvas.setTextSize(2);
    canvas.setTextColor(g_conn ? C_GREEN : C_AMBER);
    canvas.drawString(g_conn ? "ONLINE" : "OFFLINE", 300, 40);
    canvas.setTextSize(2);
    canvas.setTextColor(g_ac ? C_GREEN : C_DIM);
    canvas.drawString(g_ac ? "AC ON" : "AC --", 300, 66);
    canvas.setTextColor(g_dc ? C_GREEN : C_DIM);
    canvas.drawString(g_dc ? "DC ON" : "DC --", 300, 90);
  }

  // buttons
  drawBtn(B_NEXT, "NEXT UNIT", false, C_CYAN);
  drawBtn(B_AC, g_ac ? "AC: ON" : "AC: OFF", g_ac, C_GREEN);
  drawBtn(B_DC, g_dc ? "DC: ON" : "DC: OFF", g_dc, C_GREEN);
  drawBtn(B_LED, g_led ? "LED: ON" : "LED: OFF", g_led, C_AMBER);

  canvas.pushSprite(0, 0);
  g_dirty = false;
}

static void drawPortal() {
  canvas.fillSprite(C_BG);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(C_CYAN);
  canvas.setTextSize(2);
  canvas.drawString("Wi-Fi setup", 160, 40);
  canvas.setTextColor(C_LIGHT);
  canvas.setTextSize(1);
  canvas.drawString("On your phone, join the Wi-Fi:", 160, 90);
  canvas.setTextColor(C_AMBER);
  canvas.setTextSize(2);
  canvas.drawString(AP_NAME, 160, 120);
  canvas.setTextColor(C_DIM);
  canvas.setTextSize(1);
  canvas.drawString("then pick your network and", 160, 160);
  canvas.drawString("enter the password.", 160, 176);
  canvas.pushSprite(0, 0);
}

// ---- Wi-Fi reset (hold the title bar) ----
static void maybeResetWifi() {
  canvas.fillSprite(C_BG);
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(C_AMBER);
  canvas.setTextSize(2);
  canvas.drawString("Clearing Wi-Fi...", 160, 120);
  canvas.pushSprite(0, 0);
  WiFiManager wm;
  wm.resetSettings();
  delay(400);
  ESP.restart();
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  M5.Display.setRotation(1);
  M5.Display.setBrightness(180);
  canvas.setColorDepth(16);
  canvas.createSprite(320, 240);
  canvas.setTextWrap(false);

  drawPortal();  // shown while the portal is open (first boot / after reset)

  WiFiManager wm;
  wm.setConfigPortalTimeout(0);  // stay in the portal until configured
  wm.setAPCallback([](WiFiManager *) { drawPortal(); });
  if (!wm.autoConnect(AP_NAME)) {
    ESP.restart();
  }

  MDNS.begin("display-plus-remote");
  resolveTab5();
  pollStatus();
  g_dirty = true;
}

void loop() {
  M5.update();

  // title-bar hold (2 s) -> Wi-Fi reset
  static uint32_t pressStart = 0;
  auto t = M5.Touch.getDetail();
  if (t.isPressed() && t.y < 26) {
    if (pressStart == 0) pressStart = millis();
    else if (millis() - pressStart > 2000) maybeResetWifi();
  } else if (!t.isPressed()) {
    pressStart = 0;
  }

  // button taps
  if (t.wasPressed() && g_ok) {
    int x = t.x, y = t.y;
    if (inBtn(B_NEXT, x, y)) {
      sendAndRefresh("/api/next");
    } else if (inBtn(B_AC, x, y)) {
      sendAndRefresh(g_ac ? "/api/ac?on=0" : "/api/ac?on=1");
    } else if (inBtn(B_DC, x, y)) {
      sendAndRefresh(g_dc ? "/api/dc?on=0&confirm=1" : "/api/dc?on=1");
    } else if (inBtn(B_LED, x, y)) {
      g_led = !g_led;
      sendAndRefresh(g_led ? "/api/led?m=1" : "/api/led?m=0");
    }
  }

  // keep the Tab5 link alive + status fresh
  uint32_t now = millis();
  if (now - g_lastPoll > 1500) {
    g_lastPoll = now;
    if (WiFi.status() == WL_CONNECTED) {
      if (g_tabIp.length() == 0) resolveTab5();
      pollStatus();
    } else {
      g_ok = false;
      g_dirty = true;
    }
  }

  if (g_dirty) drawUI();
  delay(20);
}
