#include "auth.h"

#include <esp_random.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "../config.h"
#include "../hal/board.h"

namespace auth {

static const char kNs[] = "auth";
static constexpr int kRounds = 2000;

static String to_hex(const uint8_t* b, size_t n) {
  static const char d[] = "0123456789abcdef";
  String s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    s += d[b[i] >> 4];
    s += d[b[i] & 15];
  }
  return s;
}

static String hash(const String& salt, const char* password) {
  uint8_t h[32];
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, 0);
  mbedtls_sha256_update(&ctx, (const uint8_t*)salt.c_str(), salt.length());
  mbedtls_sha256_update(&ctx, (const uint8_t*)password, strlen(password));
  mbedtls_sha256_finish(&ctx, h);
  for (int i = 1; i < kRounds; i++) {
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, h, sizeof(h));
    mbedtls_sha256_update(&ctx, (const uint8_t*)password, strlen(password));
    mbedtls_sha256_finish(&ctx, h);
  }
  mbedtls_sha256_free(&ctx);
  return to_hex(h, sizeof(h));
}

static String random_salt() {
  uint8_t b[16];
  esp_fill_random(b, sizeof(b));
  return to_hex(b, sizeof(b));
}

bool set_password(const char* password) {
  String salt = random_salt();
  bool ok = hal::kv_set(kNs, "salt", salt) && hal::kv_set(kNs, "hash", hash(salt, password));
  if (ok) hal::kv_erase(kNs, "initial");
  return ok;
}

void begin() {
  if (hal::kv_get(kNs, "hash").length()) return;
  // Easy to read and type: no 0/O, 1/l/I.
  static const char kChars[] = "abcdefghjkmnpqrstuvwxyz23456789";
  char pw[11];
  for (int i = 0; i < 10; i++) pw[i] = kChars[esp_random() % (sizeof(kChars) - 1)];
  pw[10] = 0;
  String salt = random_salt();
  hal::kv_set(kNs, "salt", salt);
  hal::kv_set(kNs, "hash", hash(salt, pw));
  hal::kv_set(kNs, "initial", pw);
}

bool check(const char* user, const char* password) {
  if (strcmp(user, MINILINUX_USER) != 0) return false;
  String want = hal::kv_get(kNs, "hash");
  if (!want.length()) return false;
  String got = hash(hal::kv_get(kNs, "salt"), password);
  // Constant-time compare.
  uint8_t diff = want.length() ^ got.length();
  for (size_t i = 0; i < want.length() && i < got.length(); i++) diff |= want[i] ^ got[i];
  return diff == 0;
}

String initial_password() { return hal::kv_get(kNs, "initial"); }

}  // namespace auth
