#define _GNU_SOURCE
/* Steam embeds HTML popup windows as ARGB children. Redirect those children
 * before naming their pixmaps, preserving their alpha rather than importing
 * pixels already composited against the opaque parent. Never redirect root
 * children owned by Gamescope. Resolve the real function by library handle,
 * avoiding RTLD_NEXT recursion when another preload is present. */
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/Xlib.h>
static pthread_mutex_t probe_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t resolver_once = PTHREAD_ONCE_INIT;
static Pixmap (*real_name)(Display *, Window);
static void resolve_name(void) {
  void *library = dlopen("libXcomposite.so.1", RTLD_LAZY | RTLD_LOCAL);
  if (library)
    real_name = dlsym(library, "XCompositeNameWindowPixmap");
}
static Display *probing;
static int (*previous_handler)(Display *, XErrorEvent *);
static int scoped_error(Display *d, XErrorEvent *e) {
  if (d == probing)
    return 0;
  return previous_handler ? previous_handler(d, e) : 0;
}
Pixmap XCompositeNameWindowPixmap(Display *d, Window w) {
  pthread_once(&resolver_once, resolve_name);
  if (!real_name || real_name == XCompositeNameWindowPixmap)
    return 0;
  XWindowAttributes a;
  if (!XGetWindowAttributes(d, w, &a))
    return 0;
  Window root, parent, *children = NULL;
  unsigned count = 0;
  if (!XQueryTree(d, w, &root, &parent, &children, &count))
    return 0;
  if (children)
    XFree(children);
  if (a.map_state != IsViewable)
    return 0;
  pthread_mutex_lock(&probe_lock);
  XLockDisplay(d);
  XSync(d, False);
  probing = d;
  previous_handler = XSetErrorHandler(scoped_error);
  Pixmap pixmap = real_name(d, w);
  Window pr;
  int px, py;
  unsigned width, height, border, depth;
  int valid = XGetGeometry(d, pixmap, &pr, &px, &py, &width, &height, &border, &depth);
  if (!valid && parent != root) {
    XCompositeRedirectWindow(d, w, CompositeRedirectAutomatic);
    XSync(d, False);
    pixmap = real_name(d, w);
    valid = XGetGeometry(d, pixmap, &pr, &px, &py, &width, &height, &border, &depth);
  }
  XSync(d, False);
  XSetErrorHandler(previous_handler);
  probing = NULL;
  XUnlockDisplay(d);
  pthread_mutex_unlock(&probe_lock);
  return valid ? pixmap : 0;
}
