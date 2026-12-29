// The Home Assistant screens on the panel: the band renderer (HaMode.cpp) and
// the repaint rule of the screen store (HaScreens.cpp).
//
// Real code: Gfx.cpp, HaMode.cpp, HaIcons.cpp, HaScreens.cpp and the pinned
// Arduino_GFX, Arduino_TFT and Arduino_ST7789. Stand-ins: the SPI wire and the
// panel's memory (render_shim/Arduino_GFX_Library.h), the heap's refusals and
// the clock.
//
// What must hold:
//  - In bands of 24, 16 and 8 rows a screen is, pixel for pixel, what drawing
//    it directly on the panel gives, and every pixel of the panel is written
//    exactly once: nothing can flash.
//  - With no heap for a band the screen is drawn directly; nothing leaks.
//  - A message that repeats a screen does not repaint but extends its ttl. Any
//    change of the content, an expired screen and a deleted slot do repaint.
//
// --part I N checks every Nth picture only, from the Ith, to share the work out.
// --dump FILE draws every case directly and writes a hash of each picture to
// FILE, to compare with the same run of another version of the sources.
#include <Arduino_GFX_Library.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <stdarg.h>
#include <string>
#include <vector>
#include "Gfx.h"
#include "HaMode.h"
#include "HaScreens.h"

FSClass LittleFS;
EspClass ESP;
WiFiClass WiFi;
UpdateClass Update;
SPIClass SPI;
PanelModel g_panel;
static uint32_t g_now = 1000;
uint32_t millis() { return g_now; }

static int g_fails = 0;
#define CHECK(c, ...) do { if (!(c)) { if (g_fails++ < 20) { printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c); printf(__VA_ARGS__); printf("\n"); } } } while (0)

// ---- the heap: band buffers over g_maxBand bytes are refused ---------------------
static size_t g_maxBand = 240 * 24 * 2, g_took = 0;
extern "C" void* __real_malloc(size_t);
extern "C" void* __wrap_malloc(size_t n) {
  if (n == 240 * 24 * 2 || n == 240 * 16 * 2 || n == 240 * 8 * 2) {
    if (n > g_maxBand) return nullptr;
    g_took = n;
  }
  return __real_malloc(n);
}

// ---- drawing --------------------------------------------------------------------
static Settings S;
typedef std::vector<uint16_t> Frame;
static FILE* g_dump = nullptr;
static int g_xo = 0, g_yo = 0;   // the glass in the panel's memory, by rotation

static void rotate(int r) {
  gfxSetRotation(r);
  const int xo[] = { TFT_COL_OFFSET1, TFT_ROW_OFFSET1, TFT_COL_OFFSET2, TFT_ROW_OFFSET2 };
  const int yo[] = { TFT_ROW_OFFSET1, TFT_COL_OFFSET2, TFT_ROW_OFFSET2, TFT_COL_OFFSET1 };
  g_xo = xo[r]; g_yo = yo[r];
}

static void wipePanel() {
  for (auto& r : g_panel.px) for (auto& p : r) p = 0xDEAD;
  memset(g_panel.writes, 0, sizeof g_panel.writes);
}
static uint64_t panelWrites() {
  uint64_t n = 0;
  for (auto& r : g_panel.writes) for (auto w : r) n += w;
  return n;
}

// One repaint with band buffers of at most `rows` rows (0: none).
static Frame paint(int rows, const char* what) {
  g_maxBand = 240 * 2 * rows;
  g_took = 0;
  wipePanel();
  g_haMode.wake(S);
  g_haMode.service(S);
  CHECK(g_panel.transactions == 0, "%s: %u open transactions", what, g_panel.transactions);
  CHECK(g_took == g_maxBand || g_dump, "%s: band of %zu bytes, not %zu", what, g_took, g_maxBand);
  Frame f;
  uint32_t lo = ~0u, hi = 0;
  for (int y = 0; y < 240; y++) for (int x = 0; x < 240; x++) {
    const uint32_t w = g_panel.writes[g_yo + y][g_xo + x];
    lo = w < lo ? w : lo; hi = w > hi ? w : hi;
    f.push_back(g_panel.px[g_yo + y][g_xo + x]);
  }
  CHECK(lo >= 1, "%s rows=%d: a pixel was not drawn", what, rows);
  if (rows) CHECK(hi == 1 && panelWrites() == 240 * 240, "%s rows=%d: a pixel written %u times, %llu in all",
                  what, rows, hi, (unsigned long long)panelWrites());
  return f;
}

