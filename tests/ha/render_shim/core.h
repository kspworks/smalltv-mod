// Pulled into every file of the render test (-include): the ESP32 core as far
// as Gfx.cpp, the Home Assistant mode and Arduino_GFX need it, on top of the
// stand-in headers of the fuzz target. The clock and the free heap are moved
// by the test.
#pragma once
#include "../host_core.h"
#include <math.h>
#include <stdlib.h>
#include "Arduino.h"
#include "../shim/pgmspace.h"
#include "../../fuzz/shim/progmem.h"
#define pgm_read_word(p) (*(const uint16_t*)(p))
#define pgm_read_dword(p) (*(const uint32_t*)(p))
#undef F
class __FlashStringHelper;
#define F(s) (reinterpret_cast<const __FlashStringHelper*>(s))

#define HIGH 1
#define LOW 0
#define OUTPUT 1
#define SPI_MODE0 0
#define SPI_MODE2 2
#define SPI_MODE3 3
static inline void pinMode(int, int) {}
static inline void digitalWrite(int, int) {}
static inline void analogWrite(int, int) {}
static inline bool ledcAttach(uint8_t, uint32_t, uint8_t) { return true; }
static inline void delay(uint32_t) {}

struct EspClass {
  uint32_t freeHeap = 100000;
  uint32_t getFreeHeap() { return freeHeap; }
  uint32_t getMaxAllocHeap() { return freeHeap; }
  uint64_t getEfuseMac() { return 0; }
};
extern EspClass ESP;
