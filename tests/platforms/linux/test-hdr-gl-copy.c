/* GPU-only regression/benchmark; includes the HDR bridge implementation.
 * Compile with the pkg-config flags documented in kde-hdr-build.adoc.
 * Run with a render
 * node argument; WOLF_HDR_GL_POOL=0 selects the old wrapped-texture path.
 * This creates its own offscreen buffers, never touches a live Wolf session. */
#include "../../../third_party/gst-wayland-display/gst-plugin-wayland-display/src/waylandsrc/hdr_gl.c"
#include <fcntl.h>
#include <gbm.h>
#include <unistd.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>

static GstBusSyncReply
provide_context (GstBus *bus, GstMessage *message, gpointer data)
{
  (void) bus;
  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_NEED_CONTEXT) {
    const gchar *type;
    GstContext *context = NULL;
    gst_message_parse_context_type (message, &type);
    GstQuery *query = gst_query_new_context (type);
    if (wolf_hdr_gl_handle_context_query (data,
            GST_ELEMENT (GST_MESSAGE_SRC (message)), query)) {
      gst_query_parse_context (query, &context);
      if (context != NULL)
        gst_element_set_context (GST_ELEMENT (GST_MESSAGE_SRC (message)), context);
    }
    gst_query_unref (query);
  }
  return GST_BUS_PASS;
}

typedef struct { GLuint texture; guint32 pixel; } ReadJob;
typedef struct { GLuint texture; gfloat red; guint32 pixel; } FillJob;

static void
fill_input (GstGLContext *context, gpointer data)
{
  FillJob *job = data;
  const GstGLFuncs *gl = context->gl_vtable;
  GLuint fbo;
  gl->GenFramebuffers (1, &fbo);
  gl->BindFramebuffer (GL_FRAMEBUFFER, fbo);
  gl->FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
      GL_TEXTURE_2D, job->texture, 0);
  gl->Disable (GL_SCISSOR_TEST);
  gl->ColorMask (GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  gl->ClearColor (job->red, 0.5f, 0.875f, 1.0f);
  gl->Clear (GL_COLOR_BUFFER_BIT);
  gl->BindBuffer (GL_PIXEL_PACK_BUFFER, 0);
  gl->ReadPixels (0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV,
      &job->pixel);
  gl->Finish ();
  g_assert_cmphex (gl->GetError (), ==, GL_NO_ERROR);
  gl->BindFramebuffer (GL_FRAMEBUFFER, 0);
  gl->DeleteFramebuffers (1, &fbo);
}

