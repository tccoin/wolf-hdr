#define _GNU_SOURCE
/* Steam's parent GL compositor needs ARGB child pixmaps on NVIDIA XWayland.
 * Native NV-GLX lacks texture-from-pixmap here; Zink renders on the GPU but
 * its pixmap import loses alpha. Bridge only these pixmaps using MIT-SHM FD
 * transport plus BGRA texture uploads. No global dlsym interception: Steam
 * resolves GLX through SDL_GL_GetProcAddress. Chromium --type children keep
 * their native vendor. This library is preloaded ONLY into steamwebhelper. */
#include <dlfcn.h>
#include <fcntl.h>
#include <GL/gl.h>
#include <GL/glx.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib-xcb.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <xcb/shm.h>
struct image_cache {
  Display *d;
  xcb_shm_seg_t segment;
  unsigned char *data;
  size_t capacity;
};
static _Thread_local struct image_cache image_cache;
static unsigned char *shared_image(Display *d, Pixmap x, unsigned w, unsigned h, unsigned depth) {
  if (depth != 32 || !w || !h || w > UINT16_MAX || h > UINT16_MAX || (size_t)w * h > UINT32_MAX / 4)
    return NULL;
  xcb_connection_t *c = XGetXCBConnection(d);
  if (!c)
    return NULL;
  size_t bytes = (size_t)w * h * 4;
  if (!image_cache.data || image_cache.capacity < bytes || image_cache.d != d) {
    if (image_cache.data) {
      xcb_shm_detach(XGetXCBConnection(image_cache.d), image_cache.segment);
      munmap(image_cache.data, image_cache.capacity);
      image_cache = (struct image_cache){0};
    }
    xcb_shm_query_version_reply_t *version = xcb_shm_query_version_reply(c, xcb_shm_query_version(c), NULL);
    int supported = version && (version->major_version > 1 || version->minor_version >= 2);
    free(version);
    if (!supported)
      return NULL;
    xcb_shm_seg_t segment = xcb_generate_id(c);
    xcb_generic_error_t *error = NULL;
    xcb_shm_create_segment_reply_t *reply =
        xcb_shm_create_segment_reply(c, xcb_shm_create_segment(c, segment, bytes, 0), &error);
    if (error) {
      free(error);
      free(reply);
      return NULL;
    }
    if (!reply || reply->nfd != 1) {
      free(reply);
      return NULL;
    }
    int fd = xcb_shm_create_segment_reply_fds(c, reply)[0];
    void *mapping = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    free(reply);
    if (mapping == MAP_FAILED) {
      xcb_shm_detach(c, segment);
      return NULL;
    }
    image_cache = (struct image_cache){d, segment, mapping, bytes};
  }
  XFlush(d);
  xcb_generic_error_t *error = NULL;
  xcb_shm_get_image_reply_t *reply = xcb_shm_get_image_reply(
      c,
      xcb_shm_get_image(c, x, 0, 0, w, h, UINT32_MAX, XCB_IMAGE_FORMAT_Z_PIXMAP, image_cache.segment, 0),
      &error);
  int valid = reply && !error && reply->depth == 32 && reply->size == bytes;
  free(error);
  free(reply);
  return valid ? image_cache.data : NULL;
}
static int enabled = 1;
__attribute__((constructor)) static void scope_to_ui_compositor(void) {
  char args[8192];
  int fd = open("/proc/self/cmdline", O_RDONLY);
  ssize_t size = fd < 0 ? -1 : read(fd, args, sizeof(args));
  if (fd >= 0)
    close(fd);
  for (ssize_t i = 0; i < size; i++)
    if ((i == 0 || args[i - 1] == 0) && i + 7 < size && !memcmp(args + i, "--type=", 7)) {
      enabled = 0;
      unsetenv("__GLX_VENDOR_LIBRARY_NAME");
      unsetenv("GALLIUM_DRIVER");
      unsetenv("MESA_LOADER_DRIVER_OVERRIDE");
      unsetenv("LIBGL_ALWAYS_SOFTWARE");
      unsetenv("LIBGL_KOPPER_DISABLE");
      break;
    }
}
struct entry {
  Display *d;
  GLXPixmap gl;
  Pixmap x;
  struct entry *next;
};
static struct entry *entries;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
GLXPixmap glXCreateGLXPixmap(Display *d, XVisualInfo *visual, Pixmap x) {
  if (!enabled) {
    GLXPixmap (*real)(Display *, XVisualInfo *, Pixmap) = dlsym(RTLD_NEXT, "glXCreateGLXPixmap");
    return real(d, visual, x);
  }
  GLXPixmap gl = XAllocID(d);
  struct entry *e = calloc(1, sizeof(*e));
  if (!e)
    return 0;
  *e = (struct entry){d, gl, x, NULL};
  pthread_mutex_lock(&lock);
  e->next = entries;
  entries = e;
  pthread_mutex_unlock(&lock);
  return gl;
}
struct config {
  GLXFBConfig real;
  Display *d;
  VisualID visual;
};
static struct config pixmap_configs[512];
static unsigned pixmap_config_count;
static struct config *config_for(GLXFBConfig cfg) {
  for (unsigned i = 0; i < pixmap_config_count; i++)
    if (cfg == (GLXFBConfig)&pixmap_configs[i])
      return &pixmap_configs[i];
  return NULL;
}
GLXContext glXCreateNewContext(Display *d, GLXFBConfig cfg, int type, GLXContext share, Bool direct) {
  GLXContext (*real)(Display *, GLXFBConfig, int, GLXContext, Bool) = dlsym(RTLD_NEXT, "glXCreateNewContext");
  struct config *p = config_for(cfg);
  return real(d, p ? p->real : cfg, type, share, direct);
}
GLXPbuffer glXCreatePbuffer(Display *d, GLXFBConfig cfg, const int *a) {
  GLXPbuffer (*real)(Display *, GLXFBConfig, const int *) = dlsym(RTLD_NEXT, "glXCreatePbuffer");
  struct config *p = config_for(cfg);
  return real(d, p ? p->real : cfg, a);
}
XVisualInfo *glXGetVisualFromFBConfig(Display *d, GLXFBConfig cfg) {
  struct config *p = config_for(cfg);
  if (p) {
    XVisualInfo q = {.visualid = p->visual};
    int n;
    return XGetVisualInfo(d, VisualIDMask, &q, &n);
  }
  XVisualInfo *(*real)(Display *, GLXFBConfig) = dlsym(RTLD_NEXT, "glXGetVisualFromFBConfig");
  return real(d, cfg);
}
GLXFBConfig *glXChooseFBConfig(Display *d, int screen, const int *a, int *n) {
  GLXFBConfig *(*real)(Display *, int, const int *, int *) = dlsym(RTLD_NEXT, "glXChooseFBConfig");
  GLXFBConfig *r = real(d, screen, a, n);
  int texture = 0;
  if (a)
    for (const int *p = a; *p; p += 2)
      if (p[0] == GLX_BIND_TO_TEXTURE_RGBA_EXT && p[1] == True)
        texture = 1;
  if (enabled && texture && r && *n) {
    int (*attr)(Display *, GLXFBConfig, int, int *) = dlsym(RTLD_NEXT, "glXGetFBConfigAttrib");
    for (int i = 0; i < *n; i++) {
      int alpha = 0;
      attr(d, r[i], GLX_ALPHA_SIZE, &alpha);
      if (alpha >= 8) {
        XVisualInfo query = {.screen = screen, .depth = 32, .class = TrueColor};
        int count = 0;
        XVisualInfo *visuals = XGetVisualInfo(d, VisualScreenMask | VisualDepthMask | VisualClassMask, &query, &count);
        if (visuals && count > 0 && count <= 512) {
          GLXFBConfig *replacement = calloc(count, sizeof(*r));
          if (!replacement) {
            XFree(visuals);
            return r;
          }
          GLXFBConfig actual = r[i];
          XFree(r);
          r = replacement;
          pixmap_config_count = count;
          for (int j = 0; j < count; j++) {
            pixmap_configs[j] = (struct config){actual, d, visuals[j].visualid};
            r[j] = (GLXFBConfig)&pixmap_configs[j];
          }
          *n = count;
        }
        if (visuals)
          XFree(visuals);
        break;
      }
    }
  }
  return r;
}
int glXGetFBConfigAttrib(Display *d, GLXFBConfig cfg, int a, int *value) {
  int (*real)(Display *, GLXFBConfig, int, int *) = dlsym(RTLD_NEXT, "glXGetFBConfigAttrib");
  struct config *proxy = config_for(cfg);
  if (proxy) {
    if (a == GLX_VISUAL_ID) {
      *value = proxy->visual;
      return 0;
    }
    cfg = proxy->real;
  }
  int r = real(d, cfg, a, value);
  if (enabled && !r && a == GLX_Y_INVERTED_EXT)
    *value = True;
  return r;
}
GLXPixmap glXCreatePixmap(Display *d, GLXFBConfig cfg, Pixmap x, const int *a) {
  GLXPixmap (*real)(Display *, GLXFBConfig, Pixmap, const int *) = dlsym(RTLD_NEXT, "glXCreatePixmap");
  if (!enabled)
    return real(d, cfg, x, a);
  int texture = config_for(cfg) != NULL;
  if (!texture)
    return real(d, cfg, x, a);
  /* Texture-only GLX pixmaps never serve as context drawables. Keep our
     handle local instead of asking NVIDIA's unavailable NV-GLX backend. */
  GLXPixmap gl = XAllocID(d);
  struct entry *e = calloc(1, sizeof(*e));
  if (e && gl) {
    *e = (struct entry){d, gl, x, NULL};
    pthread_mutex_lock(&lock);
    e->next = entries;
    entries = e;
    pthread_mutex_unlock(&lock);
  } else {
    free(e);
    return 0;
  }
  return gl;
}
void glXDestroyPixmap(Display *d, GLXPixmap gl) {
  int owned = 0;
  pthread_mutex_lock(&lock);
  struct entry **p = &entries;
  while (*p) {
    if ((*p)->d == d && (*p)->gl == gl) {
      struct entry *e = *p;
      *p = e->next;
      free(e);
      owned = 1;
      break;
    }
    p = &(*p)->next;
  }
  pthread_mutex_unlock(&lock);
  if (!owned) {
    void (*real)(Display *, GLXPixmap) = dlsym(RTLD_NEXT, "glXDestroyPixmap");
    real(d, gl);
  }
}
void glXDestroyGLXPixmap(Display *d, GLXPixmap gl) {
  glXDestroyPixmap(d, gl);
}
const char *glXQueryExtensionsString(Display *d, int screen) {
  const char *(*real)(Display *, int) = dlsym(RTLD_NEXT, "glXQueryExtensionsString");
  const char *ext = real(d, screen);
  return ext;
}
static Pixmap source(Display *d, GLXDrawable gl) {
  Pixmap x = 0;
  pthread_mutex_lock(&lock);
  for (struct entry *e = entries; e; e = e->next)
    if (e->d == d && e->gl == gl) {
      x = e->x;
      break;
    }
  pthread_mutex_unlock(&lock);
  return x;
}
void glXQueryDrawable(Display *d, GLXDrawable gl, int attr, unsigned *value) {
  Pixmap x = source(d, gl);
  if (x) {
    Window root;
    int px, py;
    unsigned w = 0, h = 0, border, depth;
    XGetGeometry(d, x, &root, &px, &py, &w, &h, &border, &depth);
    *value = attr == GLX_WIDTH                ? w
             : attr == GLX_HEIGHT             ? h
             : attr == GLX_Y_INVERTED_EXT     ? True
             : attr == GLX_TEXTURE_TARGET_EXT ? GLX_TEXTURE_2D_EXT
             : attr == GLX_TEXTURE_FORMAT_EXT ? GLX_TEXTURE_FORMAT_RGBA_EXT
                                              : 0;
    return;
  }
  void (*real)(Display *, GLXDrawable, int, unsigned *) = dlsym(RTLD_NEXT, "glXQueryDrawable");
  real(d, gl, attr, value);
}
void glXBindTexImageEXT(Display *d, GLXDrawable gl, int buffer, const int *a) {
  Pixmap x = source(d, gl);
  if (!x) {
    void (*real)(Display *, GLXDrawable, int, const int *) = dlsym(RTLD_NEXT, "glXBindTexImageEXT");
    real(d, gl, buffer, a);
    return;
  }
  Window root;
  int px, py;
  unsigned w, h, border, depth;
  if (!XGetGeometry(d, x, &root, &px, &py, &w, &h, &border, &depth))
    return;
  struct timespec before, read_done, upload_done;
  clock_gettime(CLOCK_MONOTONIC, &before);
  unsigned char *pixels = shared_image(d, x, w, h, depth);
  XImage *im = NULL;
  if (!pixels) {
    im = XGetImage(d, x, 0, 0, w, h, AllPlanes, ZPixmap);
    if (!im)
      return;
    pixels = (unsigned char *)im->data;
  }
  clock_gettime(CLOCK_MONOTONIC, &read_done);
  if (im && (im->bits_per_pixel != 32 || im->byte_order != LSBFirst ||
             ((im->red_mask || im->green_mask || im->blue_mask) &&
              (im->red_mask != 0xff0000 || im->green_mask != 0xff00 || im->blue_mask != 0xff)))) {
    XDestroyImage(im);
    return;
  }
  GLint alignment, row, skiprows, skippixels, pbo, swap;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
  glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skiprows);
  glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skippixels);
  glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pbo);
  glGetIntegerv(GL_UNPACK_SWAP_BYTES, &swap);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, im ? im->bytes_per_line / 4 : (int)w);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
  glPixelStorei(GL_UNPACK_SWAP_BYTES, GL_FALSE);
  GLint tw = 0, th = 0;
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &tw);
  glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &th);
  if (tw == (int)w && th == (int)h)
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
  else
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
  clock_gettime(CLOCK_MONOTONIC, &upload_done);
  glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, row);
  glPixelStorei(GL_UNPACK_SKIP_ROWS, skiprows);
  glPixelStorei(GL_UNPACK_SKIP_PIXELS, skippixels);
  glPixelStorei(GL_UNPACK_SWAP_BYTES, swap);
  glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
  if (im)
    XDestroyImage(im);
  static unsigned logged;
  if (__sync_fetch_and_add(&logged, 1) < 8)
    fprintf(stderr,
            "[wolf-glx-copy] imported %ux%u depth=%u shm=%d read_us=%ld upload_us=%ld\n",
            w,
            h,
            depth,
            im == NULL,
            (read_done.tv_sec - before.tv_sec) * 1000000 + (read_done.tv_nsec - before.tv_nsec) / 1000,
            (upload_done.tv_sec - read_done.tv_sec) * 1000000 + (upload_done.tv_nsec - read_done.tv_nsec) / 1000);
}
void glXReleaseTexImageEXT(Display *d, GLXDrawable gl, int buffer) {
  if (source(d, gl))
    return;
  void (*real)(Display *, GLXDrawable, int) = dlsym(RTLD_NEXT, "glXReleaseTexImageEXT");
  real(d, gl, buffer);
}
__GLXextFuncPtr glXGetProcAddress(const GLubyte *name) {
  if (!enabled) {
    __GLXextFuncPtr (*real)(const GLubyte *) = dlsym(RTLD_NEXT, "glXGetProcAddress");
    return real(name);
  }
  if (!strcmp((const char *)name, "glXBindTexImageEXT"))
    return (__GLXextFuncPtr)glXBindTexImageEXT;
  if (!strcmp((const char *)name, "glXCreateGLXPixmap"))
    return (__GLXextFuncPtr)glXCreateGLXPixmap;
  if (!strcmp((const char *)name, "glXDestroyGLXPixmap"))
    return (__GLXextFuncPtr)glXDestroyGLXPixmap;
  if (!strcmp((const char *)name, "glXChooseFBConfig"))
    return (__GLXextFuncPtr)glXChooseFBConfig;
  if (!strcmp((const char *)name, "glXGetFBConfigAttrib"))
    return (__GLXextFuncPtr)glXGetFBConfigAttrib;
  if (!strcmp((const char *)name, "glXQueryDrawable"))
    return (__GLXextFuncPtr)glXQueryDrawable;
  if (!strcmp((const char *)name, "glXCreateNewContext"))
    return (__GLXextFuncPtr)glXCreateNewContext;
  if (!strcmp((const char *)name, "glXCreatePbuffer"))
    return (__GLXextFuncPtr)glXCreatePbuffer;
  if (!strcmp((const char *)name, "glXGetVisualFromFBConfig"))
    return (__GLXextFuncPtr)glXGetVisualFromFBConfig;
  if (!strcmp((const char *)name, "glXReleaseTexImageEXT"))
    return (__GLXextFuncPtr)glXReleaseTexImageEXT;
  if (!strcmp((const char *)name, "glXCreatePixmap"))
    return (__GLXextFuncPtr)glXCreatePixmap;
  if (!strcmp((const char *)name, "glXDestroyPixmap"))
    return (__GLXextFuncPtr)glXDestroyPixmap;
  if (!strcmp((const char *)name, "glXQueryExtensionsString"))
    return (__GLXextFuncPtr)glXQueryExtensionsString;
  __GLXextFuncPtr (*real)(const GLubyte *) = dlsym(RTLD_NEXT, "glXGetProcAddress");
  return real(name);
}
__GLXextFuncPtr glXGetProcAddressARB(const GLubyte *name) {
  return glXGetProcAddress(name);
}
/* Steam's compositor obtains GLX functions through SDL. Intercept that narrow
   API, not dlsym: RTLD_NEXT is relative to its caller and cannot be forwarded
   safely by a generic dlsym wrapper. */
__GLXextFuncPtr SDL_GL_GetProcAddress(const char *name) {
  if (enabled && !strncmp(name, "glX", 3))
    return glXGetProcAddress((const GLubyte *)name);
  __GLXextFuncPtr (*real)(const char *) = dlsym(RTLD_NEXT, "SDL_GL_GetProcAddress");
  return real ? real(name) : NULL;
}
