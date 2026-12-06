// SPDX-License-Identifier: GPL-3.0-or-later
/* Receive-only Reed-Solomon Identification (RSID) detector, GPLv3 process.
 *
 * Fldigi RSID: 15 GF(16) Reed-Solomon symbols, 16 audio tones spaced
 * 11025/1024 Hz, 1024/11025 s per symbol. Mode IDs and GF16 polynomial
 * are from fldigi src/rsid/rsid.cxx and rsid_defs.cxx, GPLv3+.
 *
 * This worker NEVER transmits: no fd0 TX commands, fd5 PCM or PTT.
 * FD4: 16/44.1/48k mono S16LE -> anti-aliased 8k.
 * FD1: bounded rsid.detect JSON (mode / identifier / center / confidence).
 *
 * Initial implementation: fixed tuned audio center, burst-onset acquisition,
 * one-tone decision per symbol and <=2 RS codeword errors. Real-RF tests,
 * moving AFC and wideband search are NOT implemented yet.
 */
#define _POSIX_C_SOURCE 200809L
#include "rsid-catalog.h"
#include "../common/rx-rate.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RR_PI 3.141592653589793238462643
#define RR_RSID_RATE 8000.
#define RR_RSID_SYMBOL (RR_RSID_RATE * 1024. / 11025.)
#define RR_RSID_SPACING (11025. / 1024.)
#define RR_RSID_COUNT 15u
#define RR_RSID_CAPTURE 26000u
#define RR_RSID_STEP 80u
#define RR_RSID_SCAN 320u

static volatile sig_atomic_t running = 1;
static void stop_signal(int signo) {
   (void)signo;
   running = 0;
}
typedef struct {
   rr_rx_rate_t input;
   unsigned input_rate, center, used, next_try;
   bool secondary;
   int16_t pcm[RR_RSID_CAPTURE];
} rsid_rx_t;

