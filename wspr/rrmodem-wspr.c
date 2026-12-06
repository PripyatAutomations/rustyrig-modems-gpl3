// SPDX-License-Identifier: GPL-3.0-or-later
/* WSPR RX-only worker: FD4 16 kHz mono S16LE, FD1 wspr.decode JSON.
 * No PTT or FD5. An isolated subprocess runs the GPLv3 wsprd decoder.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define RX_FD 4
#define RX_HZ 16000
#define WAV_HZ 12000
#define SLOT_SEC 120
#define SAMPLES (RX_HZ * SLOT_SEC)
#define TAPS 33
static int64_t offset_ms;
static char cmd[80];
static size_t cmd_len;
static volatile sig_atomic_t interrupted;
static void stop_signal(int sig) {
   (void)sig;
   interrupted = 1;
}
static void command_line(const char *line) {
   if (strncmp(line, "OFFSET_MS ", 10)) {
      return;
   }
   char *end = NULL;
   errno = 0;
   long value = strtol(line + 10, &end, 10);
   if (errno || end == line + 10 || *end || value < -30000 || value > 30000) {
      fprintf(stderr, "WSPR: invalid OFFSET_MS (expected -30000..30000)\n");
      return;
   }
   offset_ms = value;
}
static void command_bytes(const char *buf, size_t size) {
   for (size_t i = 0; i < size; i++) {
      if (buf[i] == '\n' || buf[i] == '\r') {
         cmd[cmd_len] = 0;
         command_line(cmd);
         cmd_len = 0;
      } else if (cmd_len < sizeof(cmd) - 1) {
         cmd[cmd_len++] = buf[i];
      } else {
         cmd_len = 0;
      }
   }
}
static void le16(FILE *f, unsigned x) {
   fputc(x & 255, f);
   fputc((x >> 8) & 255, f);
}
static void le32(FILE *f, unsigned x) {
   le16(f, x & 65535);
   le16(f, x >> 16);
}

/* Polyphase windowed-sinc 16->12 kHz lowpass, no huge DSP library needed.
 * Runs only in a child after the two-minute receive buffer is completed.
 */
