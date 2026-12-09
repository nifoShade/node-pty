/**
 * Android-specific PTY implementation
 *
 * Included from src/unix/pty.cc when __ANDROID__ is defined.
 * Only the pieces pty.cc actually calls live here:
 *   - pty_openpty_android()
 *   - pty_waitpid_android()
 *   - pty_getproc_android()
 *
 * pty_posix_spawn()/forkpty handling stays in pty.cc so there is exactly one
 * copy of the spawn logic per platform.
 */

#include <pty.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <termios.h>
#include <string.h>
#include <errno.h>
#include <android/api-level.h>

#if __ANDROID_API__ >= 24
// Android 7.0+ has openpty/forkpty in bionic
#define HAVE_OPENPTY 1
#else
// Older Android needs a /dev/ptmx fallback
#define HAVE_OPENPTY 0
#endif

/**
 * Android PTY allocation: native openpty() on API 24+, /dev/ptmx otherwise.
 */
static int
pty_openpty_android(int *master, int *slave, char *name,
                    const struct termios *termp,
                    const struct winsize *winp) {
#if HAVE_OPENPTY
  // bionic ships openpty(); it reports the slave name via `name`.
  int ret = openpty(master, slave, name, termp, winp);
  if (ret == 0) return 0;
  // Fall through to manual allocation on failure.
#endif

  *master = open("/dev/ptmx", O_RDWR | O_NOCTTY);
  if (*master == -1) return -1;

  if (grantpt(*master) == -1) {
    close(*master);
    return -1;
  }

  if (unlockpt(*master) == -1) {
    close(*master);
    return -1;
  }

  const char *pts_name = ptsname(*master);
  if (!pts_name) {
    close(*master);
    return -1;
  }

  if (name) {
    strncpy(name, pts_name, 128);
    name[127] = '\0';
  }

  *slave = open(pts_name, O_RDWR | O_NOCTTY);
  if (*slave == -1) {
    close(*master);
    return -1;
  }

  if (termp && tcsetattr(*slave, TCSANOW, termp) == -1) {
    close(*master);
    close(*slave);
    return -1;
  }

  if (winp && ioctl(*slave, TIOCSWINSZ, winp) == -1) {
    close(*master);
    close(*slave);
    return -1;
  }

  return 0;
}

/**
 * Signal-safe waitpid (Android's waitpid can be interrupted by seccomp retries).
 */
static int
pty_waitpid_android(pid_t pid, int *stat_loc) {
  int ret;
  do {
    errno = 0;
    ret = waitpid(pid, stat_loc, 0);
  } while (ret == -1 && errno == EINTR);
  return ret;
}

/**
 * Foreground process name via /proc/<pgid>/cmdline (no sysctl on Android).
 */
static char *
pty_getproc_android(int fd) {
  pid_t pgrp = tcgetpgrp(fd);
  if (pgrp == -1) {
    return NULL;
  }

  char path[256];
  snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pgrp);

  FILE *f = fopen(path, "r");
  if (!f) return NULL;

  char *buf = NULL;
  size_t len = 0;
  int ch;
  while ((ch = fgetc(f)) != EOF) {
    if (ch == '\0') break;
    char *new_buf = (char *)realloc(buf, len + 2);
    if (!new_buf) {
      free(buf);
      fclose(f);
      return NULL;
    }
    buf = new_buf;
    buf[len++] = (char)ch;
  }

  fclose(f);

  if (!buf) return NULL;

  buf[len] = '\0';
  return buf;
}
