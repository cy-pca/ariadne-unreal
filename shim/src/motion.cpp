#include "motion.h"

#include "runtime.h"

#include <cvc/ariadne/scene_world.h>
#include <cvc/ariadne/world_vehicles.h>
#include <cvc/core/scene_clocks.h>
#include <cvc/core/sim_tick.h>
#include <cvc/core/world_clock.h>

#include <algorithm>
#include <cmath>

namespace shim {

namespace {

namespace ari = cvc::ariadne;
namespace dirty = cvc::ariadne::mirror_dirty;

constexpr double kPi = 3.14159265358979323846;
// The furthest a wheel is turned, whatever its vehicle's path says of it (a slide, a shove).
constexpr double kLock = 0.7;
// And the most it is turned in a step. A swarm's vehicles are free to turn about quicker than any
// wheel could: without this theirs would go from lock to lock and back in a few frames.
constexpr double kTurns = 0.1;
// A vehicle that goes no further than this in a step stands: its wheels stay as they are.
constexpr double kStands = 2e-3;
// The steps kept: more than a swarm is ever shown behind.
constexpr std::size_t kKnots = 64;

double wrapped(double a) { return std::remainder(a, 2.0 * kPi); }

// A vehicle that was put somewhere else (a restart), not driven there.
bool jumped(const double *a, const double *b) {
  return std::hypot(b[0] - a[0], b[1] - a[1]) > 10.0;
}

// A vehicle's wheels ([2 hubs] steer, spin) as it goes `ahead` (m) the way it faces while it turns
// by `turn` (rad). It turns about a point on its rear axle's line, so that axle's middle goes the
// way it faces, and each wheel's hub goes round that point with it: a wheel that does not slip
// faces the way its hub goes and turns by how far. `steps`: how many that took (kTurns).
void turn_wheels(const FittedVehicle &v, double ahead, double turn, double steps, double *wheels) {
  double rear = v.hubs.front().x;
  for (const Hub &h : v.hubs)
    rear = std::min(rear, h.x);
  for (std::size_t w = 0; w < v.hubs.size(); ++w) {
    const Hub &h = v.hubs[w];
    const double along = ahead - turn * h.y, across = h.steers ? turn * (h.x - rear) : 0.0;
    if (h.steers)
      wheels[2 * w] += std::clamp(std::clamp(std::atan(across / along), -kLock, kLock) -
                                      wheels[2 * w],
                                  -kTurns * steps, kTurns * steps);
    wheels[2 * w + 1] += std::copysign(std::hypot(along, across), along) / v.size.wheel_radius;
  }
}

void put_pose(double *m, double x, double y, double z, double heading, double scale) {
  const std::array<double, 16> p = ari::mirror_yaw_pose(x, y, z, heading, scale);
  std::copy(p.begin(), p.end(), m);
}

} // namespace

Motion::Motion(cvc_ue_runtime &rt) : rt_(rt), tracks_(rt.swarms.size()) { rt.motion = this; }

Motion::~Motion() {
  if (rt_.motion == this)
    rt_.motion = nullptr;
}

const FittedVehicle *Motion::vehicle(ari::mirror_id id) const {
  const auto it = vehicles_.find(id);
  return it == vehicles_.end() ? nullptr : it->second.get();
}

bool Motion::rolls(ari::mirror_id id) const {
  const auto it = fleets_.find(id);
  return (it != fleets_.end() && it->second.any) ||
         std::any_of(tracks_.begin(), tracks_.end(),
                     [id](const Track &t) { return t.id == id && t.model; });
}

void Motion::tick(ari::mirror_frame &f) {
  models(f);
  fleets(f);
  for (std::size_t i = 0; i < tracks_.size(); ++i)
    swarm(f, rt_.swarms[i], tracks_[i]);
  followed(f);
}

// ---- the models ----

// The models of the vehicles whose looks name one in parts (an entity layer's), fitted to each.
void Motion::models(ari::mirror_frame &f) {
  for (auto it = vehicles_.begin(); it != vehicles_.end();)
    it = f.mirror.node(it->first) ? std::next(it) : vehicles_.erase(it);
  std::vector<std::pair<ari::mirror_id, const ari::mirror_look *>> wanted;
  f.mirror.for_each([&](const ari::mirror_node &n) {
    if (n.kind == ari::mirror_kind::instances && !vehicles_.count(n.id) &&
        n.instances.look.k == ari::mirror_look::kind::vehicle &&
        n.instances.look.vehicle.parted() && n.type != "swarm_layer")
      wanted.emplace_back(n.id, &n.instances.look);
  });
  for (const auto &[id, look] : wanted) {
    const VehicleModel *m = rt_.vehicles.get(source_of(look->vehicle));
    if (!m)
      continue;
    const ari::mirror_vehicle_size &s = look->size;
    std::shared_ptr<FittedVehicle> v =
        fit(*m, {s.length, s.width, s.height, s.wheelbase, s.track, s.wheel_radius, s.axle_x, s.base_z},
            rt_.last_mesh_key);
    v->own_paint = look->vehicle.texture;
    vehicles_[id] = std::move(v);
    f.mirror.edit(id, dirty::look);
  }
}

// ---- an entity layer's wheels ----

// libcvc has each vehicle's wheels as its plant does. Nav's own bicycle has none: libcvc puts four
// under such a vehicle, rolls them all at its speed and never steers them. Those are turned here as
// the vehicle moves.
void Motion::fleets(ari::mirror_frame &f) {
  for (auto it = fleets_.begin(); it != fleets_.end();)
    it = f.mirror.node(it->first) ? std::next(it) : fleets_.erase(it);
  for (const auto &[id, v] : vehicles_) {
    const ari::mirror_node *n = f.mirror.node(id);
    if (n && n->type == "entity_layer")
      fleet(f, id, *v);
  }
}

void Motion::fleet(ari::mirror_frame &f, ari::mirror_id id, const FittedVehicle &v) {
  const ari::mirror_instances &in = f.mirror.node(id)->instances;
  const std::size_t hubs = v.hubs.size(), count = in.count;
  Fleet &of = fleets_[id];
  const auto place = [&in](std::size_t i) {
    const double *m = &in.poses[16 * i];
    return std::array<double, 3>{m[3], m[7], std::atan2(m[4], m[0])};
  };
  if (of.ids != in.ids) {
    of = Fleet{};
    of.ids = in.ids;
    of.ours.assign(count, 0);
    of.wheels.assign(2 * hubs * count, 0.0);
    std::map<std::uint64_t, std::size_t> at;
    for (std::size_t i = 0; i < count; ++i) {
      at[i < of.ids.size() ? of.ids[i] : 0] = i;
      of.at.push_back(place(i));
    }
    if (const ari::WorldVehicles *all = f.world ? f.world->vehicles() : nullptr)
      for (const ari::entity_info &e : all->entities())
        if (const auto it = at.find(e.id); it != at.end() && e.plant == "kinematic")
          of.ours[it->second] = of.any = true;
  }
  if (!of.any || in.wheels_per != int(hubs) || in.wheels.size() != 6 * hubs * count)
    return;
  std::vector<double> wheels = in.wheels;
  for (std::size_t i = 0; i < count; ++i) {
    if (!of.ours[i])
      continue;
    const std::array<double, 3> now = place(i), &was = of.at[i];
    const double turn = wrapped(now[2] - was[2]), facing = was[2] + 0.5 * turn;
    const double dx = now[0] - was[0], dy = now[1] - was[1];
    const double ahead = dx * std::cos(facing) + dy * std::sin(facing);
    double *own = &of.wheels[2 * hubs * i];
    if (jumped(now.data(), was.data())) {
      of.at[i] = now;
    } else if (std::fabs(ahead) >= kStands) {
      turn_wheels(v, ahead, turn, 1.0, own);
      of.at[i] = now;
    }
    // (A rig's hubs are in libcvc's order, front to back and left first, or are found by place.)
    for (std::size_t w = 0; w < hubs; ++w) {
      double *to = &wheels[6 * (hubs * i + w)];
      std::size_t best = 0;
      for (std::size_t h = 1; h < hubs; ++h)
        if (std::hypot(v.hubs[h].x - to[0], v.hubs[h].y - to[1]) <
            std::hypot(v.hubs[best].x - to[0], v.hubs[best].y - to[1]))
          best = h;
      to[3] = own[2 * best];
      to[4] = wrapped(own[2 * best + 1]);
    }
  }
  if (wheels != in.wheels)
    f.mirror.edit(id, dirty::wheels)->instances.wheels = std::move(wheels);
}

// ---- a swarm ----

void Motion::swarm(ari::mirror_frame &f, const Swarm &s, Track &t) {
  const ari::mirror_node *n = f.mirror.node(t.id);
  if (!n || !t.id) {
    t = Track{};
    t.id = f.mirror.find(s.agents + "_body");
    n = t.id ? f.mirror.node(t.id) : nullptr;
    if (!n)
      return;
    t.count = n->instances.count;
    t.colors = n->instances.colors;
  }
  // Its model, as libcvc's look for it or (libcvc looks only for one installed beside it) the
  // package that one is made from.
  if (!t.model && s.look == "humvee") {
    const ari::mirror_look &look = n->instances.look;
    const bool installed = look.k == ari::mirror_look::kind::vehicle && look.vehicle.parted();
    t.model = rt_.vehicles.get(installed ? source_of(look.vehicle) : humvee_source());
    if (t.model) {
      const double length =
          ari::read_or<double>(f.app, s.keys + cvc::state::SEPARATOR + "stats.vehicle_length", 0.0);
      std::shared_ptr<FittedVehicle> v =
          fit(*t.model, own_size(*t.model, length), rt_.last_mesh_key);
      v->own_paint = true;
      for (Knot &k : t.knots)
        k.wheels.assign(2 * t.count * v->hubs.size(), 0.0);
      vehicles_[t.id] = std::move(v);
      f.mirror.edit(t.id, dirty::look);
      t.drawn = false;
    }
  }

  // The scene's clock in navigator steps, the part of one that has passed with them.
  const cvc::world_clock &wc = cvc::scene_clock(f.app, s.keys);
  const double quantum = wc.fixed_dt();
  const double clock =
      (double(wc.tick()) + wc.pending_seconds() / quantum) / cvc::sim_tick_quanta(quantum);
  const double passed = std::max(0.0, clock - t.clock);
  t.clock = clock;
  const bool first = t.knots.empty();
  take(f, s, t, clock);
  if (t.knots.empty())
    return;

  // Steps come when the navigator's thread has made them: shown as they come, a vehicle would
  // stand in one frame and go twice as far in the next. So the swarm is shown where it was a
  // little while ago, at the clock's own pace: as far behind it as the newest step has lately been
  // at its latest. That shrinks again slowly enough not to be seen.
  const double newest = t.knots.back().step, late = clock - newest;
  double at = newest;
  if (rt_.live) {
    if (first)
      t.behind = late + 1.0;
    t.behind = std::max(late, t.behind - 0.05 * passed);
    at = std::clamp(clock - t.behind, std::min(t.shown, newest), newest);
  } else {
    t.behind = late;
  }
  if (at != t.shown)
    t.drawn = false;
  t.shown = at;
  while (t.knots.size() > 2 && (t.knots[1].step <= at || t.knots.size() > kKnots))
    t.knots.pop_front();
  show(f, s, t);
}

// A new step of the navigator's, when libcvc has put one in the mirror.
void Motion::take(ari::mirror_frame &f, const Swarm &s, Track &t, double clock) {
  const std::vector<double> &raw = f.mirror.node(t.id)->instances.poses;
  const std::string tick_now =
      ari::read_or<std::string>(f.app, s.keys + cvc::state::SEPARATOR + "stats.tick", "");
  if (raw == t.written || raw.size() != 16 * t.count || !t.count || raw[15] == 0.0) {
    t.tick_seen = tick_now;
    return; // as this class left it, or not placed yet
  }
  t.drawn = false;
  Knot k;
  k.at.resize(4 * t.count);
  for (std::size_t i = 0; i < t.count; ++i) {
    const double *m = &raw[16 * i];
    k.at[4 * i] = m[3];
    k.at[4 * i + 1] = m[7];
    k.at[4 * i + 2] = m[11];
    k.at[4 * i + 3] = std::atan2(m[4], m[0]);
  }
  t.scale = std::hypot(raw[0], raw[4]);
  const FittedVehicle *v = vehicle(t.id);
  k.wheels.assign(2 * t.count * (v ? v->hubs.size() : 0), 0.0);
  if (t.knots.empty()) {
    k.step = tick_now.empty() ? 0.0 : std::strtod(tick_now.c_str(), nullptr);
  } else {
    k.step = tick_now != t.tick_seen && !tick_now.empty()
                 ? std::strtod(tick_now.c_str(), nullptr) // libcvc says which step this is
                 : step_of(t, k.at, clock);
    if (k.step <= t.knots.back().step) { // begun again, or a count that was one too many
      if (k.step < t.knots.back().step - 2.0) {
        t.knots.clear();
        t.shown = -1.0;
      } else {
        k.step = t.knots.back().step + 1.0;
      }
    }
    if (!t.knots.empty())
      roll(t, t.knots.back(), k);
  }
  t.tick_seen = tick_now;
  t.fresh_at = clock;
  t.knots.push_back(std::move(k));
}

// Which step this is, when libcvc does not say (it does every 15 frames): as many after the last
// as the vehicles have gone further than they did in one.
double Motion::step_of(const Track &t, const std::vector<double> &at, double clock) const {
  const Knot &last = t.knots.back();
  std::vector<double> ratios;
  if (t.knots.size() > 1) {
    const Knot &before = t.knots[t.knots.size() - 2];
    const double steps = last.step - before.step;
    for (std::size_t i = 0; i < t.count; ++i) {
      const double *a = &before.at[4 * i], *b = &last.at[4 * i], *c = &at[4 * i];
      const double each = std::hypot(b[0] - a[0], b[1] - a[1]) / steps;
      if (each > 0.05 && !jumped(a, b) && !jumped(b, c))
        ratios.push_back(std::hypot(c[0] - b[0], c[1] - b[1]) / each);
    }
  }
  double n = clock - t.fresh_at;
  if (ratios.size() > 2) {
    std::nth_element(ratios.begin(), ratios.begin() + ratios.size() / 2, ratios.end());
    n = ratios[ratios.size() / 2];
  }
  return last.step + std::max(1.0, std::round(n));
}

// Each vehicle's wheels over the way it went in a step. (Its origin is its rear axle's middle.)
void Motion::roll(const Track &t, const Knot &from, Knot &to) const {
  const FittedVehicle *v = vehicle(t.id);
  if (!v)
    return;
  const std::size_t hubs = v->hubs.size();
  for (std::size_t i = 0; i < t.count; ++i) {
    const double *a = &from.at[4 * i], *b = &to.at[4 * i];
    const double *was = &from.wheels[2 * hubs * i];
    double *now = &to.wheels[2 * hubs * i];
    std::copy(was, was + 2 * hubs, now);
    if (jumped(a, b))
      continue;
    const double turn = wrapped(b[3] - a[3]), facing = a[3] + 0.5 * turn;
    const double ahead = (b[0] - a[0]) * std::cos(facing) + (b[1] - a[1]) * std::sin(facing);
    if (std::fabs(ahead) >= kStands)
      turn_wheels(*v, ahead, turn, to.step - from.step, now);
  }
}

// The swarm at the step it is shown at, into the mirror.
void Motion::show(ari::mirror_frame &f, const Swarm &s, Track &t) {
  // The two steps it is between.
  std::size_t k = 0;
  while (k + 2 < t.knots.size() && t.knots[k + 1].step <= t.shown)
    ++k;
  const Knot &a = t.knots[k], &b = t.knots[std::min(k + 1, t.knots.size() - 1)];
  const double u =
      b.step > a.step ? std::clamp((t.shown - a.step) / (b.step - a.step), 0.0, 1.0) : 1.0;
  const auto place = [&](std::size_t i, double out[4]) {
    const double *p = &a.at[4 * i], *q = &b.at[4 * i];
    if (jumped(p, q)) {
      std::copy(u < 1.0 ? p : q, (u < 1.0 ? p : q) + 4, out);
      return;
    }
    for (int c = 0; c < 3; ++c)
      out[c] = p[c] + u * (q[c] - p[c]);
    out[3] = p[3] + u * wrapped(q[3] - p[3]);
  };

  const FittedVehicle *v = vehicle(t.id);
  if (!t.drawn) {
    ari::mirror_node *n = f.mirror.edit(t.id, dirty::instances);
    ari::mirror_instances &in = n->instances;
    double p[4];
    for (std::size_t i = 0; i < t.count; ++i) {
      place(i, p);
      // (A model is fitted at the vehicle's own length: no scale.)
      put_pose(&in.poses[16 * i], p[0], p[1], p[2], p[3], v ? 1.0 : t.scale);
    }
    t.written = in.poses;
    if (v) {
      const std::size_t hubs = v->hubs.size();
      in.wheels_per = int(hubs);
      in.wheels.resize(6 * hubs * t.count);
      for (std::size_t i = 0; i < t.count; ++i)
        for (std::size_t w = 0; w < hubs; ++w) {
          const Hub &h = v->hubs[w];
          const double *p0 = &a.wheels[2 * (hubs * i + w)], *p1 = &b.wheels[2 * (hubs * i + w)];
          double *out = &in.wheels[6 * (hubs * i + w)];
          out[0] = h.x;
          out[1] = h.y;
          out[2] = h.z;
          out[3] = p0[0] + u * (p1[0] - p0[0]);
          out[4] = wrapped(p0[1] + u * (p1[1] - p0[1]));
          out[5] = 1.0;
        }
      n->dirty |= dirty::wheels;
    }
    t.drawn = true;
  }
  // libcvc turns an arrow white or green as its vehicle goes round a wall or arrives; a vehicle
  // model keeps its colour.
  if (v && f.mirror.node(t.id)->instances.colors != t.colors)
    f.mirror.edit(t.id, dirty::colors)->instances.colors = t.colors;

  // What goes with them: the flags, and the followed one's place.
  for (const std::string &name : s.flags) {
    const ari::mirror_id id = f.mirror.find(name + "_mesh");
    const ari::mirror_node *n = f.mirror.node(id);
    if (!n || n->instances.count != t.count || n->instances.poses.size() != 16 * t.count ||
        n->instances.poses[15] == 0.0)
      continue;
    std::vector<double> poses(16 * t.count);
    double p[4];
    for (std::size_t i = 0; i < t.count; ++i) {
      place(i, p);
      put_pose(&poses[16 * i], p[0], p[1], p[2], p[3], 1.0);
    }
    if (n->instances.poses != poses)
      f.mirror.edit(id, dirty::instances)->instances.poses = std::move(poses);
  }
  const int follow = ari::read_or<int>(f.app, s.keys + cvc::state::SEPARATOR + "follow", -1);
  if (follow >= 0 && std::size_t(follow) < t.count) {
    double p[4];
    place(std::size_t(follow), p);
    for (const std::string &name : s.follows)
      f.mirror.set_local(f.mirror.find(name), ari::mirror_yaw_pose(p[0], p[1], p[2], p[3]));
  }
}

// ---- the chased vehicle ----

// A document chases an entity by the node libcvc's renderer makes for it (vehicle_<id>). The mirror
// has the entities as instances, so that node is made here, where its instance is.
void Motion::followed(ari::mirror_frame &f) {
  const std::string key = ari::resolve_bind(rt_.prefix, "viewers.main.camera.track.target");
  const std::string name = ari::read_or<std::string>(f.app, key, "");
  if (name != followed_name_) {
    if (followed_ && f.mirror.node(followed_))
      f.mirror.remove(followed_);
    followed_ = 0;
    followed_name_ = name;
  }
  constexpr std::size_t head = sizeof("vehicle_") - 1;
  if (name.rfind("vehicle_", 0) != 0 || name.size() == head ||
      name.find_first_not_of("0123456789", head) != std::string::npos || name.size() > head + 18)
    return;
  const std::uint64_t id = std::stoull(name.substr(head));
  const ari::mirror_node *layer = nullptr;
  std::size_t at = 0;
  f.mirror.for_each([&](const ari::mirror_node &n) {
    if (layer || n.type != "entity_layer" || n.kind != ari::mirror_kind::instances)
      return;
    const auto it = std::find(n.instances.ids.begin(), n.instances.ids.end(), id);
    if (it != n.instances.ids.end()) {
      layer = &n;
      at = std::size_t(it - n.instances.ids.begin());
    }
  });
  if (!layer || layer->instances.poses.size() < 16 * (at + 1))
    return;
  std::array<double, 16> local;
  std::copy_n(layer->instances.poses.begin() + 16 * at, 16, local.begin());
  const ari::mirror_id parent = layer->parent;
  if (!f.mirror.node(followed_) || !followed_) {
    if (f.mirror.find(name))
      return; // there is one
    followed_ = f.mirror.add(parent, name, ari::mirror_kind::group, "entity_layer");
  }
  f.mirror.set_local(followed_, local);
}

} // namespace shim
