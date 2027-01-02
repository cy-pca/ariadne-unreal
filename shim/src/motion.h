// What the shim adds to a document's moving vehicles in the mirror, each frame after libcvc has moved
// them and before its cameras look: a swarm's between its navigator's steps, their wheels, and the
// vehicles' models as they arrive. Internal to the shim.
#pragma once

#include "vehicles.h"

#include <cvc/ariadne/mirror_scene_adapter.h>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct cvc_ue_runtime;

namespace shim {

// A nav_swarm node, as the document has it.
struct Swarm {
  std::string keys;                 // its state keys (SceneSwarm)
  std::string agents, look;         // its agents layer, and what that draws
  std::vector<std::string> flags;   // its layers of flags over the agents
  std::vector<std::string> follows; // its follow layers (the followed vehicle's place)
};

// The scene node the shim adds to a document, whose driver this is: last, so that every other node
// has ticked when it does.
constexpr const char *kMotionNode = "cvc_ue_motion";

class Motion final : public cvc::ariadne::mirror_driver {
public:
  explicit Motion(cvc_ue_runtime &rt);
  ~Motion() override;
  void tick(cvc::ariadne::mirror_frame &f) override;

  // An instances node's vehicle model, when it is here.
  const FittedVehicle *vehicle(cvc::ariadne::mirror_id id) const;
  // Whether its wheels are this class's.
  bool rolls(cvc::ariadne::mirror_id id) const;

private:
  // The swarm as one navigator step left it. `step` counts the steps.
  struct Knot {
    double step = 0.0;
    std::vector<double> at;     // [4 n] x, y, z, heading
    std::vector<double> wheels; // [2 n hubs] steer, spin (not wrapped)
  };
  struct Track {
    cvc::ariadne::mirror_id id = 0; // the agents' instances node
    std::size_t count = 0;
    double scale = 1.0; // the look's, in libcvc's poses
    std::vector<double> written;
    std::vector<float> colors; // as the swarm was built with
    std::deque<Knot> knots;
    std::string tick_seen;
    double clock = 0.0;     // the scene's, in steps, last frame
    double fresh_at = 0.0;  // and when the newest knot came
    double behind = 0.0;    // how far behind the clock the swarm is shown, in steps
    double shown = -1.0;    // the step it is shown at
    bool drawn = false;     // the mirror has it as it is shown
    const VehicleModel *model = nullptr;
  };

  // An entity layer's vehicles on a plant that has no wheels of its own to show (nav's bicycle).
  struct Fleet {
    std::vector<std::uint64_t> ids;
    std::vector<std::uint8_t> ours;         // [n] on such a plant
    std::vector<std::array<double, 3>> at;  // [n] x, y, heading where its wheels were last turned
    std::vector<double> wheels;             // [2 n hubs] steer, spin
    bool any = false;
  };

  void models(cvc::ariadne::mirror_frame &f);
  void fleets(cvc::ariadne::mirror_frame &f);
  void fleet(cvc::ariadne::mirror_frame &f, cvc::ariadne::mirror_id id, const FittedVehicle &v);
  void swarm(cvc::ariadne::mirror_frame &f, const Swarm &s, Track &t);
  void take(cvc::ariadne::mirror_frame &f, const Swarm &s, Track &t, double clock);
  double step_of(const Track &t, const std::vector<double> &at, double clock) const;
  void roll(const Track &t, const Knot &from, Knot &to) const;
  void show(cvc::ariadne::mirror_frame &f, const Swarm &s, Track &t);
  void followed(cvc::ariadne::mirror_frame &f);

  cvc_ue_runtime &rt_;
  std::vector<Track> tracks_; // one a swarm
  std::map<cvc::ariadne::mirror_id, std::shared_ptr<FittedVehicle>> vehicles_;
  std::map<cvc::ariadne::mirror_id, Fleet> fleets_;
  cvc::ariadne::mirror_id followed_ = 0; // the chased entity's node
  std::string followed_name_;
};

} // namespace shim
