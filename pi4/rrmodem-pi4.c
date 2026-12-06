// SPDX-License-Identifier: GPL-3.0-or-later
/* PI4 Next Generation Beacon known-message MATCHED RECEIVE decoder.
 *
 * A PI4 burst announces a beacon call as 146 4-FSK symbols at 6 baud.
 * This worker detects the independently encoded expected callsign, not
 * arbitrary unknown PI4 messages. A future sequential/Fano decoder can
 * replace the matched filter without changing FD4 or the event format.
 *
 * FD4: 16/44.1/48k S16LE mono receive audio.
 * FD1: bounded pi4.decode JSON, only after a strong full-frame match.
 * No FD5 audio output, command input, radio controls or PTT.
 */
#define _POSIX_C_SOURCE 200809L
#include "pi4-symbols.h"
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

#define PI4_PI 3.14159265358979323846
#define PI4_RATE 8000u
#define PI4_CAPACITY 320000u /* 40 s; compacts to 30 s before wrap */
#define PI4_KEEP 240000u
#define PI4_SYMBOL_LENGTH (8000. / 6.)
#define PI4_FRAME_SAMPLES ((unsigned)(RR_PI4_SYMBOLS * PI4_SYMBOL_LENGTH + 0.5))
#define PI4_HOP 120u            /* 15 ms search resolution */
#define PI4_SCAN_INTERVAL 2400u /* 0.3 s */
#define PI4_PRE_WINDOW ((unsigned)(PI4_SYMBOL_LENGTH * 0.16))
#define PI4_WINDOW ((unsigned)(PI4_SYMBOL_LENGTH * 0.68))

static volatile sig_atomic_t running = 1;
static void stop_signal(int signum) {
   (void)signum;
   running = 0;
}

typedef struct {
   rr_rx_rate_t rate;
   uint8_t expected[RR_PI4_SYMBOLS];
   char call[9];
   unsigned center, input_rate, used, next_scan;
   double coeff[4];
   uint64_t base, last_decode;
   bool decoded_before;
   int16_t pcm[PI4_CAPACITY];
} pi4_rx_t;

static bool unsigned_value(const char *s, unsigned lo, unsigned hi, unsigned *value) {
   if (!s || !*s) {
      return false;
   }
   char *end = NULL;
   errno = 0;
   unsigned long v = strtoul(s, &end, 10);
   if (errno || end == s || *end || v < lo || v > hi) {
      return false;
   }
   *value = (unsigned)v;
   return true;
}
static bool setup(pi4_rx_t *r, int argc, char **argv) {
   if (argc > 4) {
      return false;
   }
   const char *call = argc >= 2 ? argv[1] : "OZ7IGY";
   size_t len = strlen(call);
   if (!len || len > 8) {
      return false;
   }
   for (size_t i = 0; i < len; i++) {
      if (!((call[i] >= 'A' && call[i] <= 'Z') || (call[i] >= '0' && call[i] <= '9') || call[i] == '/' || call[i] == ' ')) {
         return false;
      }
   }
   if (!rr_pi4_make_symbols(call, r->expected)) {
      return false;
   }
   memcpy(r->call, call, len + 1);
   while (len && r->call[len - 1] == ' ') {
      r->call[--len] = 0;
   }
   if (!len) {
      return false;
   }
   r->center = 800;
   r->input_rate = 16000;
   if (argc >= 3 && !unsigned_value(argv[2], 400, 2500, &r->center)) {
      return false;
   }
   if (argc >= 4 && !unsigned_value(argv[3], 16000, 48000, &r->input_rate)) {
      return false;
   }
   if (!rr_rx_rate_config(&r->rate, r->input_rate)) {
      return false;
   }
   for (unsigned i = 0; i < 4; i++) {
      double hz = r->center + RR_PI4_BASE_OFFSET + i * RR_PI4_TONE_SPACING;
      if (hz < 150. || hz >= PI4_RATE / 2. - 150.) {
         return false;
      }
      r->coeff[i] = 2. * cos(2. * PI4_PI * hz / PI4_RATE);
   }
   return true;
}

/* A narrow, phase-insensitive tone-energy detector over the CENTER of
 * each symbol, excluding frequency change edges. Receiver DSP only.
 */
