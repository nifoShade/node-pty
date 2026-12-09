/**
 * Android-specific PTY implementation
 * 
 * This file provides Android-compatible PTY operations using:
 * - openpty() / forkpty() (API 24+)
 * - /dev/ptmx fallback for older APIs
 * - Proper signal handling for Android's seccomp restrictions
 */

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

  pid_t child_pid = fork();
  if (child_pid == -1) {
    close(*master);
    close(slave);
    return -1;
  }

  if (child_pid == 0) {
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
  return child_pid;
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

/**
 * Android-specific process name lookup
 * Uses /proc/<pid>/cmdline instead of sysctl
 */
static char *
pty_getproc_android(int fd) {
  pid_t pgrp;
  if ((pgrp = tcgetpgrp(fd)) == -1) {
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
    buf[len++] = ch;
  }

  fclose(f);

  if (buf) {
    buf[len] = '\0';
  }

  return buf;
}

/**
 * Android-specific posix_spawn implementation
 * Uses custom openpty and avoids POSIX_SPAWN constants not available on Android
 */
static void
pty_posix_spawn_android(char** argv, char** env,
                        const struct termios *termp,
                        const struct winsize *winp,
                        int* master,
                        pid_t* pid,
                        std::string* err) {
  int low_fds[3];
  size_t count = 0;
  int res = 0;
  int slave = -1;
  char slave_pty_name[128];

  for (; count < 3; count++) {
    low_fds[count] = posix_openpt(O_RDWR);
    if (low_fds[count] >= STDERR_FILENO)
      break;
  }

  // Android doesn't have POSIX_SPAWN_* constants, use basic flags
  int flags = 0;

  posix_spawn_file_actions_t acts;
  posix_spawn_file_actions_init(&acts);

  posix_spawnattr_t attrs;
  posix_spawnattr_init(&attrs);

  // Android: use our custom openpty
  *master = -1;
  res = pty_openpty_android(master, &slave, slave_pty_name, termp, winp);
  if (res == -1) {
    char buf[256];
    snprintf(buf, sizeof(buf), "pty_openpty_android failed: %s", strerror(errno));
    *err = buf;
    goto done;
  }

  if (termp) {
    res = tcsetattr(slave, TCSANOW, termp);
    if (res == -1) {
      char buf[256];
      snprintf(buf, sizeof(buf), "tcsetattr failed: %s", strerror(errno));
      *err = buf;
      goto done;
    };
  }

  if (winp) {
    res = ioctl(slave, TIOCSWINSZ, winp);
    if (res == -1) {
      char buf[256];
      snprintf(buf, sizeof(buf), "ioctl(TIOCSWINSZ) failed: %s", strerror(errno));
      *err = buf;
      goto done;
    }
  }

  posix_spawn_file_actions_adddup2(&acts, slave, STDIN_FILENO);
  posix_spawn_file_actions_adddup2(&acts, slave, STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&acts, slave, STDERR_FILENO);
  posix_spawn_file_actions_addclose(&acts, slave);
  posix_spawn_file_actions_addclose(&acts, *master);

  // Android: use basic spawn flags
  spawn_err = posix_spawnattr_setflags(&attrs, flags);
  if (spawn_err != 0) {
    char buf[256];
    snprintf(buf, sizeof(buf), "posix_spawnattr_setflags failed: %s", strerror(spawn_err));
    *err = buf;
    goto done;
  }

  // Reset all signal the child to their default behavior
  sigset_t signal_set;
  sigfillset(&signal_set);
  spawn_err = posix_spawnattr_setsigdefault(&attrs, &signal_set);
  if (spawn_err != 0) {
    char buf[256];
    snprintf(buf, sizeof(buf), "posix_spawnattr_setsigdefault failed: %s", strerror(spawn_err));
    *err = buf;
    goto done;
  }

  // Reset the signal mask for all signals
  sigemptyset(&signal_set);
  spawn_err = posix_spawnattr_setsigmask(&attrs, &signal_set);
  if (spawn_err != 0) {
    char buf[256];
    snprintf(buf, sizeof(buf), "posix_spawnattr_setsigmask failed: %s", strerror(spawn_err));
    *err = buf;
    goto done;
  }

  do
    spawn_err = posix_spawn(pid, argv[0], &acts, &attrs, argv, env);
  while (spawn_err == EINTR);
  if (spawn_err != 0) {
    char buf[256];
    snprintf(buf, sizeof(buf), "posix_spawn failed: %s", strerror(spawn_err));
    *err = buf;
  }
done:
  posix_spawn_file_actions_destroy(&acts);
  posix_spawnattr_destroy(&attrs);
  if (slave != -1) {
    close(slave);
  }

  for (size_t i = 0; i <= count; i++) {
    close(low_fds[i]);
  }
}