static unsigned gf16_mul(unsigned a, unsigned b) {
   unsigned product = 0;
   for (unsigned i = 0; i < 4; i++) {
      if (b & 1) {
         product ^= a;
      }
      b >>= 1;
      a <<= 1;
      if (a & 0x10) {
         a ^= 0x13;
      }
   }
   return product & 15;
}
static void rsid_encode(unsigned id, uint8_t code[RR_RSID_COUNT]) {
   static const uint8_t indices[12] = {2, 4, 8, 9, 11, 15, 7, 14, 5, 10, 13, 3};
   memset(code, 0, RR_RSID_COUNT);
   code[0] = (uint8_t)((id >> 8) & 15);
   code[1] = (uint8_t)((id >> 4) & 15);
   code[2] = (uint8_t)(id & 15);
   for (unsigned i = 0; i < 12; i++) {
      for (unsigned j = RR_RSID_COUNT - 1; j > 0; j--) {
         code[j] = (uint8_t)(code[j - 1] ^ gf16_mul(code[j], indices[i]));
      }
      code[0] = (uint8_t)gf16_mul(code[0], indices[i]);
   }
}
static bool parse(unsigned *out, const char *s, unsigned lo, unsigned hi) {
   if (!s || !*s) {
      return false;
   }
   char *end = NULL;
   errno = 0;
   unsigned long val = strtoul(s, &end, 10);
   if (errno || end == s || *end || val < lo || val > hi) {
      return false;
   }
   *out = (unsigned)val;
   return true;
}
static double power_bin(const int16_t *pcm, unsigned n, double hz) {
   const double coeff = 2. * cos(2. * RR_PI * hz / RR_RSID_RATE);
   double q0 = 0., q1 = 0.;
   for (unsigned i = 0; i < n; i++) {
      double sample = (double)pcm[i] / 32768.;
      /* Gentle cosine window for near-bin carrier leakage suppression. */
      sample *= 0.5 - 0.5 * cos(2. * RR_PI * i / (double)(n - 1));
      double next = sample + coeff * q0 - q1;
      q1 = q0;
      q0 = next;
   }
   return fmax(0., 4. * (q0 * q0 + q1 * q1 - coeff * q0 * q1) / ((double)n * n));
}
static int find_onset(const rsid_rx_t *r, unsigned *out) {
   if (r->used < RR_RSID_COUNT * (unsigned)ceil(RR_RSID_SYMBOL)) {
      return 0;
   }
   unsigned last = r->used - (unsigned)ceil(RR_RSID_COUNT * RR_RSID_SYMBOL);
   if (last >= r->used) {
      return 0;
   }
   for (unsigned i = 0; i + RR_RSID_STEP <= r->used && i <= last; i += RR_RSID_STEP) {
      double energy = 0.;
      for (unsigned j = i; j < i + RR_RSID_STEP; j++) {
         energy += (double)r->pcm[j] * r->pcm[j];
      }
      if (sqrt(energy / RR_RSID_STEP) > 900.) {
         *out = i;
         return 1;
      }
   }
   return 0;
}
static bool observed_tones(const rsid_rx_t *r, unsigned start, uint8_t tones[RR_RSID_COUNT], double *confidence) {
   double quality = 0.;
   for (unsigned sym = 0; sym < RR_RSID_COUNT; sym++) {
      unsigned a = start + (unsigned)llround(RR_RSID_SYMBOL * sym);
      unsigned b = start + (unsigned)llround(RR_RSID_SYMBOL * (sym + 1));
      if (b > r->used || b - a < 500) {
         return false;
      }
      double best = 0., second = 0., total = 0.;
      unsigned peak = 0;
      for (unsigned k = 0; k < 16; k++) {
         double frequency = r->center + ((double)k - 7.) * RR_RSID_SPACING;
         double power = power_bin(r->pcm + a, b - a, frequency);
         total += power;
         if (power > best) {
            second = best;
            best = power;
            peak = k;
         } else if (power > second) {
            second = power;
         }
      }
      if (best < 0.000015 || best < total / 16. * 2.8 || best < second * 1.22) {
         return false;
      }
      tones[sym] = (uint8_t)peak;
      quality += fmin(20., best / fmax(second, 1e-9));
   }
   *confidence = quality / RR_RSID_COUNT;
   return true;
}
static const rr_rsid_id_t *recognize(const uint8_t observed[RR_RSID_COUNT], bool secondary, unsigned *errors) {
   const rr_rsid_id_t *list = secondary ? rr_rsid_secondary : rr_rsid_primary;
   const size_t count = secondary ? RR_RSID_SECONDARY_COUNT : RR_RSID_PRIMARY_COUNT;
   const rr_rsid_id_t *best = NULL;
   unsigned distance = 3, ties = 0;
   uint8_t expect[RR_RSID_COUNT];
   for (size_t i = 0; i < count; i++) {
      rsid_encode(list[i].id, expect);
      unsigned bad = 0;
      for (unsigned j = 0; j < RR_RSID_COUNT; j++) {
         if (observed[j] != expect[j]) {
            bad++;
         }
      }
      if (bad < distance) {
         distance = bad;
         best = &list[i];
         ties = 0;
      } else if (bad == distance && bad <= 2) {
         ties++;
      }
   }
   if (distance > 2 || ties) {
      return NULL;
   }
   *errors = distance;
   return best;
}
static void report(const rsid_rx_t *r, const rr_rsid_id_t *id, unsigned errors, double quality) {
   /* Identifier labels are compile-time ASCII tokens, not RF-provided text.
    * Explicitly mark RX-only; RSID detection is NOT permission to transmit.
    */
   char row[400];
   int len = snprintf(row, sizeof(row),
                      "{\"type\":\"rsid.detect\",\"mode\":\"%s\",\"rsid\":%u,"
                      "\"extended\":%s,\"center_hz\":%u,\"symbol_errors\":%u,"
                      "\"confidence\":%.2f,\"text\":\"RSID %s\"}\n",
                      id->name, id->id, r->secondary ? "true" : "false", r->center, errors, quality, id->name);
   if (len > 0 && (size_t)len < sizeof(row)) {
      ssize_t n = write(STDOUT_FILENO, row, (size_t)len);
      (void)n;
   }
}
static void detect(rsid_rx_t *r) {
   unsigned start = 0;
   if (!find_onset(r, &start)) {
      return;
   }
   uint8_t tones[RR_RSID_COUNT];
   double quality = 0.;
   if (!observed_tones(r, start, tones, &quality)) {
      return;
   }
   unsigned errors = 0;
   const rr_rsid_id_t *id = recognize(tones, r->secondary, &errors);
   if (!id) {
      return;
   }
   if (!r->secondary && id->id == 6) {
      r->secondary = true; /* fldigi ESCAPE: next group uses RSID_LIST2 */
   } else {
      report(r, id, errors, quality);
      r->secondary = false;
   }
   r->used = 0;
   r->next_try = 0;
}
static void receive(rsid_rx_t *r, int16_t pcm) {
   if (r->used == RR_RSID_CAPTURE) {
      /* Rescan on new data; retain 0.8s of tail to acquire a new burst. */
      memmove(r->pcm, r->pcm + r->used - 6400, 6400 * sizeof(r->pcm[0]));
      r->used = 6400;
      r->next_try = 0;
   }
   r->pcm[r->used++] = pcm;
   if (r->used >= 12000 && r->used >= r->next_try) {
      detect(r);
      r->next_try = r->used + RR_RSID_SCAN;
   }
}
int main(int argc, char **argv) {
   if (argc > 3) {
      fprintf(stderr, "Usage: rrmodem-rsid [center=1500] [16000|44100|48000] (RX only)\n");
      return 2;
   }
   rsid_rx_t *r = calloc(1, sizeof(*r));
   if (!r) {
      return 1;
   }
   r->center = 1500;
   r->input_rate = 16000;
   if ((argc > 1 && !parse(&r->center, argv[1], 300, 5000)) || (argc > 2 && !parse(&r->input_rate, argv[2], 16000, 48000)) ||
       !rr_rx_rate_config(&r->input, r->input_rate) || r->center <= 7 * RR_RSID_SPACING + 150 || r->center + 8 * RR_RSID_SPACING >= RR_RSID_RATE / 2. - 150) {
      free(r);
      return 2;
   }
   signal(SIGINT, stop_signal);
   signal(SIGTERM, stop_signal);
   signal(SIGPIPE, SIG_IGN);
   int flags = fcntl(STDOUT_FILENO, F_GETFL);
   if (flags >= 0) {
      (void)fcntl(STDOUT_FILENO, F_SETFL, flags | O_NONBLOCK);
   }
   unsigned char in[4096], previous = 0;
   bool odd = false;
   while (running) {
      struct pollfd fd = {4, POLLIN, 0};
      int polled = poll(&fd, 1, 100);
      if (polled < 0) {
         if (errno == EINTR) {
            continue;
         }
         break;
      }
      if (fd.revents & POLLIN) {
         ssize_t n = read(4, in, sizeof(in));
         if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
            continue;
         }
         if (n <= 0) {
            break;
         }
         for (ssize_t i = 0; i < n; i++) {
            if (!odd) {
               previous = in[i];
               odd = true;
               continue;
            }
            int16_t sample = (int16_t)((uint16_t)previous | ((uint16_t)in[i] << 8));
            odd = false;
            double out = 0.;
            if (rr_rx_rate_push(&r->input, sample, &out)) {
               int16_t y = (int16_t)lrint(fmax(-1., fmin(1., out)) * 32767.);
               receive(r, y);
            }
         }
      }
      if ((fd.revents & (POLLHUP | POLLERR | POLLNVAL)) && !(fd.revents & POLLIN)) {
         break;
      }
   }
   free(r);
   return 0;
}
