// SPDX-License-Identifier: GPL-3.0-or-later
/* Experimental IFKP / FSQ text receive-only worker.
 * Implements fldigi's published 33-tone differential (+1) symbol scheme,
 * IFKP.V1/FSQ varicode and per-symbol correlation; 16/44.1/48k mono S16LE
 * on FD4 is resampled to the 8k analysis clock.
 *
 * Not yet an on-air validated fldigi replacement: adaptive timing, AFC,
 * selective fading compensation, IFKP image and FSQ directed-address
 * protocol interpretation remain future work. No FD0 TX, FD5 or PTT.
 */
#define _POSIX_C_SOURCE 200809L
#include "ifkplus-varicode.h"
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

#define RR_ANALYSIS_RATE 8000u
#define RR_TONES 33u
#define RR_RING 16384u
#define RR_BOOT 65536u
#define RR_MAX_TEXT 160u
#define RR_PI 3.141592653589793238462643
static volatile sig_atomic_t running = 1;
static void signal_stop(int unused) {
   (void)unused;
   running = 0;
}

typedef struct {
   bool fsq, reverse, locked, have_tone, have_nibble;
   unsigned input_rate, center, quiet, last_tone, prev_nibble, stored, target;
   double baud, spacing, symbol_samples, next_symbol, quality;
   uint64_t seen, last_output;
   int16_t ring[RR_RING], startup[RR_BOOT];
   char name[16], text[RR_MAX_TEXT];
   unsigned text_count;
   rr_rx_rate_t input;
} rr_ifkplus_t;

static bool parse_number(const char *s, unsigned *out) {
   if (!s || !*s) {
      return false;
   }
   char *end = NULL;
   errno = 0;
   unsigned long value = strtoul(s, &end, 10);
   if (errno || end == s || *end || value > 1000000) {
      return false;
   }
   *out = (unsigned)value;
   return true;
}

