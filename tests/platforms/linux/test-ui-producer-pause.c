/* Validate the live-source lifecycle used when Wolf UI is hidden by a lobby.
 * Compile with: cc test-ui-producer-pause.c $(pkg-config --cflags --libs gstreamer-1.0)
 * Requires the Wolf Wayland source plugin and an accessible render node.
 */
#include <gst/gst.h>

static gint frames;

static void handoff(GstElement *sink, GstBuffer *buffer, GstPad *pad, gpointer data) {
  g_atomic_int_inc(&frames);
}

int main(int argc, char **argv) {
  gst_init(&argc, &argv);
  GError *error = NULL;
  GstElement *pipeline = gst_parse_launch(
      "waylanddisplaysrc render_node=/dev/dri/renderD128 ! "
      "video/x-raw,width=64,height=64,framerate=30/1 ! "
      "fakesink name=counter sync=false async=false signal-handoffs=true", &error);
  g_assert_no_error(error);
  g_assert_nonnull(pipeline);
  GstElement *sink = gst_bin_get_by_name(GST_BIN(pipeline), "counter");
  g_signal_connect(sink, "handoff", G_CALLBACK(handoff), NULL);
  gst_object_unref(sink);
  GstBus *bus = gst_element_get_bus(pipeline);
  g_assert(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  gst_element_get_state(pipeline, NULL, NULL, 5 * GST_SECOND);
  g_usleep(500000);
  g_assert_cmpint(g_atomic_int_get(&frames), >, 2);

  for (int i = 0; i < 3; ++i) {
    g_assert(gst_element_set_state(pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE);
    gst_element_get_state(pipeline, NULL, NULL, 5 * GST_SECOND);
    gint before = g_atomic_int_get(&frames);
    g_usleep(250000);
    g_assert_cmpint(g_atomic_int_get(&frames), ==, before);
    g_assert(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
    g_usleep(250000);
    g_assert_cmpint(g_atomic_int_get(&frames), >, before);
  }

  /* Stop while hidden: wake the live source before sending EOS, as Wolf does. */
  gst_element_set_state(pipeline, GST_STATE_PAUSED);
  gst_element_get_state(pipeline, NULL, NULL, 5 * GST_SECOND);
  gst_element_set_state(pipeline, GST_STATE_PLAYING);
  g_assert_true(gst_element_send_event(pipeline, gst_event_new_eos()));
  GstMessage *message = gst_bus_timed_pop_filtered(bus, 5 * GST_SECOND,
                                                 GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  g_assert_nonnull(message);
  g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
  gst_message_unref(message);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(bus);
  gst_object_unref(pipeline);
  g_print("PASS: hidden producer stops frames, resumes repeatedly, and exits via EOS\n");
  return 0;
}