static int g_cases = 0, g_part = 0, g_parts = 1, g_checked = 0;
static void compare(const char* what) {
  if (g_cases++ % g_parts != g_part) return;
  g_checked++;
  const Frame direct = paint(0, what);
  if (g_dump) {
    uint64_t h = 14695981039346656037ull;
    for (uint16_t p : direct) h = (h ^ p) * 1099511628211ull;
    fprintf(g_dump, "%016llx %.200s\n", (unsigned long long)h, what);
    return;
  }
  for (int rows : { 24, 16, 8 }) {
    const Frame band = paint(rows, what);
    int bad = 0, at = -1;
    for (size_t i = 0; i < direct.size(); i++) if (band[i] != direct[i] && !bad++) at = (int)i;
    CHECK(!bad, "%s rows=%d: %d pixels differ, first at %d,%d", what, rows, bad, at % 240, at / 240);
  }
}

static void publish(const char* slot, const std::string& json) {
  haScreensApply(slot, (const uint8_t*)json.data(), json.size());
}
static void clearStore() { char n[HA_MAX_SCREENS][HA_SLOT_LEN]; haScreensClearAll(n, HA_MAX_SCREENS); }
static std::string fmt(const char* f, ...) {
  char b[2048]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); return b;
}
static std::string screen(const std::string& draw, const char* bg = "#102030") {
  return fmt("{\"bg\":\"%s\",\"draw\":[", bg) + draw + "]}";
}
// One screen with this draw list, alone in the store. `prims`: how many must be kept.
static void drawCase(const std::string& draw, int prims, const char* bg = "#102030") {
  clearStore();
  publish("a", screen(draw, bg));
  CHECK(haScreenAt(0) && haScreenAt(0)->primCount == prims, "%d prims, not %d: %s",
        haScreenAt(0) ? haScreenAt(0)->primCount : -1, prims, draw.c_str());
  compare(draw.c_str());
}

static const char* kIcons[] = { "alert","arrow-down","arrow-up","battery","check","cloud","door-closed","door-open",
  "home","humidity","motion","plug","rain","snow","sun","thermometer","wind","window-closed","window-open","x" };
static const char kAlign[] = { 'l', 'c', 'r' };

static uint32_t g_rnd = 12345;
static int rnd(int lo, int hi) { g_rnd = g_rnd * 1103515245u + 12345u; return lo + (int)((g_rnd >> 8) % (uint32_t)(hi - lo + 1)); }
static std::string hexBits(int w, int h) {
  std::string d;
  for (int i = 0; i < (w * h + 7) / 8 * 2; i++) d += "0123456789ABCDEF"[rnd(0, 15)];
  return d;
}

static const char* kSample =
  "{\"bg\":\"#000000\",\"ttl\":2400,\"draw\":["
  "{\"t\":\"text\",\"x\":6,\"y\":18,\"s\":2,\"c\":\"#999999\",\"a\":\"l\",\"v\":\"Battery\"},"
  "{\"t\":\"text\",\"x\":234,\"y\":14,\"s\":3,\"c\":\"#30A46C\",\"a\":\"r\",\"v\":\"87 %\"},"
  "{\"t\":\"rect\",\"x\":0,\"y\":48,\"w\":240,\"h\":1,\"c\":\"#333333\"},"
  "{\"t\":\"text\",\"x\":6,\"y\":64,\"s\":2,\"c\":\"#999999\",\"a\":\"l\",\"v\":\"Outside\"},"
  "{\"t\":\"text\",\"x\":234,\"y\":64,\"s\":2,\"c\":\"#4FC3F7\",\"a\":\"r\",\"v\":\"-12.5 \xC2\xB0""C\"},"
  "{\"t\":\"rect\",\"x\":0,\"y\":94,\"w\":240,\"h\":1,\"c\":\"#333333\"}]}";

