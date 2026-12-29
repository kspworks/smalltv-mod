// The core's Print, as far as Arduino_GFX uses it: bytes go to write().
#pragma once
#include "Arduino.h"
class Print {
 public:
  virtual ~Print() {}
  virtual size_t write(uint8_t) = 0;
  size_t print(const char* s) { size_t n = 0; while (*s) n += write((uint8_t)*s++); return n; }
  size_t print(const __FlashStringHelper* s) { return print(reinterpret_cast<const char*>(s)); }
  size_t print(const String& s) { return print(s.c_str()); }
};
