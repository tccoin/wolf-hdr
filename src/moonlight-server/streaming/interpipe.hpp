#pragma once

#include <gst/gst.h>
#include <string>

namespace streaming {

// The element belongs to a client transport, while listen-to identifies a
// producer (either that client's UI or a lobby). Keep those identities separate
// so a transport that starts inside a lobby can later switch back to Wolf UI.
// Call before setting the pipeline to PLAYING.
inline bool bind_initial_interpipe_producer(GstElement *pipeline,
                                            const std::string &client_id,
                                            const std::string &producer_id,
                                            const std::string &media) {
  const auto source_name = "interpipesrc_" + client_id + "_" + media;
  auto source = gst_bin_get_by_name(GST_BIN(pipeline), source_name.c_str());
  if (!source) {
    return false;
  }
  const auto producer_name = producer_id + "_" + media;
  g_object_set(source, "listen-to", producer_name.c_str(), nullptr);
  gst_object_unref(source);
  return true;
}

} // namespace streaming