static void
read_pixel (GstGLContext *context, gpointer data)
{
  ReadJob *job = data;
  const GstGLFuncs *gl = context->gl_vtable;
  GLuint fbo;
  gl->GenFramebuffers (1, &fbo);
  gl->BindFramebuffer (GL_FRAMEBUFFER, fbo);
  gl->FramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
      GL_TEXTURE_2D, job->texture, 0);
  g_assert_cmphex (gl->CheckFramebufferStatus (GL_FRAMEBUFFER), ==,
      GL_FRAMEBUFFER_COMPLETE);
  g_assert_cmphex (gl->GetError (), ==, GL_NO_ERROR);
  gl->BindBuffer (GL_PIXEL_PACK_BUFFER, 0);
  gl->ReadPixels (0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV,
      &job->pixel);
  g_assert_cmphex (gl->GetError (), ==, GL_NO_ERROR);
  gl->BindFramebuffer (GL_FRAMEBUFFER, 0);
  gl->DeleteFramebuffers (1, &fbo);
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  int fd = open (argc > 1 ? argv[1] : "/dev/dri/renderD128", O_RDWR);
  g_assert_cmpint (fd, >=, 0);
  struct gbm_device *device = gbm_create_device (fd);
  g_assert_nonnull (device);
  struct gbm_bo *bo = gbm_bo_create (device, 3440, 1440,
      GBM_FORMAT_ABGR2101010, GBM_BO_USE_RENDERING);
  g_assert_nonnull (bo);
  GstAllocator *allocator = gst_dmabuf_allocator_new ();
  GstBuffer *input = gst_buffer_new ();
  guint stride = gbm_bo_get_stride (bo);
  gst_buffer_append_memory (input, gst_dmabuf_allocator_alloc (allocator,
      gbm_bo_get_fd (bo), stride * 1440));
  gsize offsets[GST_VIDEO_MAX_PLANES] = { 0 };
  gint strides[GST_VIDEO_MAX_PLANES] = { stride };
  gst_buffer_add_video_meta_full (input, GST_VIDEO_FRAME_FLAG_NONE,
      GST_VIDEO_FORMAT_RGB10A2_LE, 3440, 1440, 1, offsets, strides);
  WolfHdrGl *bridge = wolf_hdr_gl_new ();
  g_assert_nonnull (bridge);
  ImportJob producer = { .bridge = bridge,
    .fd = gst_dmabuf_memory_get_fd (gst_buffer_peek_memory (input, 0)),
    .width = 3440, .height = 1440, .stride = stride,
    .modifier = gbm_bo_get_modifier (bo), .native_pq = TRUE,
    .fourcc = DRM_FORMAT_ABGR2101010 };
  gst_gl_context_thread_add (bridge->context, import_ab30_on_gl_thread, &producer);
  g_assert_true (producer.ok);
  FillJob fill = { producer.source_texture, 0, 0 };
  GstElement *pipeline = NULL, *source = NULL, *sink = NULL;
  if (g_getenv ("WOLF_HDR_GL_TEST_UPLOAD") != NULL) {
    GError *error = NULL;
    pipeline = gst_parse_launch (
        "appsrc name=src format=time ! cudaupload ! "
        "video/x-raw(memory:CUDAMemory),format=RGB10A2_LE ! "
        "appsink name=sink sync=false", &error);
    g_assert_no_error (error);
    source = gst_bin_get_by_name (GST_BIN (pipeline), "src");
    sink = gst_bin_get_by_name (GST_BIN (pipeline), "sink");
    GstCaps *caps = gst_caps_from_string (
        "video/x-raw(memory:GLMemory),format=RGB10A2_LE,width=3440,height=1440,"
        "framerate=165/1,colorimetry=bt2100-pq,texture-target=2D");
    gst_app_src_set_caps (GST_APP_SRC (source), caps);
    gst_caps_unref (caps);
    GstBus *bus = gst_element_get_bus (pipeline);
    gst_bus_set_sync_handler (bus, provide_context, bridge, NULL);
    gst_object_unref (bus);
    gst_element_set_state (pipeline, GST_STATE_PLAYING);
  }
  /* Warm driver allocation/CUDA registration, then change source colors.
   * Also retain old output buffers to check that the pool never overwrites
   * a frame still owned by a downstream consumer. */
  gint64 start = 0;
  guint32 reference = 0;
  guint frames = g_getenv ("WOLF_HDR_GL_TEST_FRAMES") ?
      atoi (g_getenv ("WOLF_HDR_GL_TEST_FRAMES")) : 220;
  GstBuffer *held[3] = { NULL };
  guint32 held_pixels[3] = { 0 };
  g_assert_cmpuint (frames, >, 20);
  for (guint i = 0; i < frames; ++i) {
    if (i % 17 == 0) {
      fill.red = (i % 251) / 250.0f;
      gst_gl_context_thread_add (bridge->context, fill_input, &fill);
      reference = fill.pixel;
    }
    if (i == 20)
      start = g_get_monotonic_time ();
    GstBuffer *output = wolf_hdr_gl_import_ab30_dmabuf (bridge, input,
        3440, 1440, gbm_bo_get_modifier (bo), TRUE);
    g_assert_nonnull (output);
    g_assert_true (gst_is_gl_memory (gst_buffer_peek_memory (output, 0)));
    if (i % 17 == 0 || i == frames - 1) {
      ReadJob job = { gst_gl_memory_get_texture_id (
          (GstGLMemory *) gst_buffer_peek_memory (output, 0)), 0 };
      gst_gl_context_thread_add (bridge->context, read_pixel, &job);
      if (job.pixel != reference)
        g_error ("GL frame %u pixel=%08x expected=%08x texture=%u", i,
            job.pixel, reference, job.texture);
    }
    if (i == 0 || i == 17 || i == 34) {
      held[i / 17] = gst_buffer_ref (output);
      held_pixels[i / 17] = reference;
    }
    if (pipeline != NULL) {
      GST_BUFFER_PTS (output) = gst_util_uint64_scale (i, GST_SECOND, 165);
      g_assert_cmpint (gst_app_src_push_buffer (GST_APP_SRC (source),
              gst_buffer_ref (output)), ==, GST_FLOW_OK);
      GstSample *sample = gst_app_sink_try_pull_sample (GST_APP_SINK (sink),
          5 * GST_SECOND);
      g_assert_nonnull (sample);
      if (i % 17 == 0 || i == frames - 1) {
        GstVideoInfo info;
        GstVideoFrame frame;
        g_assert_true (gst_video_info_from_caps (&info, gst_sample_get_caps (sample)));
        g_assert_true (gst_video_frame_map (&frame, &info,
                gst_sample_get_buffer (sample), GST_MAP_READ));
        g_assert_cmphex (*(guint32 *) GST_VIDEO_FRAME_PLANE_DATA (&frame, 0), ==,
            reference);
        gst_video_frame_unmap (&frame);
      }
      gst_sample_unref (sample);
    }
    gst_buffer_unref (output);
  }
  g_print ("pool=%d frames=%u average_us=%.1f pixel=%08x\n",
      bridge->output_pool != NULL, frames,
      (g_get_monotonic_time () - start) / (frames - 20.0), reference);
  for (guint i = 0; i < 3; ++i) {
    if (held[i] != NULL) {
      ReadJob job = { gst_gl_memory_get_texture_id (
          (GstGLMemory *) gst_buffer_peek_memory (held[i], 0)), 0 };
      gst_gl_context_thread_add (bridge->context, read_pixel, &job);
      g_assert_cmphex (job.pixel, ==, held_pixels[i]);
      gst_buffer_unref (held[i]);
    }
  }
  if (pipeline != NULL) {
    gst_element_set_state (pipeline, GST_STATE_NULL);
    gst_object_unref (source);
    gst_object_unref (sink);
    gst_object_unref (pipeline);
  }
  TextureCleanup producer_cleanup = { .image = producer.image,
    .texture = producer.texture, .source_texture = producer.source_texture,
    .display = GST_GL_DISPLAY_EGL (gst_gl_context_get_display (bridge->context))->display };
  gst_gl_context_thread_add (bridge->context, destroy_texture_on_gl_thread,
      &producer_cleanup);
  wolf_hdr_gl_free (bridge);
  gst_buffer_unref (input);
  gst_object_unref (allocator);
  gbm_bo_destroy (bo);
  gbm_device_destroy (device);
  close (fd);
  return 0;
}