static bool configure(rr_ifkplus_t *w, int argc, char **argv) {
   if (argc > 4) {
      return false;
   }
   const char *name = argc > 1 ? argv[1] : (w->fsq ? "FSQ3" : "IFKP1");
   if (w->fsq) {
      if (!strcmp(name, "FSQ15")) {
         w->baud = 12000. / 8192.;
      } else if (!strcmp(name, "FSQ2")) {
         w->baud = 12000. / 6144.;
      } else if (!strcmp(name, "FSQ3")) {
         w->baud = 12000. / 4096.;
      } else if (!strcmp(name, "FSQ45")) {
         w->baud = 12000. / 3072.;
      } else if (!strcmp(name, "FSQ6")) {
         w->baud = 12000. / 2048.;
      } else {
         return false;
      }
      w->spacing = 3. * 12000. / 4096.;
   } else {
      if (!strcmp(name, "IFKP05")) {
         w->baud = 16000. / 8192.;
      } else if (!strcmp(name, "IFKP1")) {
         w->baud = 16000. / 4096.;
      } else if (!strcmp(name, "IFKP2")) {
         w->baud = 16000. / 2048.;
      } else {
         return false;
      }
      w->spacing = 3. * 16000. / 4096.;
   }
   snprintf(w->name, sizeof(w->name), "%s", name);
   w->center = 1500;
   w->input_rate = 16000;
   if (argc >= 3 && (!parse_number(argv[2], &w->center) || w->center < 400 || w->center > 5000)) {
      return false;
   }
   if (argc >= 4 && !parse_number(argv[3], &w->input_rate)) {
      return false;
   }
   if (!rr_rx_rate_config(&w->input, w->input_rate)) {
      return false;
   }
   if (w->center <= 16. * w->spacing + 150. || w->center + 16. * w->spacing + 150. >= RR_ANALYSIS_RATE / 2.) {
      return false;
   }
   w->symbol_samples = RR_ANALYSIS_RATE / w->baud;
   w->target = (unsigned)ceil(w->symbol_samples * 3.5);
   if (w->target >= RR_BOOT || w->symbol_samples >= RR_RING / 2) {
      return false;
   }
   return true;
}
static double tone_power(const int16_t *pcm, unsigned n, double hz) {
   const double coeff = 2. * cos(2. * RR_PI * hz / RR_ANALYSIS_RATE);
   double q0 = 0., q1 = 0.;
   for (unsigned i = 0; i < n; i++) {
      const double next = (double)pcm[i] / 32768. + coeff * q0 - q1;
      q1 = q0;
      q0 = next;
   }
   return fmax(0., 4. * (q0 * q0 + q1 * q1 - coeff * q0 * q1) / ((double)n * n));
}
static void publish(rr_ifkplus_t *w) {
   if (!w->text_count) {
      return;
   }
   char escaped[RR_MAX_TEXT * 2 + 2];
   unsigned used = 0;
   for (unsigned i = 0; i < w->text_count; i++) {
      unsigned char ch = (unsigned char)w->text[i];
      if (ch == '\n') {
         escaped[used++] = '\\';
         escaped[used++] = 'n';
         continue;
      }
      if (ch == '"' || ch == '\\') {
         escaped[used++] = '\\';
      }
      if (ch >= 32 && ch < 127) {
         escaped[used++] = (char)ch;
      }
   }
   escaped[used] = 0;
   char output[512];
   int length = snprintf(output, sizeof(output),
                         "{\"type\":\"%s.decode\",\"mode\":\"%s\","
                         "\"center_hz\":%u,\"locked\":%s,\"quality\":%.2f,\"text\":\"%s\"}\n",
                         w->fsq ? "fsq" : "ifkp", w->name, w->center, w->locked ? "true" : "false", w->quality, escaped);
   if (length > 0 && (size_t)length < sizeof(output)) {
      if (write(STDOUT_FILENO, output, (size_t)length) < 0) { /* drop */
      }
   }
   w->text_count = 0;
}
static void character(rr_ifkplus_t *w, int ch) {
   if (ch != '\n' && (ch < 32 || ch > 126)) {
      return;
   }
   if (w->text_count + 1 >= RR_MAX_TEXT) {
      publish(w);
   }
   w->text[w->text_count++] = (char)ch;
   w->last_output = w->seen;
   if (ch == '\n') {
      publish(w);
   }
}
static void nibble(rr_ifkplus_t *w, unsigned symbol) {
   if (symbol > 31) {
      return;
   }
   if (!w->have_nibble) {
      w->prev_nibble = symbol;
      w->have_nibble = true;
      return;
   }
   if (w->prev_nibble < 29) {
      int decoded = rr_ifkplus_decode(w->fsq, w->prev_nibble, symbol);
      if (decoded > 0) {
         character(w, decoded);
      }
   }
   w->prev_nibble = symbol;
}
static void symbol(rr_ifkplus_t *w, unsigned tone) {
   if (w->have_tone) {
      unsigned delta = (tone + RR_TONES - w->last_tone) % RR_TONES;
      if (delta >= 1 && delta <= 32) {
         nibble(w, delta - 1);
      } else {
         w->have_nibble = false;
      }
   }
   w->last_tone = tone;
   w->have_tone = true;
}
static void receive_locked(rr_ifkplus_t *w, int16_t pcm) {
   w->ring[w->seen & (RR_RING - 1u)] = pcm;
   w->seen++;
   if ((double)w->seen >= w->next_symbol) {
      unsigned n = (unsigned)llround(w->symbol_samples);
      if (n < 256 || n >= RR_RING) {
         return;
      }
      int16_t window[8192];
      for (unsigned j = 0; j < n; j++) {
         window[j] = w->ring[(w->seen - n + j) & (RR_RING - 1u)];
      }
      double peak = 0., runner = 0., sum = 0.;
      unsigned best = 0;
      for (unsigned k = 0; k < RR_TONES; k++) {
         double hz = w->center + ((double)k - 16.) * w->spacing;
         double power = tone_power(window, n, hz);
         sum += power;
         if (power > peak) {
            runner = peak;
            peak = power;
            best = k;
         } else if (power > runner) {
            runner = power;
         }
      }
      w->quality = peak / (runner + 1e-9);
      if (peak > 0.000025 && w->quality > 1.22 && peak > sum / (double)RR_TONES * 2.0) {
         symbol(w, best);
         w->quiet = 0;
      } else if (++w->quiet > 5) {
         publish(w);
         w->locked = false;
         w->stored = 0;
         w->seen = 0;
         w->quiet = 0;
         w->have_tone = false;
         w->have_nibble = false;
         return;
      }
      w->next_symbol += w->symbol_samples;
   }
   if (w->text_count && w->seen - w->last_output > RR_ANALYSIS_RATE * 4) {
      publish(w);
   }
}
static bool start_detect(rr_ifkplus_t *w, unsigned *start) {
   unsigned chunk = RR_ANALYSIS_RATE / 80u; // 12.5ms
   double highest = 0.;
   for (unsigned i = 0; i + chunk <= w->stored; i += chunk) {
      double energy = 0.;
      for (unsigned j = i; j < i + chunk; j++) {
         energy += (double)w->startup[j] * w->startup[j];
      }
      highest = fmax(highest, sqrt(energy / chunk));
   }
   if (highest < 600.) {
      return false;
   }
   for (unsigned i = 0; i + chunk <= w->stored; i += chunk) {
      double energy = 0.;
      for (unsigned j = i; j < i + chunk; j++) {
         energy += (double)w->startup[j] * w->startup[j];
      }
      if (sqrt(energy / chunk) > fmax(600., highest * .26)) {
         *start = i;
         return true;
      }
   }
   return false;
}
static void receive(rr_ifkplus_t *w, int16_t pcm) {
   if (w->locked) {
      receive_locked(w, pcm);
      return;
   }
   if (w->stored >= RR_BOOT) {
      return;
   }
   w->startup[w->stored++] = pcm;
   if (w->stored < w->target) {
      return;
   }
   unsigned onset = 0;
   if (start_detect(w, &onset)) {
      w->locked = true;
      w->seen = 0;
      w->quiet = 0;
      w->have_tone = false;
      w->have_nibble = false;
      w->next_symbol = onset + w->symbol_samples;
      unsigned count = w->stored;
      for (unsigned j = 0; j < count; j++) {
         receive_locked(w, w->startup[j]);
      }
      w->stored = 0;
   } else {
      unsigned keep = (unsigned)ceil(w->symbol_samples);
      memmove(w->startup, w->startup + w->stored - keep, keep * sizeof(w->startup[0]));
      w->stored = keep;
   }
}
int main(int argc, char **argv) {
   rr_ifkplus_t *w = calloc(1, sizeof(*w));
   if (!w) {
      return 1;
   }
#ifdef RR_FSQ_WORKER
   w->fsq = true;
#endif
   if (!configure(w, argc, argv)) {
      fprintf(stderr,
              "Usage: rrmodem-%s [%s] [center=1500] "
              "[16000|44100|48000] (RX only)\n",
              w->fsq ? "fsq" : "ifkp", w->fsq ? "FSQ15|2|3|45|6" : "IFKP05|1|2");
      free(w);
      return 2;
   }
   signal(SIGINT, signal_stop);
   signal(SIGTERM, signal_stop);
   signal(SIGPIPE, SIG_IGN);
   int flags = fcntl(STDOUT_FILENO, F_GETFL);
   if (flags >= 0) {
      (void)fcntl(STDOUT_FILENO, F_SETFL, flags | O_NONBLOCK);
   }
   unsigned char input[4096], low = 0;
   bool odd = false;
   while (running) {
      struct pollfd pfd = {4, POLLIN, 0};
      int rc = poll(&pfd, 1, 100);
      if (rc < 0) {
         if (errno == EINTR) {
            continue;
         }
         break;
      }
      if (pfd.revents & POLLIN) {
         ssize_t count = read(4, input, sizeof(input));
         if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
            continue;
         }
         if (count <= 0) {
            break;
         }
         for (ssize_t j = 0; j < count; j++) {
            if (!odd) {
               low = input[j];
               odd = true;
               continue;
            }
            int16_t sample = (int16_t)((uint16_t)low | ((uint16_t)input[j] << 8));
            odd = false;
            double out = 0.;
            if (rr_rx_rate_push(&w->input, sample, &out)) {
               int16_t y = (int16_t)lrint(fmax(-1., fmin(1., out)) * 32767.);
               receive(w, y);
            }
         }
      }
      if ((pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) && !(pfd.revents & POLLIN)) {
         break;
      }
   }
   if (w->have_nibble && w->prev_nibble < 29) {
      int ch = rr_ifkplus_decode(w->fsq, w->prev_nibble, 0);
      if (ch > 0) {
         character(w, ch);
      }
   }
   publish(w);
   free(w);
   return 0;
}
