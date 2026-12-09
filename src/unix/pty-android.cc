/**
 * Android-specific PTY implementation
 * 
 * This file provides Android-compatible PTY operations using:
 * - openpty() / forkpty() (API 24+)
 * - /dev/ptmx fallback for older APIs
 * - Proper signal handling for Android's seccomp restrictions
 */

#include <napi.h>
#include <pty.h>
#include <unistd.h>
#include <fcntl.h>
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
// Older Android needs /dev/ptmx fallback
#define HAVE_OPENPTY 0
#endif

/**
 * Android-specific PTY allocation using /dev/ptmx
 * Fallback for API < 24 or when openpty fails
 */
static int
pty_openpty_android(int *master, int *slave, char *name, const struct termios *termp, const struct winsize *winp) {
#if HAVE_OPENPTY
  // Try native openpty first (API 24+)
  int ret = openpty(master, slave, name, termp, winp);
  if (ret == 0) return 0;
  // Fall through to manual allocation on failure
#endif

  // Manual PTY allocation via /dev/ptmx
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

  // Get PTY name
  char *pts_name = ptsname(*master);
  if (!pts_name) {
    close(*master);
    return -1;
  }

  if (name) {
    strncpy(name, pts_name, 1024);
    name[1023] = '\0';
  }

  // Open slave
  *slave = open(pts_name, O_RDWR | O_NOCTTY);
  if (*slave == -1) {
    close(*master);
    return -1;
  }

  // Apply termios if provided
  if (termp && tcsetattr(*slave, TCSANOW, termp) == -1) {
    close(*master);
    close(*slave);
    return -1;
  }

  // Apply window size if provided
  if (winp && ioctl(*slave, TIOCSWINSZ, winp) == -1) {
    close(*master);
    close(*slave);
    return -1;
  }

  return 0;
}

/**
 * Android-specific forkpty implementation
 */
static pid_t
pty_forkpty_android(int *master, char *name, const struct termios *termp, const struct winsize *winp) {
#if HAVE_OPENPTY
  // Try native forkpty first (API 24+)
  pid_t pid = forkpty(master, name, termp, winp);
  if (pid != -1) return pid;
  // Fall through on failure
#endif

  // Manual implementation using fork + openpty
  int slave;
  if (pty_openpty_android(master, &slave, name, termp, winp) == -1) {
    return -1;
  }

  pid_t pid = fork();
  if (pid == -1) {
    close(*master);
    close(slave);
    return -1;
  }

  if (pid == 0) {
    // Child process
    close(*master);

    // Make slave the controlling terminal
    if (setsid() == -1) {
      _exit(1);
    }

    if (ioctl(slave, TIOCSCTTY, 1) == -1) {
      _exit(1);
    }

    // Duplicate slave to stdio
    dup2(slave, STDIN_FILENO);
    dup2(slave, STDOUT_FILENO);
    dup2(slave, STDERR_FILENO);

    if (slave > STDERR_FILENO) {
      close(slave);
    }

    return 0; // Child continues
  }

  // Parent process
  close(slave);
  return pid;
}

/**
 * Set non-blocking mode (Android-compatible)
 */
static int
pty_nonblock_android(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags == -1) return -1;
  return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

/**
 * Android-specific signal-safe waitpid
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

