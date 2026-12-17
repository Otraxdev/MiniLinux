#include "board.h"

#include <LittleFS.h>
#if defined(ESP32)
#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#endif

namespace hal {

const char* chip_model() {
#if defined(ESP32)
  return ESP.getChipModel();
#elif defined(ESP8266)
  return "ESP8266";
#else
  return "unknown";
#endif
}

const char* arch() {
#if defined(__riscv)
  return "riscv32";
#else
  return "xtensa";
#endif
}

uint32_t cpu_mhz() { return ESP.getCpuFreqMHz(); }

uint32_t heap_total() {
#if defined(ESP32)
  return ESP.getHeapSize();
#else
  return 0;
#endif
}

uint32_t heap_free() { return ESP.getFreeHeap(); }

uint32_t heap_max_block() {
#if defined(ESP32)
  return ESP.getMaxAllocHeap();
#else
  return ESP.getMaxFreeBlockSize();
#endif
}

uint32_t heap_min_free() {
#if defined(ESP32)
  return ESP.getMinFreeHeap();
#else
  return 0;
#endif
}

uint32_t flash_size() { return ESP.getFlashChipSize(); }

int cpu_cores() {
#if defined(ESP32)
  return ESP.getChipCores();
#else
  return 1;
#endif
}

int chip_revision() {
#if defined(ESP32)
  return ESP.getChipRevision();
#else
  return 0;
#endif
}

const char* sdk_version() { return ESP.getSdkVersion(); }

bool fs_begin() {
  static bool tried = false, ok = false;
  if (tried) return ok;
  tried = true;
#if defined(ESP32)
  ok = LittleFS.begin(true /* format if it can't mount */, "/littlefs", 10, "spiffs");
#else
  ok = LittleFS.begin();
#endif
  return ok;
}

size_t fs_total() {
#if defined(ESP32)
  return LittleFS.totalBytes();
#else
  FSInfo i;
  return LittleFS.info(i) ? i.totalBytes : 0;
#endif
}

size_t fs_used() {
#if defined(ESP32)
  return LittleFS.usedBytes();
#else
  FSInfo i;
  return LittleFS.info(i) ? i.usedBytes : 0;
#endif
}

uint64_t uptime_ms() {
#if defined(ESP32)
  return (uint64_t)esp_timer_get_time() / 1000ULL;
#else
  return micros64() / 1000ULL;
#endif
}

void restart() {
  ESP.restart();
  for (;;) {
  }
}

void halt() {
  // There is no software power switch on these boards: the closest to "off" is
  // deep sleep, which stops the CPU and radio until the RESET/EN button is
  // pressed (or power is removed and restored). We set no wake timer, so it
  // stays asleep. Current drops to microamps.
#if defined(ESP32)
  esp_deep_sleep_start();
#else
  ESP.deepSleep(0);  // ESP8266: sleep until RST (needs GPIO16->RST wired)
#endif
  for (;;) {
  }
}

int boot_button_pin() {
#if defined(CONFIG_IDF_TARGET_ESP32C6) || defined(CONFIG_IDF_TARGET_ESP32C3) || \
    defined(CONFIG_IDF_TARGET_ESP32H2)
  return 9;
#else
  return 0;  // classic ESP32, S2, S3, ESP8266 (NodeMCU "FLASH")
#endif
}

const char* gpio_unavailable(int pin, bool output) {
#if defined(ESP32)
  if (pin < 0 || pin >= SOC_GPIO_PIN_COUNT || !GPIO_IS_VALID_GPIO(pin)) return "no such GPIO";
  if (output && !GPIO_IS_VALID_OUTPUT_GPIO(pin)) return "input-only pin";
#if defined(CONFIG_IDF_TARGET_ESP32C6)
  if (pin >= 24 && pin <= 30) return "used by the flash chip";
  if (pin == 12 || pin == 13) return "used by the USB port";
  if (pin == 16 || pin == 17) return "used by the serial console";
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
  if (pin >= 11 && pin <= 17) return "used by the flash chip";
  if (pin == 18 || pin == 19) return "used by the USB port";
  if (pin == 20 || pin == 21) return "used by the serial console";
#elif defined(CONFIG_IDF_TARGET_ESP32)
  if (pin >= 6 && pin <= 11) return "used by the flash chip";
  if (pin == 1 || pin == 3) return "used by the serial console";
#elif defined(CONFIG_IDF_TARGET_ESP32S2) || defined(CONFIG_IDF_TARGET_ESP32S3)
  if (pin >= 26 && pin <= 32) return "used by the flash chip";
  if (pin == 19 || pin == 20) return "used by the USB port";
  if (pin == 43 || pin == 44) return "used by the serial console";
#endif
  // Driving the BOOT button's pin could short it when someone presses the button.
  if (output && pin == boot_button_pin()) return "BOOT button (input only)";
  return nullptr;
#else
  (void)pin;
  (void)output;
  return "not supported on this board";
#endif
}

bool gpio_has_adc(int pin) {
#if defined(ESP32)
  return pin >= 0 && pin < SOC_GPIO_PIN_COUNT && digitalPinToAnalogChannel(pin) >= 0;
#else
  return pin == A0;
#endif
}

int rgb_led_pin() {
#if defined(PIN_RGB_LED)
  return PIN_RGB_LED;
#else
  return -1;
#endif
}

#if defined(ESP32)

String kv_get(const char* ns, const char* key) {
  Preferences p;
  // Read-write so a missing namespace is created instead of logging an error.
  if (!p.begin(ns, false)) return String();
  String v = p.isKey(key) ? p.getString(key, "") : String();
  p.end();
  return v;
}

bool kv_set(const char* ns, const char* key, const String& value) {
  Preferences p;
  if (!p.begin(ns, false)) return false;
  bool ok = p.putString(key, value) == value.length();
  p.end();
  return ok;
}

void kv_erase(const char* ns, const char* key) {
  Preferences p;
  if (!p.begin(ns, false)) return;
  p.remove(key);
  p.end();
}

#else  // ESP8266: one small file per key

static bool fs_ready() { return fs_begin(); }

static String kv_path(const char* ns, const char* key) {
  return String("/kv/") + ns + "." + key;
}

String kv_get(const char* ns, const char* key) {
  if (!fs_ready()) return String();
  File f = LittleFS.open(kv_path(ns, key), "r");
  if (!f) return String();
  String v = f.readString();
  f.close();
  return v;
}

bool kv_set(const char* ns, const char* key, const String& value) {
  if (!fs_ready()) return false;
  LittleFS.mkdir("/kv");
  File f = LittleFS.open(kv_path(ns, key), "w");
  if (!f) return false;
  bool ok = f.print(value) == value.length();
  f.close();
  return ok;
}

void kv_erase(const char* ns, const char* key) {
  if (fs_ready()) LittleFS.remove(kv_path(ns, key));
}

#endif

}  // namespace hal