static std::string randomPrim() {
  const std::string c = fmt("\"c\":\"#%02X%02X%02X\"", rnd(0, 255), rnd(0, 255), rnd(0, 255));
  const int x = rnd(-90, 330), y = rnd(-90, 330);
  switch (rnd(0, 6)) {
    case 0: return fmt("{\"t\":\"rect\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", x, y, rnd(1, 300), rnd(1, 120)) + c + "}";
    case 1: return fmt("{\"t\":\"rrect\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"r\":%d,", x, y, rnd(1, 200), rnd(1, 200), rnd(0, 60)) + c + "}";
    case 2: return fmt("{\"t\":\"circle\",\"x\":%d,\"y\":%d,\"r\":%d,", x, y, rnd(1, 90)) + c + "}";
    case 3: return fmt("{\"t\":\"line\",\"x\":%d,\"y\":%d,\"x2\":%d,\"y2\":%d,", x, y, rnd(-90, 330), rnd(-90, 330)) + c + "}";
    case 4: return fmt("{\"t\":\"text\",\"x\":%d,\"y\":%d,\"s\":%d,\"a\":\"%c\",\"v\":\"%d\xC2\xB0""C gy\",", x, y, rnd(1, 10), kAlign[rnd(0, 2)], rnd(-99, 999)) + c + "}";
    case 5: return fmt("{\"t\":\"icon\",\"x\":%d,\"y\":%d,\"s\":%d,\"a\":\"%c\",\"v\":\"%s\",", x, y, rnd(1, 8), kAlign[rnd(0, 2)], kIcons[rnd(0, 19)]) + c + "}";
    default: { const int w = rnd(1, 24), h = rnd(1, 24);
      return fmt("{\"t\":\"bitmap\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"s\":%d,\"a\":\"%c\",\"d\":\"%s\",", x, y, w, h, rnd(1, 4), kAlign[rnd(0, 2)], hexBits(w, h).c_str()) + c + "}"; }
  }
}

