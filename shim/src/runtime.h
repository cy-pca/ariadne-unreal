// cvc_ue_runtime: what an opaque cvc_ue_runtime handle points at (cvc_ue.h). Internal to the shim.
#pragma once

#include "cvc_ue.h"

#include "motion.h"
#include "vehicles.h"

#include <cvc/ariadne/app_runtime.h>
#include <cvc/ariadne/bind.h>
#include <cvc/ariadne/data.h>
#include <cvc/ariadne/loader.h>
#include <cvc/ariadne/mirror_scene_adapter.h>
#include <cvc/ariadne/scene.h>
#include <cvc/ariadne/scene_mirror.h>
#include <cvc/core/app.h>
#include <cvc/state/state.h>

#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <string>
#include <vector>

// The most warnings a runtime keeps for its text report (the count keeps going).
constexpr std::size_t kKeptWarnings = 64;

// The frame cvc_ue_step runs: arigl's snapshots step the same, so the same document after the same
// frames is the same scene in both.
constexpr double kStepSeconds = 1.0 / 30.0;

// What the load hook saw of the parsed document.
struct SceneSummary {
  int nodes = 0;
  int top_nodes = 0;
  int custom_nodes = 0;
  int lights = 0;
  int cameras = 0;
  int extra_scenes = 0;
  std::map<std::string, int> node_types;     // type -> count
  std::vector<cvc::ariadne::SceneData> data; // the document's data: entries
  std::string name;                          // meta: name
};

// A node that draws a dataset (source: { data: ... }), as the document wrote it: the mirror gives
// its items, and the shim drapes the dataset's aerial image over them (scene.cpp).
struct DataNode {
  std::string source;          // its entry's bind path, resolved
  bool tint_satellite = false; // tint: satellite
  bool live_texture = false;   // its texture is a stream: not draped
};

struct cvc_ue_runtime {
  std::string prefix;
  std::unique_ptr<cvc::app> app;
  std::unique_ptr<cvc::ariadne::MirrorSceneAdapter> scene_adapter; // outlives art, dies before app
  std::unique_ptr<cvc::ariadne::AppRuntime> art;
  std::string error;
  cvc_ue_log_fn log = nullptr;
  void *log_user = nullptr;
  bool loaded = false;
  bool draining = false; // inside cvc_ue_drain: a visitor may not call back in
  std::string document;
  std::uint64_t frames = 0;
  SceneSummary scene;
  std::map<std::string, DataNode> data_nodes; // by scene node id
  std::map<std::string, int> worlds;          // each generated_world node: its ground texture's size
  std::vector<shim::Swarm> swarms;            // each nav_swarm node
  shim::VehicleModels vehicles{*this};
  shim::Motion *motion = nullptr;  // the scene's (its mirror adapter's), while it has one
  std::uint64_t last_mesh_key = 0; // cvc_ue_mesh::key, never used again
  bool net = false;                // cvc_ue_enable_net
  bool live = false;               // the frame is a tick in which time passes (Motion)
  std::shared_ptr<void> drain_state;          // what cvc_ue_drain keeps between frames (scene.cpp)
  std::size_t warning_count = 0;
  std::vector<std::string> warnings; // the first kKeptWarnings since the load

  void emit(int32_t level, const std::string &msg) {
    if (log)
      log(log_user, level, msg.c_str());
  }
  void warn(const std::string &w) {
    ++warning_count;
    if (warnings.size() < kKeptWarnings)
      warnings.push_back(w);
    emit(CVC_UE_LOG_WARNING, w);
  }
  int32_t fail(int32_t code, std::string msg) {
    error = std::move(msg);
    emit(CVC_UE_LOG_ERROR, error);
    return code;
  }
  // The data: entry `name`'s store node (its status, files, ...), "" when it has none.
  std::string data_node(const std::string &name) const {
    const std::string link = (prefix.empty() ? std::string() : prefix + ".") + "data." + name;
    return art ? art->data_store()->resolve(link) : std::string();
  }
  std::string state_value(const std::string &key) const {
    if (key.empty())
      return std::string();
    return cvc::state::instance(*app)(key).value();
  }
  // One frame of the document in which `dt` seconds of wall time pass: as it is seen live (a swarm
  // between its steps), or as it is then.
  void frame(double dt, bool seen_live = false) {
    live = seen_live;
    scene_adapter->set_fixed_dt(dt);
    art->drain();
  }
};

#define CVC_UE_GUARD(rt, body)                                                                      \
  try {                                                                                            \
    body                                                                                           \
  } catch (const std::exception &e) {                                                              \
    return (rt)->fail(CVC_UE_E_RUNTIME, std::string("libcvc: ") + e.what());                       \
  } catch (...) {                                                                                  \
    return (rt)->fail(CVC_UE_E_RUNTIME, "libcvc: unknown exception");                              \
  }
