#include "sshsig.h"

#include <mbedtls/base64.h>
#include <mbedtls/sha512.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <string.h>

#include <libssh/ed25519.h>

// SSHSIG (OpenSSH PROTOCOL.sshsig):
//   blob   = "SSHSIG" u32(1) string(pubkey) string(namespace) string(reserved)
//            string(hash_alg) string(signature)
//   signed = "SSHSIG" string(namespace) string(reserved) string(hash_alg) string(H(message))
// pubkey = string("ssh-ed25519") string(32 bytes); signature = string("ssh-ed25519") string(64 bytes)

namespace sshsig {
namespace {

constexpr size_t kMaxBlob = 512;  // an ed25519 SSHSIG blob is ~170 bytes

struct Reader {
  const uint8_t* p;
  size_t left;
  bool ok = true;
  bool take(size_t n, const uint8_t** out) {
    if (!ok || n > left) return ok = false;
    *out = p;
    p += n;
    left -= n;
    return true;
  }
  bool u32(uint32_t* v) {
    const uint8_t* b;
    if (!take(4, &b)) return false;
    *v = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
    return true;
  }
  bool str(const uint8_t** s, size_t* n) {
    uint32_t len;
    if (!u32(&len)) return false;
    *n = len;
    return take(len, s);
  }
};

bool equals(const uint8_t* s, size_t n, const char* lit) {
  return n == strlen(lit) && memcmp(s, lit, n) == 0;
}

void put_str(uint8_t*& w, const uint8_t* s, size_t n) {
  *w++ = n >> 24;
  *w++ = n >> 16;
  *w++ = n >> 8;
  *w++ = n;
  memcpy(w, s, n);
  w += n;
}

// ed25519 verification needs several KB of stack, more than the shell task has, so the
// crypto runs in a short-lived task with its own stack while the caller waits.
struct CryptoJob {
  const uint8_t* msg;
  size_t len;
  uint8_t* sm;     // 64-byte signature followed by the signed data (hash filled in here)
  size_t sm_len;
  uint8_t* hash_at;
  const uint8_t* key;
  bool ok;
  SemaphoreHandle_t done;
};

void crypto_task(void* arg) {
  CryptoJob* j = static_cast<CryptoJob*>(arg);
  j->ok = false;
  if (mbedtls_sha512(j->msg, j->len, j->hash_at, 0) == 0) {
    uint8_t* m = (uint8_t*)malloc(j->sm_len);
    uint64_t m_len = 0;
    if (m) j->ok = crypto_sign_ed25519_open(m, &m_len, j->sm, j->sm_len, j->key) == 0;
    free(m);
  }
  xSemaphoreGive(j->done);
  vTaskDelete(nullptr);
}

bool fail(String* err, const char* why) {
  if (err) *err = why;
  return false;
}

}  // namespace

bool verify(const uint8_t* msg, size_t len, const char* armored, size_t armored_len, const char* ns,
            const uint8_t (*keys)[32], size_t key_count, String* err) {
  // 1. Armor -> base64 text without whitespace.
  static const char kBegin[] = "-----BEGIN SSH SIGNATURE-----";
  static const char kEnd[] = "-----END SSH SIGNATURE-----";
  String text(armored, armored_len);
  int b = text.indexOf(kBegin), e = text.indexOf(kEnd);
  if (b < 0 || e < 0 || e < b) return fail(err, "not an SSH signature");
  String b64;
  for (int i = b + sizeof(kBegin) - 1; i < e; i++) {
    char c = text[i];
    if (c != '\r' && c != '\n' && c != ' ' && c != '\t') b64 += c;
  }
  uint8_t blob[kMaxBlob];
  size_t blob_len = 0;
  if (b64.length() > kMaxBlob * 4 / 3 ||
      mbedtls_base64_decode(blob, sizeof(blob), &blob_len, (const uint8_t*)b64.c_str(), b64.length()) != 0)
    return fail(err, "bad signature encoding");

  // 2. Parse.
  Reader r{blob, blob_len};
  const uint8_t *magic, *pk, *nsp, *reserved, *alg, *sig;
  size_t pk_n, ns_n, res_n, alg_n, sig_n;
  uint32_t version = 0;
  if (!r.take(6, &magic) || memcmp(magic, "SSHSIG", 6) != 0 || !r.u32(&version) || version != 1)
    return fail(err, "not an SSHSIG v1 signature");
  if (!r.str(&pk, &pk_n) || !r.str(&nsp, &ns_n) || !r.str(&reserved, &res_n) || !r.str(&alg, &alg_n) ||
      !r.str(&sig, &sig_n) || r.left != 0)
    return fail(err, "malformed signature");
  if (!equals(nsp, ns_n, ns)) return fail(err, "wrong namespace");
  if (!equals(alg, alg_n, "sha512")) return fail(err, "unsupported hash");

  Reader kr{pk, pk_n};
  const uint8_t *ktype, *kraw;
  size_t ktype_n, kraw_n;
  if (!kr.str(&ktype, &ktype_n) || !equals(ktype, ktype_n, "ssh-ed25519") || !kr.str(&kraw, &kraw_n) ||
      kraw_n != 32 || kr.left != 0)
    return fail(err, "not an ed25519 key");
  Reader sr{sig, sig_n};
  const uint8_t *stype, *sraw;
  size_t stype_n, sraw_n;
  if (!sr.str(&stype, &stype_n) || !equals(stype, stype_n, "ssh-ed25519") || !sr.str(&sraw, &sraw_n) ||
      sraw_n != 64 || sr.left != 0)
    return fail(err, "not an ed25519 signature");

  // 3. The key must be one we trust (all-zero slots are unused).
  static const uint8_t kZero[32] = {0};
  const uint8_t* key = nullptr;
  for (size_t i = 0; i < key_count; i++)
    if (memcmp(keys[i], kZero, 32) != 0 && memcmp(keys[i], kraw, 32) == 0) key = keys[i];
  if (!key) return fail(err, "unknown key");

  // 4. Rebuild the signed data and check the signature over it.
  const size_t data_len = 6 + 4 + ns_n + 4 + res_n + 4 + 6 + 4 + 64;
  const size_t sm_len = 64 + data_len;
  uint8_t* sm = (uint8_t*)malloc(sm_len);
  if (!sm) return fail(err, "out of memory");
  uint8_t* w = sm;
  memcpy(w, sraw, 64);
  w += 64;
  memcpy(w, "SSHSIG", 6);
  w += 6;
  put_str(w, nsp, ns_n);
  put_str(w, reserved, res_n);
  put_str(w, (const uint8_t*)"sha512", 6);
  static const uint8_t kNoHash[64] = {0};
  put_str(w, kNoHash, 64);  // the crypto task writes SHA512(msg) here

  CryptoJob job{msg, len, sm, sm_len, w - 64, key, false, xSemaphoreCreateBinary()};
  if (!job.done || xTaskCreate(crypto_task, "sshsig", 16384, &job, uxTaskPriorityGet(nullptr),
                               nullptr) != pdPASS) {
    if (job.done) vSemaphoreDelete(job.done);
    free(sm);
    return fail(err, "out of memory");
  }
  xSemaphoreTake(job.done, portMAX_DELAY);
  vSemaphoreDelete(job.done);
  free(sm);
  return job.ok ? true : fail(err, "bad signature");
}

}  // namespace sshsig
