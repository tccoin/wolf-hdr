// Compile with C++20, -Isrc/moonlight-server and pkg-config gstreamer-app-1.0.
// Uses the real interpipe plugin and the production binding/lifecycle helpers.
#include <cassert>
#include <future>
#include <gst/app/gstappsink.h>
#include <helpers/producer_lifecycle.hpp>
#include <streaming/interpipe.hpp>

static GstElement *parse(const char *description) {
  GError *error = nullptr;
  auto pipeline = gst_parse_launch(description, &error);
  assert(!error && pipeline);
  return pipeline;
}

static void expect_color(GstElement *pipeline, bool red) {
  auto sink = gst_bin_get_by_name(GST_BIN(pipeline), "capture");
  bool matched = false;
  for (int i = 0; i < 50 && !matched; ++i) {
    auto sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), GST_SECOND / 10);
    if (!sample)
      continue;
    GstMapInfo map{};
    assert(gst_buffer_map(gst_sample_get_buffer(sample), &map, GST_MAP_READ));
    matched = red ? (map.data[0] > 200 && map.data[2] < 30) : (map.data[2] > 200 && map.data[0] < 30);
    gst_buffer_unmap(gst_sample_get_buffer(sample), &map);
    gst_sample_unref(sample);
  }
  gst_object_unref(sink);
  assert(matched);
}

static void destroy(GstElement *pipeline) {
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}

int main(int argc, char **argv) {
  gst_init(&argc, &argv);
  auto lifecycle = std::make_shared<wolf::core::ProducerLifecycle>();
  auto video = lifecycle->begin();
  auto audio = lifecycle->begin();
  assert(!lifecycle->wait_stopped(std::chrono::milliseconds(1)));
  video.reset();
  assert(!lifecycle->wait_stopped(std::chrono::milliseconds(1)));
  auto stopped =
      std::async(std::launch::async, [lifecycle] { return lifecycle->wait_stopped(std::chrono::seconds(2)); });
  audio.reset();
  assert(stopped.get());

  auto ui = parse("videotestsrc is-live=true pattern=solid-color foreground-color=4294901760 "
                  "! video/x-raw,format=RGBA,width=64,height=64,framerate=30/1 "
                  "! interpipesink name=client_video sync=false async=false");
  auto lobby = parse("videotestsrc is-live=true pattern=solid-color foreground-color=4278190335 "
                     "timestamp-offset=57600000000000 "
                     "! video/x-raw,format=RGBA,width=64,height=64,framerate=30/1 "
                     "! interpipesink name=lobby_video sync=false async=false");
  gst_element_set_state(ui, GST_STATE_PLAYING);
  gst_element_set_state(lobby, GST_STATE_PLAYING);
  for (int i = 0; i < 6; ++i) {
    auto consumer = parse("interpipesrc name=interpipesrc_client_video listen-to=client_video "
                          "is-live=true format=time stream-sync=restart-ts accept-events=false "
                          "accept-eos-event=false max-buffers=1 leaky-type=downstream "
                          "! appsink name=capture sync=false max-buffers=1 drop=true");
    assert(streaming::bind_initial_interpipe_producer(consumer, "client", "lobby", "video"));
    gst_element_set_state(consumer, GST_STATE_PLAYING);
    expect_color(consumer, false);
    // Same element lookup as the live SwitchStreamProducerEvents handler.
    auto source = gst_bin_get_by_name(GST_BIN(consumer), "interpipesrc_client_video");
    assert(source);
    g_object_set(source, "listen-to", "client_video", nullptr);
    gst_object_unref(source);
    expect_color(consumer, true);
    destroy(consumer);
  }
  // Rebuild the stable UI node only after its previous owner is destroyed.
  destroy(ui);
  ui = parse("videotestsrc is-live=true pattern=solid-color foreground-color=4294901760 "
             "! video/x-raw,format=RGBA,width=64,height=64,framerate=30/1 "
             "! interpipesink name=client_video sync=false async=false");
  gst_element_set_state(ui, GST_STATE_PLAYING);
  auto consumer = parse("interpipesrc name=interpipesrc_client_video listen-to=client_video "
                        "is-live=true format=time stream-sync=restart-ts accept-events=false "
                        "! appsink name=capture sync=false max-buffers=1 drop=true");
  gst_element_set_state(consumer, GST_STATE_PLAYING);
  expect_color(consumer, true);
  destroy(consumer);
  destroy(ui);
  destroy(lobby);
  g_print("PASS: producer barrier, 16-hour timestamps, six reconnect/switch cycles, same-ID rebuild\n");
}
