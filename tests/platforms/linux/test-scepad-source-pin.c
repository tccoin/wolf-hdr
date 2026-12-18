/* Integration regression: run against an isolated PulseAudio server.
 * gcc test-scepad-source-pin.c -o /tmp/test-scepad-source-pin $(pkg-config --cflags --libs libpulse)
 * /tmp/test-scepad-source-pin unix:/path/to/test/socket
 * The server must have no production clients; this test creates two sinks.
 */
#include <assert.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static pa_mainloop *loop;
static int completed, success;
static uint32_t module_index;

static void step(void) {
  int result;
  assert(pa_mainloop_iterate(loop, 0, &result) >= 0);
  const struct timespec pause = {0, 1000000};
  nanosleep(&pause, NULL);
}

static void await_operation(pa_operation *op) {
  assert(op);
  for (int n = 0; !completed && n < 10000; ++n)
    step();
  assert(completed);
  pa_operation_unref(op);
}

static void done(pa_context *ctx, int ok, void *data) {
  (void)ctx;
  (void)data;
  success = ok;
  completed = 1;
}

static void loaded(pa_context *ctx, uint32_t index, void *data) {
  (void)ctx;
  (void)data;
  module_index = index;
  completed = 1;
}

static void load_sink(pa_context *ctx, const char *args) {
  completed = 0;
  await_operation(pa_context_load_module(ctx, "module-null-sink", args, loaded, NULL));
  assert(module_index != PA_INVALID_INDEX);
}

static void set_default(pa_context *ctx, const char *name) {
  completed = 0;
  await_operation(pa_context_set_default_source(ctx, name, done, NULL));
  assert(success);
}

static void drain(pa_stream *stream, size_t length, void *data) {
  (void)length;
  (void)data;
  const void *samples;
  size_t bytes;
  assert(pa_stream_peek(stream, &samples, &bytes) == 0);
  if (bytes)
    assert(pa_stream_drop(stream) == 0);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  loop = pa_mainloop_new();
  pa_context *ctx = pa_context_new(pa_mainloop_get_api(loop), "Wolf ScePad pin regression");
  assert(pa_context_connect(ctx, argv[1], PA_CONTEXT_NOFLAGS, NULL) == 0);
  for (int n = 0; pa_context_get_state(ctx) != PA_CONTEXT_READY && n < 10000; ++n) {
    assert(PA_CONTEXT_IS_GOOD(pa_context_get_state(ctx)));
    step();
  }
  assert(pa_context_get_state(ctx) == PA_CONTEXT_READY);
  load_sink(ctx, "sink_name=test_quad rate=48000 channels=4 "
                 "channel_map=front-left,front-right,rear-left,rear-right");
  load_sink(ctx, "sink_name=test_stereo rate=48000 channels=2 channel_map=front-left,front-right");
  set_default(ctx, "test_quad.monitor");

  pa_sample_spec spec = {PA_SAMPLE_FLOAT32LE, 48000, 4};
  pa_channel_map map;
  assert(pa_channel_map_parse(&map, "front-left,front-right,rear-left,rear-right"));
  pa_stream *stream = pa_stream_new(ctx, "Pinned haptic monitor", &spec, &map);
  assert(stream);
  pa_stream_set_read_callback(stream, drain, NULL);
  assert(pa_stream_connect_record(stream, "test_quad.monitor", NULL,
                                 PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE |
                                     PA_STREAM_NO_REMIX_CHANNELS) == 0);
  for (int n = 0; pa_stream_get_state(stream) != PA_STREAM_READY && n < 10000; ++n) {
    assert(PA_STREAM_IS_GOOD(pa_stream_get_state(stream)));
    step();
  }
  assert(pa_stream_get_state(stream) == PA_STREAM_READY);
  set_default(ctx, "test_stereo.monitor");
  assert(strcmp(pa_stream_get_device_name(stream), "test_quad.monitor") == 0);

  /* Desktop policy attempts to move active captures when output changes.
   * The controller stream must reject even an explicit move to game music. */
  completed = 0;
  await_operation(pa_context_move_source_output_by_name(
      ctx, pa_stream_get_index(stream), "test_stereo.monitor", done, NULL));
  assert(!success);
  assert(strcmp(pa_stream_get_device_name(stream), "test_quad.monitor") == 0);
  puts("PASS: haptic capture stays quad after default-source change and rejects stereo move");
  pa_stream_disconnect(stream);
  pa_stream_unref(stream);
  pa_context_disconnect(ctx);
  pa_context_unref(ctx);
  pa_mainloop_free(loop);
  return 0;
}