static int write_wav(const char *path, const int16_t *data, size_t count) {
   FILE *f = fopen(path, "wb");
   if (!f) {
      return -1;
   }
   uint32_t n = (uint32_t)((count * (uint64_t)WAV_HZ) / RX_HZ);
   fwrite("RIFF", 1, 4, f);
   le32(f, 36 + 2 * n);
   fwrite("WAVEfmt ", 1, 8, f);
   le32(f, 16);
   le16(f, 1);
   le16(f, 1);
   le32(f, WAV_HZ);
   le32(f, 2 * WAV_HZ);
   le16(f, 2);
   le16(f, 16);
   fwrite("data", 1, 4, f);
   le32(f, 2 * n);
   double coeff[3][TAPS];
   for (int phase = 0; phase < 3; phase++) {
      for (int k = -TAPS / 2; k <= TAPS / 2; k++) {
         double x = phase / 3.0 - k, t = 0.7 * x;
         double sinc = fabs(t) < 1e-10 ? 1 : sin(M_PI * t) / (M_PI * t);
         double window = 0.5 + 0.5 * cos(M_PI * x / (TAPS / 2 + 1));
         coeff[phase][k + TAPS / 2] = 0.7 * sinc * window;
      }
   }
   for (uint32_t j = 0; j < n; j++) {
      uint64_t position = (uint64_t)j * 4;
      int base = (int)(position / 3), phase = (int)(position % 3);
      double value = 0, weight = 0;
      for (int k = -TAPS / 2; k <= TAPS / 2; k++) {
         int i = base + k;
         if (i < 0 || (size_t)i >= count) {
            continue;
         }
         double w = coeff[phase][k + TAPS / 2];
         value += data[i] * w;
         weight += w;
      }
      long result = lrint(weight ? value / weight : 0);
      if (result > 32767) {
         result = 32767;
      }
      if (result < -32768) {
         result = -32768;
      }
      le16(f, (uint16_t)(int16_t)result);
   }
   int result = ferror(f) ? -1 : 0;
   if (fclose(f)) {
      result = -1;
   }
   return result;
}
static void json_quote(const char *value) {
   putchar('"');
   for (const unsigned char *s = (const unsigned char *)value; *s; s++) {
      if (*s == '"' || *s == '\\') {
         putchar('\\');
         putchar(*s);
      } else if (*s < 32) {
         printf("\\u%04x", *s);
      } else {
         putchar(*s);
      }
   }
   putchar('"');
}
static void emit_decode(char *line, long long slot) {
   char hhmm[8] = {0};
   float snr, dt;
   double mhz;
   int drift, end = 0;
   if (sscanf(line, "%7s %f %f %lf %d %n", hhmm, &snr, &dt, &mhz, &drift, &end) != 5 || !end) {
      return;
   }
   if (strlen(hhmm) != 4 || strspn(hhmm, "0123456789") != 4 || !isfinite(snr) || !isfinite(dt) || !isfinite(mhz) || fabs(snr) > 100 || fabs(dt) > 60 ||
       fabs(mhz) > 1) {
      return;
   }
   char *message = line + end;
   while (*message == ' ' || *message == '\t') {
      message++;
   }
   size_t len = strcspn(message, "\r\n");
   while (len && (message[len - 1] == ' ' || message[len - 1] == '\t')) {
      len--;
   }
   if (!len || len > 120) {
      return;
   }
   message[len] = 0;
   printf("{\"type\":\"wspr.decode\",\"slot\":%lld,\"snr\":%.1f,"
          "\"dt\":%.2f,\"audio_hz\":%.2f,\"drift\":%d,\"text\":",
          slot, snr, dt, mhz * 1e6, drift);
   json_quote(message);
   puts("}");
   fflush(stdout);
}
static int run_wsprd(const char *wav, const char *workspace, long long slot) {
   int pipefds[2];
   if (pipe(pipefds)) {
      return -1;
   }
   pid_t pid = fork();
   if (pid < 0) {
      close(pipefds[0]);
      close(pipefds[1]);
      return -1;
   }
   if (pid == 0) {
      close(pipefds[0]);
      if (dup2(pipefds[1], STDOUT_FILENO) < 0) {
         _exit(126);
      }
      close(pipefds[1]);
      int nullfd = open("/dev/null", O_WRONLY);
      if (nullfd >= 0) {
         dup2(nullfd, STDERR_FILENO);
         close(nullfd);
      }
      execlp("wsprd", "wsprd", "-a", workspace, "-f", "0", wav, (char *)NULL);
      _exit(127);
   }
   close(pipefds[1]);
   FILE *stream = fdopen(pipefds[0], "r");
   if (stream) {
      char line[512];
      while (fgets(line, sizeof(line), stream)) {
         emit_decode(line, slot);
      }
      fclose(stream);
   } else {
      close(pipefds[0]);
   }
   int status = 0;
   pid_t done;
   do {
      done = waitpid(pid, &status, 0);
   } while (done < 0 && errno == EINTR);
   if (done != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      fprintf(stderr, "WSPR: wsprd failed or unavailable, install wsprd (status=%d)\n", status);
      return -1;
   }
   return 0;
}
static void clean_workspace(const char *workspace) {
   static const char *names[] = {"wspr_spots.txt", "ALL_WSPR.TXT", "wspr_timer.out", "hashtable.txt"};
   for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
      char path[256];
      snprintf(path, sizeof(path), "%s/%s", workspace, names[i]);
      unlink(path);
   }
   rmdir(workspace);
}
static void process_slot(const int16_t *data, size_t count, time_t slot) {
   if (count < RX_HZ * 100) {
      fprintf(stderr, "WSPR: partial UTC slot (%zu samples), skipping\n", count);
      return;
   }
   char workspace[] = "/tmp/rrwspr-XXXXXX";
   if (!mkdtemp(workspace)) {
      perror("WSPR mkdtemp");
      return;
   }
   struct tm utc;
   if (!gmtime_r(&slot, &utc)) {
      clean_workspace(workspace);
      return;
   }
   char filename[32], wav[256];
   strftime(filename, sizeof(filename), "%y%m%d_%H%M.wav", &utc);
   snprintf(wav, sizeof(wav), "%s/%s", workspace, filename);
   if (write_wav(wav, data, count)) {
      perror("WSPR WAV");
   } else {
      (void)run_wsprd(wav, workspace, (long long)slot);
   }
   unlink(wav);
   clean_workspace(workspace);
}
static void launch_slot(const int16_t *data, size_t count, time_t slot, pid_t *pid) {
   if (*pid > 0) {
      int status = 0;
      pid_t finished = waitpid(*pid, &status, WNOHANG);
      if (finished == 0) {
         fprintf(stderr, "WSPR: previous decode still busy; skipping this slot\n");
         return;
      }
      *pid = -1;
   }
   pid_t child = fork();
   if (child < 0) {
      perror("WSPR fork");
      return;
   }
   if (child == 0) {
      process_slot(data, count, slot);
      _exit(0);
   }
   *pid = child;
}
static int offline_wav(const char *wav) {
   char workspace[] = "/tmp/rrwspr-XXXXXX";
   if (!mkdtemp(workspace)) {
      return 1;
   }
   int result = run_wsprd(wav, workspace, 0);
   clean_workspace(workspace);
   return result ? 1 : 0;
}
int main(int argc, char **argv) {
   if (argc == 3 && !strcmp(argv[1], "--wav")) {
      return offline_wav(argv[2]);
   }
   if (argc != 1) {
      fprintf(stderr, "Usage: rrmodem-wspr [--wav 12k-mono.wav]\n");
      return 2;
   }
   signal(SIGTERM, stop_signal);
   signal(SIGINT, stop_signal);
   const char *env = getenv("RR_DIGIMODE_OFFSET_MS");
   if (env && *env) {
      char init[80];
      snprintf(init, sizeof(init), "OFFSET_MS %s", env);
      command_line(init);
   }
   int16_t *samples = calloc(SAMPLES, sizeof(*samples));
   if (!samples) {
      return 1;
   }
   size_t used = 0;
   int pending = -1;
   time_t slot = -1;
   pid_t worker = -1;
   struct pollfd fds[2] = {{.fd = RX_FD, .events = POLLIN}, {.fd = STDIN_FILENO, .events = POLLIN}};
   while (!interrupted) {
      int ready = poll(fds, 2, 250);
      if (ready < 0) {
         if (errno == EINTR) {
            continue;
         }
         break;
      }
      if (worker > 0) {
         int status = 0;
         pid_t done = waitpid(worker, &status, WNOHANG);
         if (done == worker || done < 0) {
            worker = -1;
         }
      }
      if (!ready) {
         continue;
      }
      if (fds[1].revents & POLLIN) {
         char input[128];
         ssize_t read_bytes = read(STDIN_FILENO, input, sizeof(input));
         if (read_bytes > 0) {
            command_bytes(input, (size_t)read_bytes);
         }
      }
      if (fds[0].revents & (POLLHUP | POLLERR | POLLNVAL)) {
         break;
      }
      if (!(fds[0].revents & POLLIN)) {
         continue;
      }
      unsigned char bytes[4096];
      ssize_t n = read(RX_FD, bytes, sizeof(bytes));
      if (n <= 0) {
         break;
      }
      struct timespec now;
      clock_gettime(CLOCK_REALTIME, &now);
      int64_t corrected = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 + offset_ms;
      int64_t period = SLOT_SEC * 1000LL;
      int64_t buckets = corrected / period;
      if (corrected < 0 && corrected % period) {
         --buckets;
      }
      time_t bucket = (time_t)(buckets * SLOT_SEC);
      if (bucket != slot) {
         if (slot >= 0 && used) {
            launch_slot(samples, used, slot, &worker);
         }
         slot = bucket;
         used = 0;
         pending = -1;
      }
      for (ssize_t i = 0; i < n; i++) {
         if (pending < 0) {
            pending = bytes[i];
            continue;
         }
         if (used < SAMPLES) {
            samples[used++] = (int16_t)(pending | (bytes[i] << 8));
         }
         pending = -1;
      }
   }
   if (worker > 0) {
      kill(worker, SIGTERM);
      waitpid(worker, NULL, 0);
   }
   free(samples);
   return 0;
}
