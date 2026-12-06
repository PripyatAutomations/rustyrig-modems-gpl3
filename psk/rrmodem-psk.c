// SPDX-License-Identifier: GPL-3.0-or-later
/* Standalone PSK31/63/125 process using jfrancis42/libpsk.
 * Conservative license boundary: upstream README lists GPL-3.0, even
 * though individual source files say MIT. This implementation is GPL-3+.
 *
 * FD4: mono PCM16 16k RX, converted to 8k samples
 * FD1: decoded text; FD0: TX, START, DATAHEX, END, CANCEL
 * FD5: TX PCM16 16k ONLY with an authorized host TX route
 * FD3: TX_DONE; does NOT assert PTT or select an RF frequency.
 */
#define _GNU_SOURCE
#include <psk.h>
#include "../common/pcm-input.h"
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

enum { OUT_FRAMES = 160, COMMAND_LIMIT = 512 };
typedef struct {
   psk_tx_t *tx;
   psk_mode_t mode;
   float center;
   int streaming, active;
   float previous;
   unsigned char pcm[OUT_FRAMES * 4];
   size_t awaiting, delivered;
} tx_state_t;
static void receive_char(char ch, void *unused) {
   (void)unused;
   if (ch) {
      (void)fputc((unsigned char)ch, stdout);
      (void)fflush(stdout);
   }
}
static void deliver_rx(const float *samples, size_t length, void *ctx) {
   psk_rx_feed((psk_rx_t *)ctx, samples, length);
}
static void *rx_worker(void *arg) {
   (void)rr_modem_rx_loop(deliver_rx, arg);
   return NULL;
}
static int nibble(unsigned char c) {
   if (c >= '0' && c <= '9') {
      return c - '0';
   }
   if (c >= 'A' && c <= 'F') {
      return c - 'A' + 10;
   }
   if (c >= 'a' && c <= 'f') {
      return c - 'a' + 10;
   }
   return -1;
}
static void cancel_tx(tx_state_t *s) {
   psk_tx_destroy(s->tx);
   s->tx = psk_tx_create(8000, s->center, s->mode);
   s->streaming = s->active = 0;
   s->previous = 0.f;
   s->awaiting = s->delivered = 0;
}
static void handle_command(tx_state_t *s, const char *command) {
   if (!strcmp(command, "CANCEL")) {
      cancel_tx(s);
      return;
   }
   if (!s->tx) {
      return;
   }
   if (!strcmp(command, "START")) {
      if (!s->active) {
         s->streaming = s->active = 1;
         (void)psk_tx_write(s->tx, " ", 1);
      }
      return;
   }
   if (!strcmp(command, "END")) {
      s->streaming = 0;
      return;
   }
   if (!strncmp(command, "TX ", 3)) {
      size_t size = strlen(command + 3);
      if (size && psk_tx_write(s->tx, command + 3, size)) {
         s->active = 1;
      }
      return;
   }
   if (strncmp(command, "DATAHEX ", 8) || !s->streaming) {
      return;
   }
   size_t size = strlen(command + 8);
   if (!size || size > 480 || (size & 1)) {
      return;
   }
   char decoded[240];
   for (size_t i = 0; i < size / 2; i++) {
      int a = nibble((unsigned char)command[8 + i * 2]);
      int b = nibble((unsigned char)command[9 + i * 2]);
      if (a < 0 || b < 0) {
         return;
      }
      decoded[i] = (char)((a << 4) | b);
   }
   (void)psk_tx_write(s->tx, decoded, size / 2);
}
static int16_t quantize(float x) {
   x = fmaxf(-1.f, fminf(1.f, x * 0.75f));
   return (int16_t)lrintf(x * 32767.f);
}
static void append_sample(unsigned char *out, unsigned index, int16_t sample) {
   out[index * 2] = (unsigned char)((uint16_t)sample & 0xffu);
   out[index * 2 + 1] = (unsigned char)(((uint16_t)sample >> 8) & 0xffu);
}
static int flush_tx(tx_state_t *s) {
   if (!s->awaiting) {
      return 0;
   }
   ssize_t count = send(5, s->pcm + s->delivered, s->awaiting - s->delivered, MSG_DONTWAIT | MSG_NOSIGNAL);
   if (count > 0) {
      s->delivered += (size_t)count;
   } else if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
      return -1;
   }
   if (s->delivered == s->awaiting) {
      s->awaiting = s->delivered = 0;
   }
   return 0;
}
static int run(tx_state_t *s) {
   unsigned char input[256];
   char line[COMMAND_LIMIT];
   size_t used = 0;
   float frame[OUT_FRAMES];
   while (s->tx) {
      struct pollfd command_fd = {.fd = 0, .events = POLLIN};
      int polled = poll(&command_fd, 1, 20);
      if (polled < 0) {
         if (errno == EINTR) {
            continue;
         }
         return -1;
      }
      if (command_fd.revents & (POLLHUP | POLLERR | POLLNVAL)) {
         break;
      }
      if (polled > 0 && (command_fd.revents & POLLIN)) {
         ssize_t count = read(0, input, sizeof(input));
         if (count == 0) {
            break;
         }
         if (count < 0) {
            if (errno == EINTR || errno == EAGAIN) {
               continue;
            }
            break;
         }
         for (ssize_t j = 0; j < count; j++) {
            if (input[j] == '\n') {
               line[used] = '\0';
               handle_command(s, line);
               used = 0;
            } else if (input[j] != '\r') {
               if (used < sizeof(line) - 1) {
                  line[used++] = (char)input[j];
               } else {
                  used = 0; /* reject overlong input */
               }
            }
         }
      }
      if (flush_tx(s) < 0) {
         break;
      }
      if (s->streaming && !s->awaiting && psk_tx_idle(s->tx)) {
         (void)psk_tx_write(s->tx, " ", 1);
      }
      if (!s->awaiting && !psk_tx_idle(s->tx)) {
         if (psk_tx_read(s->tx, frame, OUT_FRAMES) != OUT_FRAMES) {
            break;
         }
         for (unsigned i = 0; i < OUT_FRAMES; i++) {
            float current = frame[i];
            append_sample(s->pcm, i * 2, quantize(0.5f * (s->previous + current)));
            append_sample(s->pcm, i * 2 + 1, quantize(current));
            s->previous = current;
         }
         s->awaiting = sizeof(s->pcm);
         s->delivered = 0;
      }
      if (s->active && !s->streaming && !s->awaiting && psk_tx_idle(s->tx)) {
         static const char done[] = "TX_DONE";
         (void)send(3, done, sizeof(done) - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
         s->active = 0;
      }
   }
   return 0;
}
int main(int argc, char **argv) {
   static const char *const modes[] = {"BPSK31", "QPSK31", "BPSK63", "BPSK125", "QPSK63", "QPSK125"};
   if (argc > 3) {
      return 2;
   }
   psk_mode_t mode = PSK_MODE_BPSK31;
   if (argc > 1) {
      unsigned i = 0;
      while (i < 6 && strcmp(argv[1], modes[i])) {
         i++;
      }
      if (i == 6) {
         return 2;
      }
      mode = (psk_mode_t)i;
   }
   float center = 1500.f;
   if (argc > 2) {
      char *end = NULL;
      errno = 0;
      center = strtof(argv[2], &end);
      if (errno || end == argv[2] || *end || !isfinite(center) || center < 100.f || center > 3500.f) {
         return 2;
      }
   }
   psk_rx_t *rx = psk_rx_create(8000, center, mode);
   tx_state_t state = {.mode = mode, .center = center};
   state.tx = psk_tx_create(8000, center, mode);
   if (!rx || !state.tx) {
      psk_rx_destroy(rx);
      psk_tx_destroy(state.tx);
      return 1;
   }
   setvbuf(stdout, NULL, _IONBF, 0);
   psk_rx_set_char_callback(rx, receive_char, NULL);
   pthread_t thread;
   if (pthread_create(&thread, NULL, rx_worker, rx)) {
      psk_rx_destroy(rx);
      psk_tx_destroy(state.tx);
      return 1;
   }
   pthread_detach(thread);
   int result = run(&state);
   psk_tx_destroy(state.tx);
   /* Process exit terminates detached RX thread; do not free rx here. */
   return result ? 1 : 0;
}