static double tone_energy(const int16_t *pcm, unsigned count, double coeff) {
   double z0 = 0., z1 = 0.;
   for (unsigned i = 0; i < count; i++) {
      double sample = (double)pcm[i] / 32768.;
      double z = sample + coeff * z0 - z1;
      z1 = z0;
      z0 = z;
   }
   double power = z0 * z0 + z1 * z1 - coeff * z0 * z1;
   return fmax(0., 4. * power / ((double)count * count));
}
static bool classify(const pi4_rx_t *r, unsigned start, unsigned symbol, unsigned *tone, double *contrast) {
   unsigned begin = start + (unsigned)llround((symbol + 0.16) * PI4_SYMBOL_LENGTH);
   if (begin + PI4_WINDOW > r->used) {
      return false;
   }
   double max = 0., next = 0., total = 0.;
   unsigned best = 0;
   const int16_t *samples = r->pcm + begin;
   for (unsigned k = 0; k < 4; k++) {
      double energy = tone_energy(samples, PI4_WINDOW, r->coeff[k]);
      total += energy;
      if (energy > max) {
         next = max;
         max = energy;
         best = k;
      } else if (energy > next) {
         next = energy;
      }
   }
   if (max < 0.000018 || max <= next * 1.20 || max * 2.0 < total) {
      return false;
   }
   *tone = best;
   *contrast = fmin(25., max / fmax(next, 1e-8));
   return true;
}
static bool match_frame(pi4_rx_t *r, unsigned start, unsigned *matches, double *confidence) {
   static const unsigned early[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
   unsigned hits = 0;
   for (unsigned i = 0; i < sizeof(early) / sizeof(early[0]); i++) {
      unsigned k = early[i], tone = 0;
      double contrast = 0.;
      if (classify(r, start, k, &tone, &contrast) && tone == r->expected[k]) {
         hits++;
      }
   }
   if (hits < 19) {
      return false;
   }
   hits = 0;
   double score = 0.;
   for (unsigned i = 0; i < RR_PI4_SYMBOLS; i++) {
      unsigned tone = 0;
      double contrast = 0.;
      if (classify(r, start, i, &tone, &contrast) && tone == r->expected[i]) {
         hits++;
         score += contrast;
      }
   }
   /* A random 4-FSK stream would match ~36/146 symbols by chance.
    * Require at least 120 correct and nontrivial tone contrast.
    * This reports correlation, not arbitrary 32-bit FEC decoding.
    */
   if (hits < 120 || score / fmax((double)hits, 1.) < 1.7) {
      return false;
   }
   *matches = hits;
   *confidence = score / (double)hits;
   return true;
}
static void announce(pi4_rx_t *r, unsigned matches, double quality) {
   char row[384];
   int count = snprintf(row, sizeof(row),
                        "{\"type\":\"pi4.decode\",\"mode\":\"PI4\","
                        "\"call\":\"%s\",\"text\":\"%s\",\"carrier_hz\":%u,"
                        "\"matched_symbols\":%u,\"total_symbols\":146,"
                        "\"match_quality\":%.2f,\"matched_beacon\":true}\n",
                        r->call, r->call, r->center, matches, quality);
   if (count > 0 && (size_t)count < sizeof(row)) {
      if (write(STDOUT_FILENO, row, (size_t)count) < 0) { /* drop */
      }
   }
}
static void scan(pi4_rx_t *r) {
   if (r->used < PI4_FRAME_SAMPLES) {
      return;
   }
   unsigned latest = r->used - PI4_FRAME_SAMPLES;
   unsigned first = latest > 5600 ? latest - 5600 : 0;
   /* Align search to the capture clock, so every 15 ms candidate
    * is eventually examined even when the pipe arrives in odd chunks.
    */
   first = first / PI4_HOP * PI4_HOP;
   for (unsigned start = first; start <= latest; start += PI4_HOP) {
      uint64_t absolute = r->base + start;
      if (r->decoded_before) {
         uint64_t distance = absolute > r->last_decode ? absolute - r->last_decode : r->last_decode - absolute;
         if (distance < PI4_RATE * 8u) {
            continue;
         }
      }
      unsigned hits = 0;
      double confidence = 0.;
      if (!match_frame(r, start, &hits, &confidence)) {
         continue;
      }
      announce(r, hits, confidence);
      r->last_decode = absolute;
      r->decoded_before = true;
      break;
   }
}
static void receive(pi4_rx_t *r, int16_t sample) {
   if (r->used == PI4_CAPACITY) {
      memmove(r->pcm, r->pcm + r->used - PI4_KEEP, PI4_KEEP * sizeof(r->pcm[0]));
      r->base += r->used - PI4_KEEP;
      r->used = PI4_KEEP;
      r->next_scan = r->used;
   }
   r->pcm[r->used++] = sample;
   if (r->used >= PI4_FRAME_SAMPLES && r->used >= r->next_scan) {
      scan(r);
      r->next_scan = r->used + PI4_SCAN_INTERVAL;
   }
}
int main(int argc, char **argv) {
   pi4_rx_t *r = calloc(1, sizeof(*r));
   if (!r) {
      return 1;
   }
   if (!setup(r, argc, argv)) {
      fprintf(stderr, "Usage: rrmodem-pi4 [EXPECTED_CALL=OZ7IGY] "
                      "[carrier_hz=800] [16000|44100|48000] (RX-only matched beacon)\n");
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
   unsigned char bytes[4096], previous = 0;
   bool odd = false;
   while (running) {
      struct pollfd pfd = {4, POLLIN, 0};
      int event = poll(&pfd, 1, 100);
      if (event < 0) {
         if (errno == EINTR) {
            continue;
         }
         break;
      }
      if (pfd.revents & POLLIN) {
         ssize_t count = read(4, bytes, sizeof(bytes));
         if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
            continue;
         }
         if (count <= 0) {
            break;
         }
         for (ssize_t i = 0; i < count; i++) {
            if (!odd) {
               previous = bytes[i];
               odd = true;
               continue;
            }
            int16_t raw = (int16_t)((uint16_t)previous | ((uint16_t)bytes[i] << 8));
            odd = false;
            double out = 0.;
            if (rr_rx_rate_push(&r->rate, raw, &out)) {
               double scaled = fmax(-1., fmin(1., out));
               receive(r, (int16_t)lrint(scaled * 32767.));
            }
         }
      }
      if ((pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) && !(pfd.revents & POLLIN)) {
         break;
      }
   }
   free(r);
   return 0;
}