static void pictures() {
  clearStore(); publish("a", kSample); compare("sample");
  drawCase("", 0);
  drawCase("{\"t\":\"fill\",\"c\":\"#FF8800\"}", 1);
  // Text: every size, alignment and font byte the parser lets through, on and off the edges.
  for (int s = 1; s <= 6; s++) for (char a : kAlign) for (int y : { -8 * s, -8 * s + 1, -5, 0, 3, 15, 23, 24, 100, 239 - 8 * s, 240 - 8 * s, 241 - 8 * s, 235, 239, 240 })
    drawCase(fmt("{\"t\":\"text\",\"x\":%d,\"y\":%d,\"s\":%d,\"a\":\"%c\",\"c\":\"#30A46C\",\"v\":\"-12.5 \xC2\xB0""C Agjy\"}", a == 'l' ? 6 : a == 'r' ? 234 : 120, y, s, a), 1);
  for (int x = -40; x < 250; x += 7)
    drawCase(fmt("{\"t\":\"text\",\"x\":%d,\"y\":%d,\"s\":%d,\"c\":\"#FFFFFF\",\"v\":\"Wrap me not @#%%\"}", x, (x * 7 + 280) % 230, 1 + (x + 40) % 6), 1);
  for (int c = 32; c < 127; c += 16) {
    std::string t;
    for (int i = c; i < c + 16 && i < 127; i++) { if (i == '"' || i == '\\') t += '\\'; t += (char)i; }
    drawCase("{\"t\":\"text\",\"x\":2,\"y\":20,\"s\":2,\"c\":\"#FFFFFF\",\"v\":\"" + t + "\"}", 1);
  }
  for (int cp = 0xA0; cp < 0x100; cp += 16) {
    std::string t;
    for (int i = cp; i < cp + 16; i++) { t += (char)(0xC0 | i >> 6); t += (char)(0x80 | (i & 0x3F)); }
    drawCase("{\"t\":\"text\",\"x\":2,\"y\":20,\"s\":2,\"c\":\"#FFFFFF\",\"v\":\"" + t + "\"}", 1);
  }
  // Shapes across every band edge (8 divides 16 and 24), and one row to each side.
  for (int e = 0; e <= 240; e += 8) for (int d = -1; d <= 1; d++) {
    const int y = e + d;
    drawCase(fmt("{\"t\":\"rect\",\"x\":5,\"y\":%d,\"w\":60,\"h\":1,\"c\":\"#FF0000\"},{\"t\":\"rect\",\"x\":70,\"y\":%d,\"w\":9,\"h\":13,\"c\":\"#00FF00\"},"
                 "{\"t\":\"rrect\",\"x\":85,\"y\":%d,\"w\":40,\"h\":21,\"r\":7,\"c\":\"#0000FF\"},{\"t\":\"circle\",\"x\":150,\"y\":%d,\"r\":11,\"c\":\"#FFFF00\"},"
                 "{\"t\":\"line\",\"x\":165,\"y\":%d,\"x2\":190,\"y2\":%d,\"c\":\"#FF00FF\"},{\"t\":\"line\",\"x\":195,\"y\":%d,\"x2\":199,\"y2\":%d,\"c\":\"#00FFFF\"},"
                 "{\"t\":\"icon\",\"x\":205,\"y\":%d,\"s\":1,\"c\":\"#FFFFFF\",\"v\":\"sun\"}", y, y - 6, y - 10, y, y - 5, y + 6, y - 20, y + 20, y - 12), 7);
  }
  // Partly and fully off the screen.
  for (int x : { -300, -60, -20, 0, 200, 239, 240, 400 }) for (int y : { -300, -60, -20, 0, 200, 239, 240, 400 })
    drawCase(fmt("{\"t\":\"rect\",\"x\":%d,\"y\":%d,\"w\":70,\"h\":50,\"c\":\"#FF0000\"},{\"t\":\"rrect\",\"x\":%d,\"y\":%d,\"w\":50,\"h\":70,\"r\":20,\"c\":\"#00FF00\"},"
                 "{\"t\":\"circle\",\"x\":%d,\"y\":%d,\"r\":30,\"c\":\"#0000FF\"},{\"t\":\"line\",\"x\":%d,\"y\":%d,\"x2\":120,\"y2\":100,\"c\":\"#FFFF00\"},"
                 "{\"t\":\"text\",\"x\":%d,\"y\":%d,\"s\":4,\"c\":\"#FFFFFF\",\"v\":\"8\xC2\xB0""gW\"}", x, y, x + 9, y + 9, x, y, x, y, x, y), 5);
  drawCase("{\"t\":\"rect\",\"x\":-32768,\"y\":-32768,\"w\":480,\"h\":480,\"c\":\"#FF0000\"},{\"t\":\"rect\",\"x\":32767,\"y\":32767,\"w\":480,\"h\":480,\"c\":\"#FF0000\"},"
           "{\"t\":\"circle\",\"x\":32767,\"y\":-32768,\"r\":255,\"c\":\"#FF0000\"},{\"t\":\"text\",\"x\":32767,\"y\":32767,\"s\":10,\"c\":\"#FF0000\",\"v\":\"far\"},"
           "{\"t\":\"circle\",\"x\":120,\"y\":120,\"r\":255,\"c\":\"#334455\"}", 5);
  // Every icon, small and large, over several band edges and off the corners.
  for (const char* n : kIcons) for (int s = 1; s <= 8; s++) for (char a : kAlign)
    drawCase(fmt("{\"t\":\"icon\",\"x\":%d,\"y\":%d,\"s\":%d,\"a\":\"%c\",\"c\":\"#FFC040\",\"v\":\"%s\"}", 40 + 9 * s, 37 - 11 * (s % 3), s, a, n), 1);
  drawCase("{\"t\":\"icon\",\"x\":10,\"y\":10,\"s\":2,\"c\":\"#FFC040\",\"v\":\"no-such-icon\"}", 1);
  // Bitmaps at every scale.
  for (int s = 1; s <= 4; s++) for (char a : kAlign) for (int y : { -20, 0, 21, 150, 230 })
    drawCase(fmt("{\"t\":\"bitmap\",\"x\":%d,\"y\":%d,\"w\":47,\"h\":48,\"s\":%d,\"a\":\"%c\",\"c\":\"#80FF80\",\"d\":\"%s\"}", 60 + 20 * s, y, s, a, hexBits(47, 48).c_str()), 1);
  // A full list, and random ones.
  { std::string d;
    for (int i = 0; i < HA_MAX_PRIMS; i++) d += (i ? "," : "") + fmt("{\"t\":\"text\",\"x\":%d,\"y\":%d,\"s\":%d,\"c\":\"#%02X80FF\",\"v\":\"p%d\"}", i % 6 * 40, i / 6 * 30, 1 + i % 3, i * 5, i);
    drawCase(d, HA_MAX_PRIMS); }
  for (int i = 0; i < 1500; i++) {
    std::string d; const int n = rnd(1, 9);
    for (int k = 0; k < n; k++) d += (k ? "," : "") + randomPrim();
    drawCase(d, n, i & 1 ? "#FFFFFF" : "#102030");
  }
  // Page dots: 2 to 8 screens, each of them shown, over a shape at the dots.
  for (int n = 2; n <= HA_MAX_SCREENS; n++) {
    clearStore();
    for (int i = 0; i < n; i++)
      publish(fmt("s%d", i).c_str(), screen(fmt("{\"t\":\"text\",\"x\":120,\"y\":%d,\"s\":5,\"a\":\"c\",\"c\":\"#FFFFFF\",\"v\":\"%d\"}", 196 + i, i)));
    for (int i = 0; i < n; i++) { compare(fmt("page %d of %d", i, n).c_str()); g_haMode.nextPage(); g_haMode.service(S); }
  }
  // The other rotations, and the Display tab's colour gain.
  clearStore(); publish("a", kSample);
  for (int r = 1; r <= 3; r++) { rotate(r); compare(fmt("rotation %d", r).c_str()); }
  rotate(0);
  S.display.rGain = 60; S.display.gGain = 80; S.display.bGain = 120;
  gfxApplyColors(S); compare("gain");
  S.display.rGain = S.display.gGain = S.display.bGain = 100;
  gfxApplyColors(S);
}

