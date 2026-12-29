// HaMode.cpp — see HaMode.h. Dirty-flag render pattern follows TickerMode.
#include "HaMode.h"
#if WITH_HA
#include <Arduino_GFX_Library.h>
#include "Gfx.h"
#include "HaScreens.h"
#include "HaIcons.h"
#include "WifiReserve.h"

HaMode g_haMode;

// Rows [y0, y0 + rows) of the screen as a draw target, like the rain radar's
// BandGfx. It has the size of the whole panel, so the library places, clips
// and drops everything as it does on the panel, and only then are the pixels
// outside the band left out. A target of the band's own size, with y shifted,
// would lose text at the band edges: drawChar() skips a font pixel that does
// not fit whole.
class HaBand : public Arduino_GFX {
 public:
  HaBand(uint16_t* px, int h) : Arduino_GFX(TFT_WIDTH, TFT_HEIGHT), buf(px), rows(h) {
    setTextWrap(false);   // as gfxBegin() sets the panel
  }
  bool begin(int32_t) override { return true; }
  void writePixelPreclipped(int16_t x, int16_t y, uint16_t c) override {
    if (y >= y0 && y < y0 + rows) buf[(y - y0) * TFT_WIDTH + x] = c;
  }
  void writeFastVLine(int16_t x, int16_t y, int16_t h, uint16_t c) override { writeFillRect(x, y, 1, h, c); }
  void writeFastHLine(int16_t x, int16_t y, int16_t w, uint16_t c) override { writeFillRect(x, y, w, 1, c); }
  void writeFillRectPreclipped(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t c) override {
    const int a = y > y0 ? y : y0, b = (y + h < y0 + rows) ? y + h : y0 + rows;
    for (int r = a; r < b; r++) {
      uint16_t* px = buf + (r - y0) * TFT_WIDTH + x;
      for (int i = 0; i < w; i++) px[i] = c;
    }
  }
  uint16_t* const buf;
  const int rows;
  int y0 = 0;
};

// Replay one stored screen onto `gfx`, of which only the rows [y0, y1) are
// wanted. Every colour goes through gfxTint() so the Display tab's per-channel
// gain applies to pushed screens too.
static void drawScreen(Arduino_GFX* gfx, const HaScreen& sc, uint8_t pageIndex, uint8_t pageCount, int y0, int y1) {
  gfx->fillScreen(gfxTint(sc.bg));

  for (uint8_t i = 0; i < sc.primCount; i++) {
    const HaPrim& p = sc.prims[i];
    // Text and bitmaps cost the most and have an exact height: skip those with
    // no row in the band.
    if (p.type == HA_P_TEXT || p.type == HA_P_BITMAP) {
      const int h = (p.type == HA_P_TEXT ? GFX_FONT_H : p.y2) * (p.aux ? p.aux : 1);
      if (p.y >= y1 || p.y + h <= y0) continue;
    }
    uint16_t c = gfxTint(p.color);
    switch (p.type) {
      case HA_P_FILL:
        gfx->fillScreen(c);
        break;
      case HA_P_RECT:
        gfx->fillRect(p.x, p.y, p.x2, p.y2, c);
        break;
      case HA_P_RRECT:
        gfx->fillRoundRect(p.x, p.y, p.x2, p.y2, p.aux, c);
        break;
      case HA_P_CIRCLE:
        gfx->fillCircle(p.x, p.y, p.aux, c);
        break;
      case HA_P_LINE:
        gfx->drawLine(p.x, p.y, p.x2, p.y2, c);
        break;
      case HA_P_TEXT: {
        const char* v = sc.text + p.voff;
        uint8_t sz = p.aux ? p.aux : 1;
        int w = gfxTextW(v, sz);
        int x = (p.align == HA_A_CENTER) ? p.x - w / 2
              : (p.align == HA_A_RIGHT)  ? p.x - w : p.x;
        gfx->setTextSize(sz);
        gfx->setTextColor(c);
        gfx->setCursor(x, p.y);
        gfx->print(v);
        break;
      }
      case HA_P_ICON: {
        const char* v = sc.text + p.voff;
        uint8_t sz = p.aux ? p.aux : 1;
        int w = 24 * sz;   // the icon's 24x24 logical box scaled by s
        int x = (p.align == HA_A_CENTER) ? p.x - w / 2
              : (p.align == HA_A_RIGHT)  ? p.x - w : p.x;
        haDrawIcon(v, x, p.y, sz, c, gfx);   // unknown names skip silently
        break;
      }
      case HA_P_BITMAP: {
        // Same anchor math as the icon, but on the RENDERED box: s upscales
        // each source pixel to an sxs block, so the box is w*s x h*s; y is
        // always the top edge. Set bits draw in c, clear bits leave the
        // background untouched (transparent). Parse already rejects boxes
        // that would exceed the panel.
        int w = p.x2, h = p.y2;
        int s = p.aux ? p.aux : 1;
        int rw = w * s;
        int x = (p.align == HA_A_CENTER) ? p.x - rw / 2
              : (p.align == HA_A_RIGHT)  ? p.x - rw : p.x;
        const uint8_t* bits = sc.bitmap + p.voff;
        for (int py = 0; py < h; py++)
          for (int px = 0; px < w; px++) {
            int i = py * w + px;
            if (bits[i >> 3] & (0x80 >> (i & 7))) {
              if (s == 1) gfx->drawPixel(x + px, p.y + py, c);
              else        gfx->fillRect(x + px * s, p.y + py * s, s, s, c);
            }
          }
        break;
      }
    }
  }

  // Page dots like TickerMode, only once there is something to rotate through.
  if (pageCount > 1) {
    int total = pageCount * 10 - 4;
    int x0 = (TFT_WIDTH - total) / 2;
    for (uint8_t i = 0; i < pageCount; i++)
      gfx->fillCircle(x0 + i * 10 + 2, 230, 2, i == pageIndex ? C_WHITE : C_DGRAY);
  }
}

