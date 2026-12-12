// Display Plus Remote — a Wi-Fi remote for the BLUETTI Tab5 controller.
//
// This firmware does NOT connect to the power stations. It joins the same
// Wi-Fi as the Tab5 ("Display Plus"), finds it by mDNS (bluetti.local) and
// drives the Tab5's built-in HTTP API:
//   /api/next                      -> switch the Tab5's active unit
//   /api/ac?on=1 | on=0            -> AC output on/off (of the active unit)
//   /api/dc?on=1 | on=0&confirm=1  -> DC output on/off (off needs confirm)
//   /api/led?m=0 | m=1             -> built-in LED off / on
//   /api/status                    -> JSON: unit, model, soc, ac, dc, connected
//
// Controls (touch, 320x240 landscape):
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
static const int   SCR_W = 320, SCR_H = 240;

static M5Canvas canvas(&M5.Display);

// ---- cyber palette (filled in setup() via color565, like the CoreS3 app) ----
static uint16_t C_BG, C_GRID, C_PANEL, C_PANEL_BD, C_CYAN, C_GREEN,
    C_AMBER, C_DIM, C_LIGHT, C_BTN, C_BTN_ON;
static void initColors() {
  C_BG       = M5.Display.color565(6, 11, 16);
  C_GRID     = M5.Display.color565(12, 38, 46);
  C_PANEL    = M5.Display.color565(10, 22, 30);
  C_PANEL_BD = M5.Display.color565(24, 70, 80);
  C_CYAN     = M5.Display.color565(47, 230, 214);
  C_GREEN    = M5.Display.color565(53, 208, 127);
  C_AMBER    = M5.Display.color565(230, 184, 0);
  C_DIM      = M5.Display.color565(91, 122, 140);
  C_LIGHT    = M5.Display.color565(232, 241, 245);
  C_BTN      = M5.Display.color565(12, 26, 36);
  C_BTN_ON   = M5.Display.color565(14, 58, 42);
}

// ---- Tab5 link + live status ----
static String   g_tabIp;
static bool     g_ok       = false;
static bool     g_conn     = false;
static bool     g_ac       = false;
static bool     g_dc       = false;
static bool     g_led      = false;      // tracked locally (status has no LED field)
static int      g_unit     = 0;
static int      g_soc      = 0;
static char     g_model[24] = "";
static uint32_t g_lastPoll = 0;
static bool     g_dirty    = true;

// ---- buttons ----
struct Btn { int x, y, w, h; };
// 2x2 grid (田) below a compact status strip
static const Btn B_NEXT = {8, 90, 148, 66};
static const Btn B_AC   = {164, 90, 148, 66};
static const Btn B_DC   = {8, 160, 148, 66};
static const Btn B_LED  = {164, 160, 148, 66};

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