// ---- no heap ---------------------------------------------------------------------
static void lowHeap() {
  clearStore(); publish("a", kSample);
  const Frame want = paint(24, "low heap");
  // Free heap decides too: a band must leave 5,120 B for the Wi-Fi.
  struct { uint32_t heap; size_t band; } t[] = { { 16640, 11520 }, { 16639, 7680 }, { 12800, 7680 }, { 12799, 3840 }, { 8960, 3840 }, { 8959, 0 }, { 0, 0 } };
  for (auto& c : t) {
    ESP.freeHeap = c.heap; g_maxBand = 11520; g_took = 0;
    wipePanel(); g_haMode.wake(S); g_haMode.service(S);
    CHECK(g_took == c.band, "heap %u: band of %zu bytes, not %zu", c.heap, g_took, c.band);
    bool same = true;
    for (int y = 0; y < 240; y++) for (int x = 0; x < 240; x++) same = same && g_panel.px[g_yo + y][g_xo + x] == want[y * 240 + x];
    CHECK(same, "heap %u: another picture", c.heap);
  }
  ESP.freeHeap = 100000;
}

// ---- when a message repaints -------------------------------------------------------
static bool repaints() { wipePanel(); g_haMode.service(S); return panelWrites() > 0; }

static int g_writes = 0;
static std::string g_file;
static File fileOpen(const char*, const char* mode) {
  if (mode[0] != 'w') return File();
  g_writes++; g_file.clear(); return File::writer(&g_file);
}

