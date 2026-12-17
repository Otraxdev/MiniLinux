#pragma once
// Public keys trusted to sign the online package list (ed25519, raw 32 bytes).
// Only PUBLIC keys belong here. The private signing key stays on the owner's PC.
// Two slots so a key can be replaced; an all-zero slot is unused.
#include <stddef.h>
#include <stdint.h>

namespace pkg {

#ifdef MINILINUX_APT_TEST
// Throwaway key used only by the esp32-c6-apttest build. Never trusted by real firmware.
static constexpr uint8_t kTrustedKeys[2][32] = {
    {0x93, 0x13, 0xf8, 0xdc, 0x1c, 0x96, 0x93, 0xc6, 0x3e, 0x62, 0x1e, 0xa2, 0x1e, 0xb5, 0x4d, 0x03,
     0xfb, 0x93, 0xb3, 0x97, 0x69, 0x1c, 0x98, 0x7a, 0xca, 0xbb, 0x2d, 0x08, 0x1b, 0x4c, 0xba, 0x98},
    {0}};
#else
// MiniLinux packages key (ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAINFcJCILgAKyPq5dECUKyJkY5jqDsDT1YwNqL6/4URw+).
// Second slot free for a replacement key.
static constexpr uint8_t kTrustedKeys[2][32] = {
    {0xd1, 0x5c, 0x24, 0x22, 0x0b, 0x80, 0x02, 0xb2, 0x3e, 0xae, 0x5d, 0x10, 0x25, 0x0a, 0xc8, 0x99,
     0x18, 0xe6, 0x3a, 0x83, 0xb0, 0x34, 0xf5, 0x63, 0x03, 0x6a, 0x2f, 0xaf, 0xf8, 0x51, 0x1c, 0x3e},
    {0}};
#endif
static constexpr size_t kTrustedKeyCount = 2;

// Lowest package-list serial this firmware accepts, even on a board that has never
// fetched a list: raise it to the current list's serial when making a release, so a
// freshly flashed board can't be handed an older signed list (replay of a fixed bug).
#ifndef MINILINUX_APT_MIN_SERIAL
#define MINILINUX_APT_MIN_SERIAL 1
#endif
static constexpr uint32_t kMinSerial = MINILINUX_APT_MIN_SERIAL;

}  // namespace pkg
