// SPDX-License-Identifier: GPL-3.0-or-later
/* Independent receiver-only SRC checks: passband and aliased HF rejection.
 * No FD5, TX waveform paths, audio devices or rig access.
 */
#include "../common/rx-rate.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
static double wave(unsigned rate, double hz, unsigned *count) {
   rr_rx_rate_t r;
   assert(rr_rx_rate_config(&r, rate));
   double ss = 0., output = 0.;
   *count = 0;
   for (unsigned i = 0; i < rate; i++) {
      int16_t pcm = (int16_t)(12000 * sin(2 * RR_RX_PI * hz * i / rate));
      if (rr_rx_rate_push(&r, pcm, &output)) {
         ss += output * output;
         (*count)++;
      }
   }
   assert(*count > 7900 && *count <= 8000);
   return sqrt(ss / (*count));
}
int main(void) {
   rr_rx_rate_t invalid;
   assert(!rr_rx_rate_config(&invalid, 8000));
   assert(!rr_rx_rate_config(&invalid, 22050));
   for (unsigned k = 0; k < 3; k++) {
      unsigned rate = k == 0 ? 16000 : k == 1 ? 44100 : 48000;
      unsigned n = 0;
      double pass = wave(rate, 1500., &n);
      assert(pass > .21 && pass < .28);
      if (rate > 16000) {
         double reject = wave(rate, 6200., &n);
         assert(reject < pass * .03);
      }
   }
   puts("PASS: 16/44.1/48k RX SRC 8k passband and >30dB anti-aliasing");
   return 0;
}