static void repaintRule() {
  g_maxBand = 11520;
  const std::string one = "{\"bg\":\"#000000\",\"ttl\":100,\"draw\":[{\"t\":\"text\",\"x\":6,\"y\":18,\"s\":2,\"c\":\"#999999\",\"v\":\"87\"}]}";
  auto with = [&](const char* a, const char* b) { std::string s = one; const size_t i = s.find(a); s.replace(i, strlen(a), b); return s; };
  clearStore(); repaints();
  publish("a", one);              CHECK(repaints(), "a new screen");
                                CHECK(!repaints(), "nothing arrived");
  g_now += 90000; publish("a", one); CHECK(!repaints(), "the same message");
  g_now += 90000;               CHECK(!repaints() && haScreensLive() == 1, "it extended the ttl");
  publish("a", with("100", "50")); CHECK(!repaints(), "another ttl");
  g_now += 49000;               CHECK(!repaints() && haScreensLive() == 1, "the new ttl holds");
  publish("a", with("\"ttl\":100", "\"ttl\":0")); CHECK(!repaints() && haScreenAt(0)->expiresAt == 0, "made sticky");
  publish("a", one);              CHECK(!repaints(), "and back");
  publish("a", with("\"87\"", "\"88\""));      CHECK(repaints(), "another value");
  publish("a", one);              CHECK(repaints(), "and back");
  publish("a", with("#999999", "#99FF99"));    CHECK(repaints(), "another colour");
  publish("a", one); repaints();
  publish("a", with("#000000", "#0000FF"));    CHECK(repaints(), "another background");
  publish("a", one); repaints();
  publish("a", with("\"x\":6", "\"x\":7"));    CHECK(repaints(), "another place");
  publish("a", one); repaints();
  publish("a", "{\"draw\":[]}");  CHECK(repaints(), "emptied");
  publish("a", one); repaints();
  publish("a", "not json");       CHECK(!repaints() && haScreensLive() == 1, "a broken message changes nothing");
  // A change and its repeat before the next repaint: the change must not be lost.
  publish("a", with("\"87\"", "\"89\"")); publish("a", with("\"87\"", "\"89\"")); CHECK(repaints(), "change, then its repeat");
  // Expired, noticed by the mode or not yet: it comes back.
  publish("a", one); repaints();
  g_now += 100000;              CHECK(repaints() && haScreensLive() == 0, "expired: the waiting text");
  publish("a", one);              CHECK(repaints() && haScreensLive() == 1, "back again");
  g_now += 100000; publish("a", one); CHECK(repaints() && haScreensLive() == 1, "expired unnoticed, and back");
  // A second slot, repeated and deleted.
  publish("b", one);              CHECK(repaints(), "a second slot");
  publish("b", one); publish("a", one); CHECK(!repaints(), "both repeated");
  haScreensApply("b", nullptr, 0); CHECK(repaints() && haScreensLive() == 1, "deleted");
  publish("b", one);              CHECK(repaints(), "published again");
  // The file is written as before: also for a repeat, which has a new ttl.
  LittleFS.onOpen = fileOpen;
  g_now += HA_PERSIST_DEBOUNCE_MS; haScreensService(); g_writes = 0;
  g_now += 10000; publish("a", one); CHECK(!repaints(), "the same message");
  haScreensService();           CHECK(g_writes == 0, "not before the debounce");
  g_now += HA_PERSIST_DEBOUNCE_MS; haScreensService(); CHECK(g_writes == 1 && g_file.find("87") != std::string::npos, "%d writes", g_writes);
  LittleFS.onOpen = nullptr;
  // One field changed and nothing else, in each of the pools too.
  const char* pairs[][3] = {
    { "{\"t\":\"bitmap\",\"x\":9,\"y\":9,\"w\":16,\"h\":2,\"c\":\"#FFFFFF\",\"d\":\"%s\"}", "12345678", "12345679" },
    { "{\"t\":\"icon\",\"x\":9,\"y\":9,\"c\":\"#FFFFFF\",\"v\":\"%s\"}", "window-open", "window-opem" },
    { "{\"t\":\"text\",\"x\":9,\"y\":9,\"c\":\"#FFFFFF\",\"v\":\"%s\"}", "19.9 \xC2\xB0""C", "20.0 \xC2\xB0""C" },
    { "{\"t\":\"text\",\"x\":9,\"y\":9,\"c\":\"#FFFFFF\",\"v\":\"x\",\"a\":\"%s\"}", "l", "r" },
    { "{\"t\":\"text\",\"x\":9,\"y\":9,\"c\":\"#FFFFFF\",\"v\":\"x\",\"s\":%s}", "2", "3" },
    { "{\"t\":\"line\",\"x\":9,\"y\":9,\"x2\":50,\"c\":\"#FFFFFF\",\"y2\":%s}", "60", "61" },
  };
  for (auto& p : pairs) {
    clearStore(); publish("a", screen(fmt(p[0], p[1]))); repaints();
    publish("a", screen(fmt(p[0], p[1]))); CHECK(!repaints(), "repeated: %s %s", p[0], p[1]);
    publish("a", screen(fmt(p[0], p[2]))); CHECK(repaints(), "changed: %s %s", p[0], p[2]);
  }
  // Random elements, one replaced by another.
  int missed = 0, tried = 0;
  for (int i = 0; i < 4000; i++) {
    const std::string a = screen(randomPrim()), b = screen(randomPrim());
    clearStore(); publish("a", a); repaints();
    const HaScreen was = *haScreenAt(0);
    publish("a", b);
    const HaScreen& is = *haScreenAt(0);
    const bool same = !memcmp(was.prims, is.prims, sizeof was.prims) && !memcmp(was.text, is.text, sizeof was.text) && !memcmp(was.bitmap, is.bitmap, sizeof was.bitmap);
    tried += !same; missed += repaints() == same;
  }
  CHECK(!missed && tried > 3000, "%d of %d changes missed", missed, tried);
}

int main(int argc, char** argv) {
  if (argc == 3 && !strcmp(argv[1], "--dump")) g_dump = fopen(argv[2], "w");
  if (argc == 4 && !strcmp(argv[1], "--part")) { g_part = atoi(argv[2]); g_parts = atoi(argv[3]); }
  S.hostname = "smalltv"; S.rotation = 0; S.brightness = 100; S.backlightInverted = true;
  S.ha.dwellSec = 15;
  S.display.rGain = S.display.gGain = S.display.bGain = 100;
  S.display.colorOrder = COLOR_ORDER_AUTO; S.display.invert = false;
  gfxBegin(S);
  rotate(0);
  CHECK(haScreensAlloc(), "no store");
  g_haMode.begin(S);
  pictures();
  if (g_dump) { fclose(g_dump); printf("%d pictures written\n", g_checked); return g_fails != 0; }
  if (!g_part) { lowHeap(); repaintRule(); }
  haScreensFree();
  if (g_fails) { printf("%d checks failed\n", g_fails); return 1; }
  printf("ha render tests passed (%d of %d pictures, each at 3 band heights)\n", g_checked, g_cases);
}