// Find the Tab5: try mDNS first, then probe the local subnet for a host that
// answers /api/status (iPhone hotspots usually don't forward mDNS, so the
// subnet probe is what makes it work there). Probes a small batch per call.
static void discoverTab5() {
  if (WiFi.status() != WL_CONNECTED) return;
  IPAddress ip = MDNS.queryHost("bluetti", 1000);
  if (ip != IPAddress(0, 0, 0, 0)) {
    g_tabIp = ip.toString();
    Serial.printf("[DPR] mDNS Tab5 %s\n", g_tabIp.c_str());
    return;
  }
  IPAddress me = WiFi.localIP(), mask = WiFi.subnetMask();
  if (!(mask[0] == 255 && mask[1] == 255 && mask[2] == 255)) return;  // only /24.../30
  int netLast  = me[3] & mask[3];
  int hostbits = (~mask[3]) & 0xFF;
  int first = netLast + 1, last = netLast + hostbits - 1;  // skip network + broadcast
  if (last < first) last = first;
  char base[20];
  snprintf(base, sizeof base, "%d.%d.%d.", me[0], me[1], me[2]);
  static int cur = -1;
  if (cur < first || cur > last) cur = first;
  for (int n = 0; n < 10; n++) {  // a batch per call, keeps the UI alive
    int host = cur++;
    if (cur > last) { cur = first; Serial.printf("[DPR] swept %s%d-%d, no Tab5\n", base, first, last); }
    if (host == me[3]) continue;
    char url[48];
    snprintf(url, sizeof url, "http://%s%d/api/status", base, host);
    HTTPClient http;
    http.setConnectTimeout(250);
    http.setTimeout(400);
    if (!http.begin(url)) continue;
    int code = http.GET();
    String b = (code == 200) ? http.getString() : "";
    http.end();
    if (code == 200 && b.indexOf("\"ok\"") >= 0) {
      char ipb[20];
      snprintf(ipb, sizeof ipb, "%s%d", base, host);
      g_tabIp = ipb;
      Serial.printf("[DPR] found Tab5 at %s\n", g_tabIp.c_str());
      return;
    }
  }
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

static void sendAndRefresh(const String &path) {
  httpGet(path);
  delay(120);
  pollStatus();
}

// ---- cyber background: faint grid + HUD corner brackets ----
static void drawBackdrop() {
  canvas.fillSprite(C_BG);
  for (int x = 0; x <= SCR_W; x += 32) canvas.drawFastVLine(x, 0, SCR_H, C_GRID);
  for (int y = 0; y <= SCR_H; y += 32) canvas.drawFastHLine(0, y, SCR_W, C_GRID);
  const int a = 18, t = 2, m = 4;  // arm length, thickness, margin
  // top-left
  canvas.fillRect(m, m, a, t, C_CYAN);        canvas.fillRect(m, m, t, a, C_CYAN);
  // top-right
  canvas.fillRect(SCR_W - m - a, m, a, t, C_CYAN); canvas.fillRect(SCR_W - m - t, m, t, a, C_CYAN);
  // bottom-left
  canvas.fillRect(m, SCR_H - m - t, a, t, C_CYAN); canvas.fillRect(m, SCR_H - m - a, t, a, C_CYAN);
  // bottom-right
  canvas.fillRect(SCR_W - m - a, SCR_H - m - t, a, t, C_CYAN);
  canvas.fillRect(SCR_W - m - t, SCR_H - m - a, t, a, C_CYAN);
}

static void drawBtn(const Btn &b, const char *label, bool on, uint16_t accent) {
  canvas.fillRoundRect(b.x, b.y, b.w, b.h, 5, on ? C_BTN_ON : C_BTN);
  canvas.drawRoundRect(b.x, b.y, b.w, b.h, 5, on ? accent : C_PANEL_BD);
  canvas.setTextColor(on ? accent : C_LIGHT);
  canvas.setTextDatum(middle_center);
  canvas.setTextSize(2);
  canvas.drawString(label, b.x + b.w / 2, b.y + b.h / 2);
}

static void drawUI() {
  drawBackdrop();

  // header
  canvas.setTextDatum(top_left);
  canvas.setTextSize(2);
  canvas.setTextColor(C_CYAN);
  canvas.drawString("DISPLAY PLUS REMOTE", 10, 7);
  canvas.drawFastHLine(10, 26, 300, C_PANEL_BD);
  // link indicator (right of header)
  canvas.setTextDatum(top_right);
  canvas.setTextSize(1);
  if (WiFi.status() != WL_CONNECTED) {
    canvas.setTextColor(C_AMBER); canvas.drawString("WIFI", 312, 11);
  } else if (!g_ok) {
    canvas.setTextColor(C_AMBER); canvas.drawString("LINK?", 312, 11);
  } else {
    canvas.setTextColor(C_GREEN); canvas.drawString("LINK", 312, 11);
  }

  // compact status strip
  canvas.drawRoundRect(6, 30, 308, 54, 6, C_PANEL_BD);
  if (!g_ok) {
    canvas.setTextDatum(middle_center);
    canvas.setTextSize(2);
    canvas.setTextColor(C_DIM);
    canvas.drawString(WiFi.status() != WL_CONNECTED ? "CONNECTING WI-FI" : "SEARCHING TAB5", 160, 57);
  } else {
    char hdr[40];
    snprintf(hdr, sizeof hdr, "UNIT %d  %s", g_unit, g_model[0] ? g_model : "...");
    canvas.setTextDatum(top_left);
    canvas.setTextSize(2);
    canvas.setTextColor(C_LIGHT);
    canvas.drawString(hdr, 16, 36);
    char soc[12];
    snprintf(soc, sizeof soc, "%d%%", g_soc);
    canvas.setTextDatum(bottom_left);
    canvas.setTextSize(3);
    canvas.setTextColor(g_conn ? (g_soc <= 15 ? C_AMBER : C_CYAN) : C_DIM);
    canvas.drawString(soc, 16, 80);
    canvas.setTextDatum(bottom_right);
    canvas.setTextSize(2);
    canvas.setTextColor(g_conn ? C_GREEN : C_AMBER);
    canvas.drawString(g_conn ? "ONLINE" : "OFFLINE", 304, 80);
  }

  // 2x2 button grid (田)
  drawBtn(B_NEXT, "NEXT", false, C_CYAN);
  drawBtn(B_AC, g_ac ? "AC ON" : "AC OFF", g_ac, C_GREEN);
  drawBtn(B_DC, g_dc ? "DC ON" : "DC OFF", g_dc, C_GREEN);
  drawBtn(B_LED, g_led ? "LED ON" : "LED OFF", g_led, C_AMBER);

  // hold hint (tiny)
  canvas.setTextDatum(bottom_center);
  canvas.setTextSize(1);
  canvas.setTextColor(C_DIM);
  canvas.drawString("hold status bar 2.5s: Wi-Fi setup", 160, 239);

  canvas.pushSprite(0, 0);
  g_dirty = false;
}

static void drawPortal() {
  drawBackdrop();
  canvas.setTextDatum(middle_center);
  canvas.setTextColor(C_CYAN);
  canvas.setTextSize(2);
  canvas.drawString("WI-FI SETUP", 160, 36);
  canvas.setTextColor(C_LIGHT);
  canvas.setTextSize(1);
  canvas.drawString("On your phone, join this Wi-Fi:", 160, 92);
  canvas.setTextColor(C_AMBER);
  canvas.setTextSize(2);
  canvas.drawString(AP_NAME, 160, 120);
  canvas.setTextColor(C_DIM);
  canvas.setTextSize(1);
  canvas.drawString("then pick your network and", 160, 160);
  canvas.drawString("enter the password.", 160, 176);
  canvas.pushSprite(0, 0);
}

// Force the Wi-Fi setup AP up NOW, even when credentials are already saved,
// so you can switch to a different network (e.g. the same hotspot as the Tab5).
static void openWifiPortal() {
  Serial.println("[DPR] opening config portal on demand");
  drawPortal();
  WiFi.mode(WIFI_AP_STA);
  WiFiManager wm;
  wm.setDebugOutput(true);
  wm.setConfigPortalTimeout(0);  // stay open until configured
  wm.setConfigPortalBlocking(true);
  wm.setAPCallback([](WiFiManager *) {
    Serial.printf("[DPR] config portal AP up: %s\n", AP_NAME);
    drawPortal();
  });
  wm.startConfigPortal(AP_NAME);  // brings the AP up immediately
  Serial.printf("[DPR] portal closed, ip=%s\n", WiFi.localIP().toString().c_str());
  g_tabIp = "";
  discoverTab5();
  pollStatus();
  g_dirty = true;
}

void setup() {
  auto cfg = M5.config();
  cfg.serial_baudrate = 115200;  // CoreS3: Serial must be set up via M5.begin
  M5.begin(cfg);
  { uint32_t t0 = millis(); while (!Serial && millis() - t0 < 1500) delay(10); }
  Serial.println("\n[DPR] boot");
  // match the CoreS3 app: ensure a landscape orientation
  if (M5.Display.width() < M5.Display.height())
    M5.Display.setRotation(M5.Display.getRotation() ^ 1);
  M5.Display.setBrightness(180);
  initColors();
  canvas.setPsram(true);  // keep the 320x240 sprite in PSRAM (as the CoreS3 app does)
  canvas.setColorDepth(16);
  canvas.createSprite(SCR_W, SCR_H);
  canvas.setTextWrap(false);

  drawPortal();

  WiFi.mode(WIFI_AP_STA);  // AP_STA so the manager can raise the setup AP
  WiFiManager wm;
  wm.setDebugOutput(true);                       // verbose log to Serial
  wm.setConfigPortalTimeout(0);                  // first-boot portal stays open
  wm.setConfigPortalBlocking(true);
  wm.setAPCallback([](WiFiManager *) {
    Serial.printf("[DPR] config portal AP up: %s\n", AP_NAME);
    drawPortal();
  });
  String saved = wm.getWiFiSSID(true);
  Serial.printf("[DPR] saved SSID: '%s'\n", saved.c_str());
  bool ok;
  if (saved.length() == 0) {
    Serial.println("[DPR] no saved creds -> start config portal (AP)");
    ok = wm.startConfigPortal(AP_NAME);          // force the AP for first setup
  } else {
    Serial.println("[DPR] have saved creds -> autoConnect");
    ok = wm.autoConnect(AP_NAME);
  }
  Serial.printf("[DPR] wifi result: %d  ip=%s\n", ok, WiFi.localIP().toString().c_str());
  if (!ok) ESP.restart();

  MDNS.begin("display-plus-remote");
  discoverTab5();
  pollStatus();
  g_dirty = true;
}

void loop() {
  M5.update();

  // hold the status panel (center) ~2.5 s -> open the Wi-Fi setup AP
  static uint32_t holdStart = 0;
  auto t = M5.Touch.getDetail();
  bool inHoldZone = t.isPressed() && t.y >= 30 && t.y < 86;  // status strip, no buttons
  if (inHoldZone) {
    if (holdStart == 0) holdStart = millis();
    uint32_t held = millis() - holdStart;
    if (held > 2500) { holdStart = 0; openWifiPortal(); }
    else if (held > 350) {  // visible progress so the gesture is discoverable
      canvas.fillSprite(C_BG);
      canvas.setTextDatum(middle_center);
      canvas.setTextColor(C_CYAN);
      canvas.setTextSize(2);
      canvas.drawString("HOLD FOR WI-FI SETUP", 160, 100);
      int w = (int)((held - 350) * 280 / 2150);
      if (w > 280) w = 280;
      canvas.drawRoundRect(20, 130, 280, 16, 4, C_PANEL_BD);
      canvas.fillRoundRect(20, 130, w, 16, 4, C_CYAN);
      canvas.pushSprite(0, 0);
      g_dirty = true;  // force a clean redraw after release
    }
  } else {
    holdStart = 0;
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

  // keep the Tab5 link alive + status fresh (hunt faster until found)
  uint32_t now = millis();
  uint32_t interval = (g_tabIp.length() == 0) ? 250 : 1500;
  if (now - g_lastPoll > interval) {
    g_lastPoll = now;
    if (WiFi.status() == WL_CONNECTED) {
      if (g_tabIp.length() == 0) discoverTab5();
      else pollStatus();
    } else {
      g_ok = false;
      g_dirty = true;
    }
  }

  if (g_dirty) drawUI();
  delay(20);
}