// Draw the screen in bands off the panel and send them top to bottom, so every
// pixel goes from its old value straight to its new one. Drawn on the panel,
// the background fill showed as a flash on every update. The buffer lives for
// one render only, and is not taken when that would leave the Wi-Fi short of
// heap. With no room for the smallest band the screen is drawn directly.
static void renderScreen(const HaScreen& sc, uint8_t pageIndex, uint8_t pageCount) {
  Arduino_GFX* gfx = gfxDev();
  if (!gfx) return;
  static const uint8_t kRows[] = { 24, 16, 8 };   // each divides TFT_HEIGHT
  for (uint8_t rows : kRows) {
    const size_t bytes = (size_t)TFT_WIDTH * rows * sizeof(uint16_t);
    if (ESP.getFreeHeap() < bytes + WifiReserveFreeHeap) continue;
    uint16_t* buf = (uint16_t*)malloc(bytes);
    if (!buf) continue;
    HaBand band(buf, rows);
    gfxBlitBegin();
    for (; band.y0 < TFT_HEIGHT; band.y0 += rows) {
      drawScreen(&band, sc, pageIndex, pageCount, band.y0, band.y0 + rows);
      gfxBlitRow(buf, (uint32_t)TFT_WIDTH * rows);
    }
    gfxBlitEnd();
    free(buf);
    return;
  }
  drawScreen(gfx, sc, pageIndex, pageCount, 0, TFT_HEIGHT);
}

// Empty store: say what the device is waiting for and where to publish.
static void renderWaiting(const Settings& s) {
  Arduino_GFX* gfx = gfxDev();
  if (!gfx) return;
  gfx->fillScreen(C_BLACK);
  gfxDrawCentered("Waiting for", 66, 2, C_GRAY);
  gfxDrawCentered("Home Assistant", 88, 2, C_WHITE);
  char topic[96];
  snprintf(topic, sizeof(topic), "smalltv/%s/screen/<slot>", s.hostname.c_str());
  gfxDrawCentered("publish retained JSON to", 128, 1, C_GRAY);
  gfxDrawCentered(topic, 142, gfxFitSize(topic, 232, 2), C_YELLOW);
  gfxDrawCentered("broker not set? see the", 176, 1, C_DGRAY);
  gfxDrawCentered("MQTT card in settings", 188, 1, C_DGRAY);
}

void HaMode::begin(const Settings& s) {
  (void)s;
  haScreensBegin();          // load the persisted screens once
  page_ = 0;
  lastLive_ = 0xFF;
  lastRotate_ = millis();
  needRender_ = true;
}

void HaMode::invalidate(const Settings& s) {
  (void)s;
  haScreensReload();         // re-read /ha_screens.json
  page_ = 0;
  lastLive_ = 0xFF;
  lastRotate_ = millis();
  needRender_ = true;
}

void HaMode::nextPage() {
  uint8_t live = haScreensLive();
  if (live > 1) page_ = (page_ + 1) % live;
  lastRotate_ = millis();    // the auto-rotation dwell restarts on the page just chosen
  needRender_ = true;
}

void HaMode::service(const Settings& s) {
  uint8_t live = haScreensLive();

  // A screen arrived / changed / was deleted over MQTT.
  if (haScreensTakeDirty()) needRender_ = true;

  // A ttl expired (or one arrived while we looked elsewhere): the rotation
  // changed shape.
  if (live != lastLive_) {
    lastLive_ = live;
    if (page_ >= live) page_ = 0;
    needRender_ = true;
  }

  // Rotate at the configured dwell.
  if (live > 1 && millis() - lastRotate_ >= (uint32_t)s.ha.dwellSec * 1000UL) {
    page_ = (page_ + 1) % live;
    lastRotate_ = millis();
    needRender_ = true;
  }

  if (needRender_) {
    render(s, live);
    needRender_ = false;
  }
}

void HaMode::render(const Settings& s, uint8_t live) {
  if (!live) { renderWaiting(s); return; }
  const HaScreen* sc = haScreenAt(page_);
  if (!sc) { page_ = 0; sc = haScreenAt(0); }
  if (!sc) { renderWaiting(s); return; }
  renderScreen(*sc, page_, live);
}

#endif  // WITH_HA
