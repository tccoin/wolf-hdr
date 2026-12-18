#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <linux/hidraw.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

/* Game-launch-scoped read filter. Never change HID writes,
 * report lengths, device presence, or Steam's own view of the controller. */
static pthread_once_t reader_once = PTHREAD_ONCE_INIT, monitor_once = PTHREAD_ONCE_INIT;
static ssize_t (*original_read)(int, void *, size_t);
static atomic_int overlay_active;
static atomic_uint epoch;
static _Thread_local unsigned last_epoch;
static _Thread_local int wait_release;
static void resolve_read(void) {
  original_read = dlsym(RTLD_NEXT, "read");
}
static void *monitor(void *unused) {
  (void)unused;
  Display *d = XOpenDisplay(NULL);
  if (!d) {
    fprintf(stderr, "[wolf-hid-gate] no X display; input remains enabled\n");
    return NULL;
  }
  Atom focus = XInternAtom(d, "GAMESCOPE_FOCUSED_APP", True);
  if (focus == None) {
    XCloseDisplay(d);
    return NULL;
  }
  Window root = DefaultRootWindow(d);
  for (;;) {
    Atom type = None;
    int format = 0;
    unsigned long count = 0, remaining = 0;
    unsigned char *data = NULL;
    int active = 0;
    if (XGetWindowProperty(d, root, focus, 0, 1, False, XA_CARDINAL, &type, &format, &count, &remaining, &data) ==
            Success &&
        type == XA_CARDINAL && format == 32 && count == 1 && data)
      active = (*(unsigned long *)data == 769);
    if (data)
      XFree(data);
    if (active != atomic_load(&overlay_active)) {
      atomic_store(&overlay_active, active);
      atomic_fetch_add(&epoch, 1);
      fprintf(stderr,
              "[wolf-hid-gate] Steam focus=%d, game input %s\n",
              active,
              active ? "neutralized" : "waiting for button release");
    }
    usleep(10000);
  }
  return NULL;
}
static void start_monitor(void) {
  pthread_t thread;
  if (!pthread_create(&thread, NULL, monitor, NULL))
    pthread_detach(thread);
}
static int neutral_controls(const uint8_t *b) {
  if ((b[8] & 15) != 8 || (b[8] & 240) || b[9] || (b[10] & 7) || b[5] > 8 || b[6] > 8)
    return 0;
  for (int i = 1; i <= 4; i++)
    if (b[i] < 112 || b[i] > 144)
      return 0;
  return 1;
}
static void neutralize(uint8_t *b) {
  memset(b + 1, 128, 4);
  b[5] = b[6] = 0;
  b[8] = 8;
  b[9] = 0;
  b[10] &= ~7;
  memset(b + 16, 0, 6); /* DS5 gyro; preserve timestamp, accelerometer and battery. */
  b[33] |= 128;
  b[37] |= 128; /* No active touch contacts. */
}
ssize_t read(int fd, void *buffer, size_t length) {
  pthread_once(&reader_once, resolve_read);
  if (!original_read) {
    errno = ENOSYS;
    return -1;
  }
  ssize_t n = original_read(fd, buffer, length);
  if (n != 64 || !getenv("WOLF_NATIVE_HID_OVERLAY_GATE") || *(uint8_t *)buffer != 1)
    return n;
  struct stat st;
  struct hidraw_devinfo info;
  if (fstat(fd, &st) || !S_ISCHR(st.st_mode) || ioctl(fd, HIDIOCGRAWINFO, &info) || info.vendor != 0x054c ||
      info.product != 0x0ce6)
    return n;
  pthread_once(&monitor_once, start_monitor);
  unsigned current = atomic_load(&epoch);
  if (current != last_epoch) {
    last_epoch = current;
    wait_release = 1;
  }
  uint8_t *b = buffer;
  if (atomic_load(&overlay_active))
    wait_release = 1;
  else if (wait_release && neutral_controls(b))
    wait_release = 0;
  if (wait_release)
    neutralize(b);
  return n;
}
