// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RR_GPL3_RX_RATE_H
#define RR_GPL3_RX_RATE_H
/* Standalone PCM receive rate adaptation. No device, TX/PTT, or GTK deps.
 * Input mono S16LE 16/44.1/48k; output floating-point 8k for Jalocha.
 * 16k retains the legacy pair-average for waveform compatibility.
 * 44.1/48k uses a 32-tap windowed-sinc low-pass (3.5 kHz passband).
 */
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#define RR_RX_FIR_HALF 16
#define RR_RX_HISTORY 64
#define RR_RX_PI 3.14159265358979323846

typedef struct {
   unsigned input_rate;
   uint64_t received;
   double next_output;
   double ring[RR_RX_HISTORY];
   bool paired;
   int16_t previous;
} rr_rx_rate_t;
static inline bool rr_rx_rate_config(rr_rx_rate_t *r, unsigned input_rate) {
   if (!r || (input_rate != 16000 && input_rate != 44100 && input_rate != 48000)) {
      return false;
   }
   *r = (rr_rx_rate_t){0};
   r->input_rate = input_rate;
   r->next_output = RR_RX_FIR_HALF;
   return true;
}
static inline bool rr_rx_rate_push(rr_rx_rate_t *r, int16_t value, double *out) {
   if (r->input_rate == 16000) {
      if (!r->paired) {
         r->previous = value;
         r->paired = true;
         return false;
      }
      *out = ((double)r->previous + value) / 65536.;
      r->paired = false;
      return true;
   }
   r->ring[r->received & (RR_RX_HISTORY - 1)] = (double)value / 32768.;
   r->received++;
   if (r->next_output + RR_RX_FIR_HALF >= (double)r->received) {
      return false;
   }
   const int64_t centre = (int64_t)floor(r->next_output);
   const double fc = 3500. / r->input_rate;
   double sum = 0., normalizer = 0.;
   for (int i = -RR_RX_FIR_HALF + 1; i <= RR_RX_FIR_HALF; i++) {
      const int64_t k = centre + i;
      const double x = r->next_output - k;
      const double window = 0.54 + 0.46 * cos(RR_RX_PI * x / RR_RX_FIR_HALF);
      const double sinc = fabs(x) < 1e-10 ? 2. * fc : sin(2. * RR_RX_PI * fc * x) / (RR_RX_PI * x);
      const double weight = window * sinc;
      normalizer += weight;
      if (k >= 0 && (uint64_t)k < r->received) {
         sum += r->ring[(uint64_t)k & (RR_RX_HISTORY - 1)] * weight;
      }
   }
   *out = normalizer != 0. ? sum / normalizer : 0.;
   r->next_output += (double)r->input_rate / 8000.;
   return true;
}
#endif
