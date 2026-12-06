// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RR_PI4_SYMBOLS_H
#define RR_PI4_SYMBOLS_H
/* PI4 beacon symbol rules transcribed from OZ2M's open mode specification:
 * https://rudius.net/oz2m/ngnb/pi4.htm
 *
 * This helper computes EXPECTED receive signatures for a known eight-
 * character beacon call. It is not a transmit encoder or an arbitrary-
 * message Fano/Viterbi decoder. No rig or transmit interface exists.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define RR_PI4_SYMBOLS 146
#define RR_PI4_DURATION_SECONDS (146.0 / 6.0)
#define RR_PI4_TONE_SPACING (12000.0 / 2048.0 * 40.0)
#define RR_PI4_BASE_OFFSET (-RR_PI4_TONE_SPACING / 2.0)

static const uint8_t rr_pi4_sync[RR_PI4_SYMBOLS] = {
   0, 0, 1, 0, 0, 1, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1,
   0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1,
   0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1};

static inline unsigned rr_pi4_parity(uint32_t value) {
   unsigned p = 0;
   while (value) {
      p ^= value & 1u;
      value >>= 1;
   }
   return p;
}
static inline unsigned rr_pi4_reverse8(unsigned n) {
   unsigned r = 0;
   for (unsigned i = 0; i < 8; i++) {
      r = (r << 1) | (n & 1u);
      n >>= 1;
   }
   return r;
}
static inline bool rr_pi4_make_symbols(const char *message, uint8_t output[RR_PI4_SYMBOLS]) {
   static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ /";
   if (!message || !output) {
      return false;
   }
   size_t len = strlen(message);
   if (!len || len > 8) {
      return false;
   }
   uint64_t source = 0;
   for (size_t i = 0; i < 8; i++) {
      const char *found = strchr(alphabet, i < len ? message[i] : ' ');
      if (!found) {
         return false;
      }
      source = source * 38u + (uint64_t)(found - alphabet);
   }
   uint8_t coded[RR_PI4_SYMBOLS] = {0}, interleaved[RR_PI4_SYMBOLS] = {0};
   uint32_t shift = 0;
   for (unsigned i = 0; i < 73; i++) {
      shift = (shift << 1) | ((source >> 41) & 1u);
      source <<= 1;
      coded[2 * i] = (uint8_t)rr_pi4_parity(shift & 0xF2D05351u);
      coded[2 * i + 1] = (uint8_t)rr_pi4_parity(shift & 0xE4613C47u);
   }
   unsigned pos = 0;
   for (unsigned i = 0; i < 256; i++) {
      unsigned address = rr_pi4_reverse8(i);
      if (pos < RR_PI4_SYMBOLS && address < RR_PI4_SYMBOLS) {
         interleaved[address] = coded[pos++];
      }
   }
   if (pos != RR_PI4_SYMBOLS) {
      return false;
   }
   for (unsigned i = 0; i < RR_PI4_SYMBOLS; i++) {
      output[i] = (uint8_t)(rr_pi4_sync[i] + 2 * interleaved[i]);
   }
   return true;
}
#endif
