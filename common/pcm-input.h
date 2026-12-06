// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RR_GPL3_PCM_INPUT_H
#define RR_GPL3_PCM_INPUT_H
/* Standalone Olivia receive adapter: FD4 mono S16LE 16k -> 8k float.
 * No shared RustyRig client/server libraries, no TX hardware or PTT.
 * The simple two-sample average is intentionally equivalent in sample rate
 * to the historical worker interface; replace with a proper low-pass FIR
 * when a negotiated sample-rate decoder is available.
 */
#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
typedef void (*rr_gpl3_rx_handler)(const float *, size_t, void *);
static inline int rr_modem_rx_loop(rr_gpl3_rx_handler deliver, void *ctx) {
   unsigned char buf[4096];
   float block[1024];
   unsigned used = 0;
   unsigned char previous_byte = 0;
   int16_t first_sample = 0;
   int pending_byte = 0, pending_sample = 0;
   for (;;) {
      ssize_t nr = read(4, buf, sizeof(buf));
      if (nr == 0) {
         return 0;
      }
      if (nr < 0) {
         if (errno == EINTR) {
            continue;
         }
         return -1;
      }
      for (ssize_t j = 0; j < nr; j++) {
         if (!pending_byte) {
            previous_byte = buf[j];
            pending_byte = 1;
            continue;
         }
         int16_t pcm = (int16_t)((uint16_t)previous_byte | ((uint16_t)buf[j] << 8));
         pending_byte = 0;
         if (!pending_sample) {
            first_sample = pcm;
            pending_sample = 1;
            continue;
         }
         block[used++] = ((float)first_sample + (float)pcm) / 65536.f;
         pending_sample = 0;
         if (used == 1024) {
            deliver(block, used, ctx);
            used = 0;
         }
      }
      if (used) {
         deliver(block, used, ctx);
         used = 0;
      }
   }
}
#endif
