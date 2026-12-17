#pragma once
// Board abstraction: every chip-specific call lives here, never in commands.
#include <Arduino.h>

namespace hal {

const char* chip_model();   // e.g. "ESP32-C6"
const char* arch();         // "riscv32" or "xtensa"
uint32_t cpu_mhz();
uint32_t heap_total();      // 0 when the chip can't report it
uint32_t heap_free();
uint32_t heap_min_free();   // lowest free heap since boot, 0 if unknown
uint32_t heap_max_block();  // biggest single block malloc can hand out now
uint32_t flash_size();
int cpu_cores();
int chip_revision();
const char* sdk_version();
uint64_t uptime_ms();       // does not wrap after 49 days like millis()
[[noreturn]] void restart();
[[noreturn]] void halt();  // deep sleep until the RESET button (closest to "off")

// GPIO of the board's BOOT/FLASH button (active low).
int boot_button_pin();

// GPIOs that user programs (Python's machine module) may use. Returns nullptr
// if `pin` is free for that use, else the reason it isn't (flash chip, serial
// console, USB, input-only, BOOT button...).
const char* gpio_unavailable(int pin, bool output);
bool gpio_has_adc(int pin);
// Built-in addressable RGB LED (WS2812), or -1 if the board has none we know of.
int rgb_led_pin();

// Small persistent key/value settings (NVS on ESP32, LittleFS on ESP8266).
String kv_get(const char* ns, const char* key);
bool kv_set(const char* ns, const char* key, const String& value);
void kv_erase(const char* ns, const char* key);

// The LittleFS file area (partition "spiffs" on ESP32). Formats it on first use.
bool fs_begin();
size_t fs_total();
size_t fs_used();

}  // namespace hal
