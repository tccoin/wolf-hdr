#include <GL/gl.h>
#include <GL/glx.h>
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
static int errors;
static int on_error(Display *d, XErrorEvent *e) {
  char msg[256];
  XGetErrorText(d, e->error_code, msg, sizeof(msg));
  fprintf(stderr, "X error: %s opcode=%d minor=%d\n", msg, e->request_code, e->minor_code);
  errors++;
  return 0;
}
int main(void) {
  Display *d = XOpenDisplay(NULL);
  if (!d)
    return 2;
  XSetErrorHandler(on_error);
  const char *ext = glXQueryExtensionsString(d, DefaultScreen(d));
  printf("TFP=%d\n", ext && strstr(ext, "GLX_EXT_texture_from_pixmap") != NULL);
  int attrs[] = {GLX_DRAWABLE_TYPE,
                 GLX_PIXMAP_BIT | GLX_PBUFFER_BIT,
                 GLX_RENDER_TYPE,
                 GLX_RGBA_BIT,
                 GLX_RED_SIZE,
                 8,
                 GLX_GREEN_SIZE,
                 8,
                 GLX_BLUE_SIZE,
                 8,
                 GLX_ALPHA_SIZE,
                 8,
                 GLX_BIND_TO_TEXTURE_RGBA_EXT,
                 True,
                 None};
  int n = 0;
  GLXFBConfig *configs = glXChooseFBConfig(d, DefaultScreen(d), attrs, &n);
  printf("RGBA pixmap configs=%d\n", n);
  if (!n)
    return 3;
  GLXFBConfig cfg = configs[0];
  Pixmap p = XCreatePixmap(d, DefaultRootWindow(d), 16, 16, 32);
  GC gc = XCreateGC(d, p, 0, NULL);
  XSetForeground(d, gc, 0x80800000);
  XFillRectangle(d, p, gc, 0, 0, 16, 16);
  XSync(d, False);
  XImage *src = XGetImage(d, p, 0, 0, 16, 16, AllPlanes, ZPixmap);
  printf("source pixel=0x%lx\n", XGetPixel(src, 0, 0));
  XDestroyImage(src);
  int pa[] = {GLX_TEXTURE_FORMAT_EXT, GLX_TEXTURE_FORMAT_RGBA_EXT, GLX_TEXTURE_TARGET_EXT, GLX_TEXTURE_2D_EXT, None};
  GLXPixmap gp = glXCreatePixmap(d, cfg, p, pa);
  XSync(d, False);
  if (errors)
    return 4;
  int pbattrs[] = {GLX_PBUFFER_WIDTH, 16, GLX_PBUFFER_HEIGHT, 16, None};
  GLXPbuffer pb = glXCreatePbuffer(d, cfg, pbattrs);
  GLXContext ctx = glXCreateNewContext(d, cfg, GLX_RGBA_TYPE, NULL, True);
  if (!glXMakeContextCurrent(d, pb, pb, ctx))
    return 5;
  void (*bind)(Display *, GLXDrawable, int, const int *) =
      (void *)glXGetProcAddress((const GLubyte *)"glXBindTexImageEXT");
  void (*release)(Display *, GLXDrawable, int) = (void *)glXGetProcAddress((const GLubyte *)"glXReleaseTexImageEXT");
  GLuint tex;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  bind(d, gp, GLX_FRONT_LEFT_EXT, NULL);
  XSync(d, False);
  unsigned char pixels[16 * 16 * 4] = {0};
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  GLenum err = glGetError();
  printf("renderer=%s RGBA=%u,%u,%u,%u GLerror=0x%x Xerrors=%d\n",
         glGetString(GL_RENDERER),
         pixels[0],
         pixels[1],
         pixels[2],
         pixels[3],
         err,
         errors);
  int failed = err || errors || pixels[0] != 128 || pixels[1] != 0 || pixels[2] != 0 || pixels[3] != 128;
  release(d, gp, GLX_FRONT_LEFT_EXT);
  /* Reuse the same GL texture and SHM segment. Transparent pixels must
     replace the prior opaque content rather than leave a stale black layer. */
  XSetForeground(d, gc, 0);
  XFillRectangle(d, p, gc, 0, 0, 16, 16);
  XSync(d, False);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, 32);
  bind(d, gp, GLX_FRONT_LEFT_EXT, NULL);
  glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
  GLint alignment = 0, row_length = 0;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row_length);
  failed |= glGetError() != GL_NO_ERROR || alignment != 8 || row_length != 32;
  for (size_t i = 0; i < sizeof(pixels); i++)
    if (pixels[i])
      failed = 1;
  printf("second import transparent=%s unpack-state-preserved=%s\n",
         failed ? "FAIL" : "yes",
         alignment == 8 && row_length == 32 ? "yes" : "FAIL");
  release(d, gp, GLX_FRONT_LEFT_EXT);
  glXMakeContextCurrent(d, None, None, NULL);
  glXDestroyContext(d, ctx);
  glXDestroyPbuffer(d, pb);
  glXDestroyPixmap(d, gp);
  XFreeGC(d, gc);
  XFreePixmap(d, p);
  XFree(configs);
  XCloseDisplay(d);
  return failed || errors;
}
