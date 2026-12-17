#pragma once
// Verifies an OpenSSH "SSHSIG" signature (ssh-keygen -Y sign), ed25519 + sha512 only.
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

namespace sshsig {

// True only if `armored` is a valid signature over msg[0..len) in namespace `ns`, made by one
// of the non-zero `keys`. On false, *err (if given) says why.
bool verify(const uint8_t* msg, size_t len, const char* armored, size_t armored_len, const char* ns,
            const uint8_t (*keys)[32], size_t key_count, String* err);

}  // namespace sshsig
