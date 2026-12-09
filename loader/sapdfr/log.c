/* log.c -- SAPDFR: debug log at ux0:data/gtasa/sapdfr_log.txt
 *
 * Small and thread safe. The file is started fresh each time the game boots
 * and stops growing after ~64 KB so it can never fill the memory card.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>

#include "../config.h"
#include "log.h"

#define LOG_PATH DATA_PATH "/sapdfr_log.txt"
#define LOG_MAX_BYTES (64 * 1024)

static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static int log_started = 0;
static int log_bytes = 0;

void sapdfr_log(const char *fmt, ...) {
  char line[256];
  unsigned int ms = (unsigned int)(sceKernelGetProcessTimeWide() / 1000);
  int len = snprintf(line, sizeof(line), "[%7u.%03u] ", ms / 1000, ms % 1000);
  va_list args;
  va_start(args, fmt);
  len += vsnprintf(line + len, sizeof(line) - len - 1, fmt, args);
  va_end(args);
  if (len > (int)sizeof(line) - 2)
    len = sizeof(line) - 2;
  line[len++] = '\n';

  pthread_mutex_lock(&log_mutex);
  if (log_bytes + len <= LOG_MAX_BYTES) {
    int flags = SCE_O_WRONLY | SCE_O_CREAT | (log_started ? SCE_O_APPEND : SCE_O_TRUNC);
    SceUID fd = sceIoOpen(LOG_PATH, flags, 0777);
    if (fd >= 0) {
      sceIoWrite(fd, line, len);
      sceIoClose(fd);
      log_started = 1;
      log_bytes += len;
    }
  }
  pthread_mutex_unlock(&log_mutex);
}
