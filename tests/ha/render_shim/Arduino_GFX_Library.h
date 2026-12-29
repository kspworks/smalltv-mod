// The real library, less its buses: Arduino_GFX, Arduino_TFT and
// Arduino_ST7789 are the pinned sources. Arduino_HWSPI, the wire to the panel,
// is replaced by a model of the ST7789 behind it: it takes the same commands
// and keeps the display memory, and counts how often each pixel is written.
//
// Pixels sent to addresses outside the memory are dropped, and a window that
// starts below 0 runs up through 0. That is what the data sheet says of
// addresses that are too high; below 0 it says nothing.
#pragma once
#include "Arduino_DataBus.h"
#include "Arduino_GFX.h"
#include "Arduino_TFT.h"
#include "display/Arduino_ST7789.h"
#include "SPI.h"

struct PanelModel {
  enum { N = 320 };            // either way round: 240x320, rotated 320x240
  uint16_t px[N][N];
  uint32_t writes[N][N];
  uint16_t cs = 0, ce = 0, rs = 0, re = 0, col = 0, row = 0;
  uint8_t cmd = 0, arg[4], args = 0;
  uint32_t transactions = 0;   // begun and not ended

  void command(uint8_t c) { cmd = c; args = 0; if (c == ST7789_RAMWR) { col = cs; row = rs; } }
  void data(uint8_t b) {
    if (cmd == ST7789_RAMWR) {
      arg[args++] = b;
      if (args == 2) { args = 0; pixel((uint16_t)(arg[0] << 8 | arg[1])); }
      return;
    }
    if ((cmd != ST7789_CASET && cmd != ST7789_RASET) || args >= 4) return;
    arg[args++] = b;
    if (args < 4) return;
    const uint16_t a = (uint16_t)(arg[0] << 8 | arg[1]), z = (uint16_t)(arg[2] << 8 | arg[3]);
    if (cmd == ST7789_CASET) { cs = a; ce = z; } else { rs = a; re = z; }
  }
  void pixel(uint16_t c) {
    if (col < N && row < N) { px[row][col] = c; writes[row][col]++; }
    if (col++ == ce) { col = cs; if (row++ == re) row = rs; }
  }
};
extern PanelModel g_panel;

class Arduino_HWSPI : public Arduino_DataBus {
 public:
  Arduino_HWSPI(int, int, int, int, int, SPIClass*) {}
  bool begin(int32_t, int8_t) override { return true; }
  void beginWrite() override { g_panel.transactions++; }
  void endWrite() override { g_panel.transactions--; }
  void writeCommand(uint8_t c) override { g_panel.command(c); }
  void writeCommand16(uint16_t) override {}
  void writeCommandBytes(uint8_t*, uint32_t) override {}
  void write(uint8_t d) override { g_panel.data(d); }
  void write16(uint16_t d) override { g_panel.data(d >> 8); g_panel.data(d & 0xFF); }
  void writeRepeat(uint16_t p, uint32_t len) override { while (len--) write16(p); }
  void writeBytes(uint8_t* d, uint32_t len) override { while (len--) write(*d++); }
  void writePixels(uint16_t* d, uint32_t len) override { while (len--) write16(*d++); }
};
