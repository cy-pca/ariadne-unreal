// cvc_ue_drain: what changed in the runtime's SceneMirror, as cvc_ue.h's plain structs.
//
// The mirror says what each node is and leaves to its renderer what cvcGL does as it realizes a
// scene (libcvc's src/cvcGL/ariadne/scene_realize.cpp). The shim does that part here, where
// libcvc's readers are, so that the host gets buffers it can draw as they are:
//   - normals for a mesh that has none;
//   - a dataset's aerial image over its terrain, and the buildings tinted by it (tint: satellite);
//   - a generated world's ground, painted (its grass, dirt, streets and water), and its models
//     (glb files, by asset), read and turned into its frame;
//   - a light rig (rig: three_point, ...) as the lights StageLighting places.

#include "runtime.h"

#include <cvc/ariadne/scene_world.h>
#include <cvc/geometry/geometry.h>
#include <cvc/geometry/height_field.h>
#include <cvc/image/image.h>
#include <cvc/model/model.h>
#include <cvc/model/model_file_io.h>
#include <cvc/world/generated_world.h>
#include <cvc/world/model_assets.h>
#include <cvc/world/world_geometry.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <utility>

namespace {

namespace ari = cvc::ariadne;
namespace dirty = cvc::ariadne::mirror_dirty;

constexpr double kDeg = 3.14159265358979323846 / 180.0;

static_assert(int(ari::mirror_kind::group) == CVC_UE_NODE_GROUP &&
              int(ari::mirror_kind::mesh) == CVC_UE_NODE_MESH &&
              int(ari::mirror_kind::instances) == CVC_UE_NODE_INSTANCES &&
              int(ari::mirror_kind::lines) == CVC_UE_NODE_LINES &&
              int(ari::mirror_kind::points) == CVC_UE_NODE_POINTS);
static_assert(int(dirty::added) == CVC_UE_DIRTY_ADDED &&
              int(dirty::transform) == CVC_UE_DIRTY_TRANSFORM &&
              int(dirty::visible) == CVC_UE_DIRTY_VISIBLE &&
              int(dirty::material) == CVC_UE_DIRTY_MATERIAL &&
              int(dirty::geometry) == CVC_UE_DIRTY_GEOMETRY &&
              int(dirty::instances) == CVC_UE_DIRTY_INSTANCES &&
              int(dirty::colors) == CVC_UE_DIRTY_COLORS &&
              int(dirty::wheels) == CVC_UE_DIRTY_WHEELS && int(dirty::look) == CVC_UE_DIRTY_LOOK &&
              int(dirty::lines) == CVC_UE_DIRTY_LINES &&
              int(dirty::points) == CVC_UE_DIRTY_POINTS && int(dirty::tags) == CVC_UE_DIRTY_TAGS);
static_assert(int(ari::camera_mode::Orbit) == 0 && int(ari::camera_mode::Slice) == 4);

template <class T> T sized() {
  T t{};
  t.struct_size = static_cast<uint32_t>(sizeof(T));
  return t;
}

// ---- pictures ----------------------------------------------------------------------------------

struct Picture {
  cvc::image rgba; // RGBA8, row 0 the top
  std::uint64_t key = 0;
  explicit operator bool() const { return key != 0; }
  cvc_ue_image view() const {
    cvc_ue_image v = sized<cvc_ue_image>();
    if (key) {
      v.width = rgba.width();
      v.height = rgba.height();
      v.key = key;
      v.rgba = rgba.data();
    }
    return v;
  }
};

std::uint64_t picture_key(const unsigned char *p, std::size_t n, int w, int h) {
  std::uint64_t k = 1469598103934665603ull; // FNV-1a, a word at a time
  const auto mix = [&k](std::uint64_t v) {
    k = (k ^ v) * 1099511628211ull;
    k ^= k >> 29;
  };
  mix(static_cast<std::uint64_t>(w));
  mix(static_cast<std::uint64_t>(h));
  std::size_t i = 0;
  for (; i + 8 <= n; i += 8) {
    std::uint64_t v;
    std::memcpy(&v, p + i, 8);
    mix(v);
  }
  for (; i < n; ++i)
    mix(p[i]);
  return k ? k : 1;
}

Picture picture_of(const cvc::image &img) {
  Picture p;
  if (img.empty())
    return p;
  p.rgba = img.converted(cvc::image::pixel_format::RGBA, cvc::image::data_type::u8);
  if (p.rgba.empty())
    return p;
  const cvc::image &c = p.rgba;
  p.key = picture_key(c.data(), c.size_bytes(), c.width(), c.height());
  return p;
}

// ---- meshes ------------------------------------------------------------------------------------

struct Mesh {
  std::uint64_t key = 0;
  std::vector<float> positions, normals, colors, uvs;
  std::vector<std::uint32_t> indices;
  Picture texture;
  std::string uri, subpath;
  cvc_ue_mesh view() const {
    cvc_ue_mesh v = sized<cvc_ue_mesh>();
    v.key = key;
    v.vertex_count = static_cast<uint32_t>(positions.size() / 3);
    v.index_count = static_cast<uint32_t>(indices.size());
    v.positions = positions.data();
    v.normals = normals.data();
    v.colors = colors.empty() ? nullptr : colors.data();
    v.uvs = uvs.empty() ? nullptr : uvs.data();
    v.indices = indices.data();
    v.texture = texture.view();
    v.uri = uri.c_str();
    v.subpath = subpath.c_str();
    return v;
  }
};

using vec3 = std::array<double, 3>;

vec3 unit(vec3 v) {
  const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (!(l > 1e-300))
    return {0.0, 0.0, 0.0};
  return {v[0] / l, v[1] / l, v[2] / l};
}

// `g`'s triangles (its quads as two each), with its colours and UVs where it has them. A mesh with
// no normals gets each vertex's as the mean of its faces', as cvcGL gives it one
// (GeometryNode::ensureNormals).
Mesh mesh_of(const cvc::geometry &g) {
  Mesh m;
  const auto &pts = g.const_points();
  const std::size_t n = pts.size();
  m.positions.reserve(3 * n);
  for (const auto &p : pts)
    m.positions.insert(m.positions.end(), {float(p[0]), float(p[1]), float(p[2])});
  const auto tri = [&](std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    if (a < n && b < n && c < n)
      m.indices.insert(m.indices.end(),
                       {std::uint32_t(a), std::uint32_t(b), std::uint32_t(c)});
  };
  m.indices.reserve(3 * g.const_tris().size() + 6 * g.const_quads().size());
  for (const auto &t : g.const_tris())
    tri(t[0], t[1], t[2]);
  for (const auto &q : g.const_quads()) {
    tri(q[0], q[1], q[2]);
    tri(q[0], q[2], q[3]);
  }
  std::vector<vec3> sum(n, vec3{0.0, 0.0, 0.0});
  if (g.const_normals().size() == n) {
    for (std::size_t i = 0; i < n; ++i)
      sum[i] = {g.const_normals()[i][0], g.const_normals()[i][1], g.const_normals()[i][2]};
  } else {
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
      const auto &a = pts[m.indices[i]], &b = pts[m.indices[i + 1]], &c = pts[m.indices[i + 2]];
      const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
      const double v[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
      const vec3 f = unit({u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                           u[0] * v[1] - u[1] * v[0]});
      for (int k = 0; k < 3; ++k)
        for (int j = 0; j < 3; ++j)
          sum[m.indices[i + k]][j] += f[j];
    }
  }
  m.normals.reserve(3 * n);
  for (const vec3 &s : sum) {
    vec3 u = unit(s);
    if (u[0] == 0.0 && u[1] == 0.0 && u[2] == 0.0)
      u = {0.0, 0.0, 1.0};
    m.normals.insert(m.normals.end(), {float(u[0]), float(u[1]), float(u[2])});
  }
  if (n && g.const_colors().size() == n) {
    m.colors.reserve(3 * n);
    for (const auto &c : g.const_colors())
      m.colors.insert(m.colors.end(), {float(c[0]), float(c[1]), float(c[2])});
  }
  if (n && g.const_uvs().size() == n) {
    m.uvs.reserve(2 * n);
    for (const auto &t : g.const_uvs())
      m.uvs.insert(m.uvs.end(), {float(t[0]), float(t[1])});
  }
  return m;
}

// ---- the stage ---------------------------------------------------------------------------------

struct Stage {
  std::vector<cvc_ue_light> lights;
  std::vector<const char *> show, hide;
  cvc_ue_stage view = sized<cvc_ue_stage>();
};

// StageLighting's roles (libcvc's src/cvcGL/StageLighting.cpp): a preset's values, then what the
// document sets.
struct Rig {
  double key = 1.0, azimuth = -50.0, elevation = 38.0, cone = 32.0;
  double fill = 0.35, back = 0.55, wash = 0.30;
  int wash_count = 4;
  double wash_height = 1.8, ambient = 0.22, environment = 0.30, warmth = 0.35;
  bool sun = false;
};

Rig rig_of(const ari::SceneLight &l) {
  Rig r;
  if (l.rig == "overhead") {
    r.key = 0.45, r.elevation = 55.0, r.cone = 40.0, r.fill = 0.30, r.back = 0.25;
    r.wash = 0.85, r.wash_count = 6, r.ambient = 0.30, r.warmth = 0.15;
  } else if (l.rig == "dramatic") {
    r.key = 1.35, r.elevation = 30.0, r.cone = 22.0, r.fill = 0.08, r.back = 0.85;
    r.wash = 0.05, r.wash_count = 2, r.ambient = 0.08, r.warmth = 0.55;
  } else if (l.rig == "flat") {
    r.key = 0.0, r.fill = 0.0, r.back = 0.0, r.wash = 1.0;
    r.wash_count = 6, r.ambient = 0.45, r.warmth = 0.0;
  }
  if (l.has_sun)
    r.sun = l.sun;
  if (l.has_key) {
    r.key = l.key_intensity, r.azimuth = l.key_azimuth;
    r.elevation = l.key_elevation, r.cone = l.key_cone;
  }
  if (l.has_fill)
    r.fill = l.fill;
  if (l.has_back)
    r.back = l.back;
  if (l.has_warmth)
    r.warmth = std::clamp<double>(l.warmth, 0.0, 1.0);
  if (l.has_environment)
    r.environment = std::max<double>(l.environment, 0.0);
  if (l.has_rig_ambient)
    r.ambient = std::clamp<double>(l.rig_ambient, 0.0, 1.0);
  if (l.has_wash) {
    r.wash = l.wash;
    r.wash_count = l.wash > 0.0f ? std::max(0, l.wash_count) : 0;
    r.wash_height = std::max<double>(0.2, l.wash_height);
  }
  return r;
}

// From the lit point toward a light at azimuth `az` (0 toward -y, 90 toward +x) and elevation `el`.
vec3 toward_light(double az, double el) {
  const double ce = std::cos(el * kDeg);
  return {ce * std::sin(az * kDeg), -ce * std::cos(az * kDeg), std::sin(el * kDeg)};
}

cvc_ue_light light_at(int kind, int role, bool casts, const vec3 &at, const vec3 &target,
                      const vec3 &color, double intensity, double cone) {
  cvc_ue_light out = sized<cvc_ue_light>();
  out.kind = kind;
  out.role = role;
  out.casts_shadow = casts ? 1 : 0;
  const vec3 d = unit({target[0] - at[0], target[1] - at[1], target[2] - at[2]});
  for (int k = 0; k < 3; ++k) {
    out.position[k] = float(at[k]);
    out.direction[k] = float(d[k]);
    out.color[k] = float(color[k]);
  }
  out.intensity = float(intensity);
  out.cone_deg = float(cone);
  return out;
}

void add_rig(const ari::SceneLight &l, const ari::SceneMirror &mirror, Stage &out) {
  const Rig r = rig_of(l);
  // The stage: the document's, else around what is there now (StageLighting::frameBounds).
  vec3 c{0.0, 0.0, 0.0};
  double radius = 10.0, b[6];
  if (l.has_stage) {
    c = {l.stage_center[0], l.stage_center[1], l.stage_center[2]};
    radius = l.stage_radius;
  } else if (mirror.bounds(b)) {
    c = {0.5 * (b[0] + b[3]), 0.5 * (b[1] + b[4]), b[2] + 0.15 * (b[5] - b[2])};
    radius = 0.5 * std::hypot(b[3] - b[0], b[4] - b[1]);
  }
  radius = std::max(1e-3, radius);
  const double dist = 2.2 * radius, far_off = r.sun ? std::max(dist, 60.0 * radius) : dist;
  const auto on_sphere = [&](double az, double el, double d) {
    const vec3 t = toward_light(az, el);
    return vec3{c[0] + d * t[0], c[1] + d * t[1], c[2] + d * t[2]};
  };
  // Under a sun the key and back are directional and the fill and environment so far off that they
  // are too; else spots and wide lights around the stage.
  const int caster = r.sun ? CVC_UE_LIGHT_DIRECTIONAL : CVC_UE_LIGHT_SPOT;
  const int wide = r.sun ? CVC_UE_LIGHT_DIRECTIONAL : CVC_UE_LIGHT_POINT;
  const double w = r.warmth;
  const vec3 white{1.0, 1.0, 1.0};
  if (r.key > 0.0)
    out.lights.push_back(light_at(caster, CVC_UE_LIGHT_ROLE_KEY, true,
                                  on_sphere(r.azimuth, r.elevation, dist), c,
                                  {1.0, 1.0 - 0.10 * w, 1.0 - 0.26 * w}, r.key, r.cone));
  if (r.fill > 0.0)
    out.lights.push_back(
        light_at(wide, CVC_UE_LIGHT_ROLE_FILL, false,
                 on_sphere(r.azimuth + 130.0, std::max(12.0, r.elevation - 16.0), far_off), c,
                 {1.0 - 0.22 * w, 1.0 - 0.08 * w, 1.0}, r.fill, 95.0));
  if (r.back > 0.0)
    out.lights.push_back(
        light_at(caster, CVC_UE_LIGHT_ROLE_BACK, true,
                 on_sphere(r.azimuth + 180.0, std::min(72.0, r.elevation + 26.0), dist), c, white,
                 r.back, r.cone * 1.1));
  if (r.wash > 0.0)
    for (int i = 0; i < r.wash_count; ++i) {
      const double a = 360.0 * i / r.wash_count * kDeg;
      const vec3 at{c[0] + 0.75 * radius * std::sin(a), c[1] - 0.75 * radius * std::cos(a),
                    c[2] + r.wash_height * radius};
      out.lights.push_back(light_at(CVC_UE_LIGHT_POINT, CVC_UE_LIGHT_ROLE_WASH, false, at, c,
                                    white, r.wash / r.wash_count, 100.0));
    }
  if (r.environment > 0.0)
    out.lights.push_back(light_at(wide, CVC_UE_LIGHT_ROLE_ENVIRONMENT, false,
                                  {c[0], c[1], c[2] + (r.sun ? far_off : 3.0 * radius)}, c,
                                  {0.92, 0.95, 1.0}, r.environment, 95.0));
  out.view.ambient = float(r.ambient);
}

void stage_of(const ari::Scene &scene, const ari::SceneMirror &mirror, Stage &out) {
  cvc_ue_stage &v = out.view;
  v.ambient = -1.0f;
  for (const ari::SceneLight &l : scene.lights) {
    if (!l.rig.empty()) {
      add_rig(l, mirror, out);
      continue;
    }
    const vec3 color{l.color[0], l.color[1], l.color[2]};
    if (l.kind == "spot" || l.kind == "fill") {
      const bool spot = l.kind == "spot";
      out.lights.push_back(light_at(spot ? CVC_UE_LIGHT_SPOT : CVC_UE_LIGHT_POINT,
                                    CVC_UE_LIGHT_ROLE_NONE, spot, {l.pos[0], l.pos[1], l.pos[2]},
                                    {l.target[0], l.target[1], l.target[2]}, color, l.intensity,
                                    l.cone));
    } else {
      out.lights.push_back(light_at(CVC_UE_LIGHT_DIRECTIONAL, CVC_UE_LIGHT_ROLE_NONE, true,
                                    toward_light(l.azimuth, l.elevation), {0.0, 0.0, 0.0}, color,
                                    l.intensity, 0.0));
    }
  }
  v.light_count = static_cast<int32_t>(out.lights.size());
  v.lights = out.lights.data();
  v.has_background = scene.has_background ? 1 : 0;
  v.shadows = scene.has_shadows && scene.shadows_enabled ? 1 : 0;
  if (scene.shadow_focus.present)
    v.shadow_radius = scene.shadow_focus.radius > 0.0 ? scene.shadow_focus.radius
                                                      : scene.shadow_focus.max_radius;
  v.has_environment = scene.has_environment && !scene.environment_off ? 1 : 0;
  for (int k = 0; k < 3; ++k) {
    v.background_top[k] = scene.background_top[k];
    v.background_bottom[k] =
        scene.background_gradient ? scene.background_bottom[k] : scene.background_top[k];
    v.environment_sky[k] = scene.environment_sky[k];
    v.environment_horizon[k] = scene.environment_horizon[k];
    v.environment_ground[k] = scene.environment_ground[k];
  }
  for (const std::string &t : scene.main_show)
    out.show.push_back(t.c_str());
  for (const std::string &t : scene.main_hide)
    out.hide.push_back(t.c_str());
  v.main_show_count = static_cast<int32_t>(out.show.size());
  v.main_show = out.show.data();
  v.main_hide_count = static_cast<int32_t>(out.hide.size());
  v.main_hide = out.hide.data();
}

// ---- the drain ---------------------------------------------------------------------------------

// What the drain keeps between frames. A mesh whose picture is made as the scene runs (a swarm's
// fog on its ground) is marked changed for every new picture: its buffers are read once.
struct DrainState {
  std::uint64_t last_key = 0; // mesh keys, never used again
  struct Kept {
    std::shared_ptr<const cvc::geometry> geometry;
    Mesh mesh;
  };
  std::map<ari::mirror_id, Kept> painted;
};

struct Drain final : ari::SceneMirror::visitor {
  cvc_ue_runtime &rt;
  const cvc_ue_visitor &to;
  DrainState &state;
  std::int64_t calls = 0;
  // A dataset's aerial image, by its store node: every item of a city is read against it in the
  // one drain that adds them.
  std::map<std::string, Picture> satellites;

  Drain(cvc_ue_runtime &r, const cvc_ue_visitor &v, DrainState &s) : rt(r), to(v), state(s) {}
  const ari::SceneMirror &mirror() const { return rt.scene_adapter->mirror(); }

  void stage(const ari::Scene &scene) override {
    if (!to.stage)
      return;
    Stage s;
    stage_of(scene, mirror(), s);
    to.stage(to.user, &s.view);
    ++calls;
  }

  void removed(ari::mirror_id id, const std::string &name) override {
    state.painted.erase(id);
    if (!to.removed)
      return;
    to.removed(to.user, id, name.c_str());
    ++calls;
  }

  void camera(const ari::mirror_camera &c) override {
    if (!to.camera)
      return;
    cvc_ue_camera v = sized<cvc_ue_camera>();
    v.mode = static_cast<int32_t>(c.view.mode);
    v.viewer = c.viewer.c_str();
    for (int k = 0; k < 3; ++k) {
      v.eye[k] = c.view.eye[k];
      v.focal[k] = c.view.focal[k];
      v.up[k] = c.view.up[k];
    }
    v.fov_deg = c.view.fov > 0.0 ? c.view.fov : 30.0;
    v.parallel = c.view.parallel ? 1 : 0;
    v.parallel_scale = c.view.parallel_scale;
    v.clip_near = c.view.clip_near;
    v.clip_far = c.view.clip_far;
    to.camera(to.user, &v);
    ++calls;
  }

  void changed(const ari::mirror_node &n, std::uint32_t what) override {
    if (!to.changed)
      return;
    // One node that cannot be read is a warning, not the end of the drain: the others' changes are
    // handed over once only.
    try {
      node(n, what);
    } catch (const std::exception &e) {
      rt.warn("drain: node '" + n.name + "': " + e.what());
    } catch (...) {
      rt.warn("drain: node '" + n.name + "': unknown exception");
    }
  }

  // ---- a data node's items: the aerial image ----

  // The data node `n` is an item of; null when it is none.
  const DataNode *data_node_of(const ari::mirror_node &n) const {
    if (n.type != "data" || n.kind != ari::mirror_kind::mesh)
      return nullptr;
    const ari::mirror_node *parent = mirror().node(n.parent);
    const auto it = parent ? rt.data_nodes.find(parent->name) : rt.data_nodes.end();
    return it == rt.data_nodes.end() ? nullptr : &it->second;
  }
  std::string store_of(const DataNode &d) const {
    cvc::state *link = cvc::state::instance(*rt.app).findThroughLinks(d.source);
    return link ? link->fullName() : std::string();
  }
  template <class T> std::shared_ptr<const T> stored(const std::string &path) const {
    cvc::state *s = cvc::state::instance(*rt.app).findDescendant(path);
    if (!s)
      return nullptr;
    const boost::any held = s->data();
    const auto *p = boost::any_cast<std::shared_ptr<const T>>(&held);
    return p ? *p : nullptr;
  }
  const Picture &satellite(const std::string &store) {
    const auto found = satellites.find(store);
    if (found != satellites.end())
      return found->second;
    Picture p;
    if (const auto img = stored<cvc::image>(store + cvc::state::SEPARATOR + "satellite"))
      p = picture_of(*img);
    return satellites.emplace(store, std::move(p)).first->second;
  }

  bool is_terrain(const ari::mirror_node &n) const {
    const ari::mirror_node *parent = mirror().node(n.parent);
    return parent && n.name == parent->name + "_terrain";
  }
  bool tinted(const ari::mirror_node &n) {
    const DataNode *d = data_node_of(n);
    return d && d->tint_satellite && !is_terrain(n) && satellite(store_of(*d));
  }

  // A dataset's terrain with its aerial image over it.
  bool draped(const ari::mirror_node &n) {
    const DataNode *d = data_node_of(n);
    return d && !d->live_texture && is_terrain(n) && satellite(store_of(*d));
  }

  // The dataset's image on the item `m` was made from: over the terrain (north up, spanning its
  // extent), and with tint: satellite each other item's vertices coloured by the ground under them
  // over a grey floor (cvcGL's drape_satellite and tint_from_satellite).
  void drape(const ari::mirror_node &n, Mesh &m) {
    const DataNode *d = data_node_of(n);
    if (!d || d->live_texture)
      return;
    const bool terrain = is_terrain(n);
    if (!terrain && !d->tint_satellite)
      return;
    const std::string store = store_of(*d);
    const Picture &photo = satellite(store);
    const auto world =
        stored<cvc::world::world_geometry>(store + cvc::state::SEPARATOR + "world");
    const std::shared_ptr<const cvc::height_field> field = world ? world->terrain() : nullptr;
    if (!photo || !field)
      return;
    const double x0 = field->x0(), y0 = field->y0();
    const double w = field->max_x() - x0, h = field->max_y() - y0;
    if (!(w > 0.0) || !(h > 0.0))
      return;
    const std::size_t count = m.positions.size() / 3;
    if (terrain) {
      m.uvs.resize(2 * count);
      for (std::size_t i = 0; i < count; ++i) {
        m.uvs[2 * i] = float((m.positions[3 * i] - x0) / w);
        m.uvs[2 * i + 1] = float((m.positions[3 * i + 1] - y0) / h);
      }
      m.texture = photo;
      return;
    }
    const cvc::image &img = photo.rgba;
    const int W = img.width(), H = img.height();
    const unsigned char *px = img.data();
    m.colors.resize(3 * count);
    for (std::size_t i = 0; i < count; ++i) {
      const double u = std::clamp((m.positions[3 * i] - x0) / w, 0.0, 1.0);
      const double v = std::clamp((m.positions[3 * i + 1] - y0) / h, 0.0, 1.0);
      const int ix = std::min(W - 1, int(u * W)), iy = std::min(H - 1, int((1.0 - v) * H));
      const unsigned char *q = px + (std::size_t(iy) * W + ix) * 4;
      m.colors[3 * i] = float(0.30 + 0.70 * q[0] / 255.0);
      m.colors[3 * i + 1] = float(0.30 + 0.70 * q[1] / 255.0);
      m.colors[3 * i + 2] = float(0.32 + 0.68 * q[2] / 255.0);
    }
  }

  // ---- a generated world's ground ----

  bool is_ground(const ari::mirror_node &n) const {
    const ari::mirror_node *parent = mirror().node(n.parent);
    return n.type == "generated_world" && n.kind == ari::mirror_kind::mesh && parent &&
           rt.worlds.count(parent->name) && n.name == parent->name + "_terrain";
  }

  // The world's painted surface over its terrain, and its water over that where there is some
  // (cvcGL draws the water as a surface of its own, coloured by the same picture).
  void paint(const ari::mirror_node &n, Mesh &m) {
    if (!is_ground(n) || m.uvs.empty())
      return;
    const std::string &name = mirror().node(n.parent)->name;
    ari::SceneWorld *running = rt.art->running_world();
    const auto world = running ? running->generated_world(name) : nullptr;
    if (!world)
      return;
    const int size = rt.worlds.at(name);
    const std::size_t texels = std::size_t(size) * size;
    cvc::world::surface_painter painter(*world, cvc::world::surface_color::material, size);
    while (!painter.step(0)) {
    }
    const std::vector<unsigned char> ground = painter.take(), water = painter.take_water();
    if (ground.size() != 3 * texels)
      return;
    const bool wet = water.size() == 4 * texels;
    std::vector<unsigned char> rgba(4 * texels);
    for (int y = 0; y < size; ++y) { // its rows run south to north, a picture's top down
      const unsigned char *g = ground.data() + std::size_t(3) * size * (size - 1 - y);
      const unsigned char *w = wet ? water.data() + std::size_t(4) * size * (size - 1 - y) : nullptr;
      unsigned char *out = rgba.data() + std::size_t(4) * size * y;
      for (int x = 0; x < size; ++x, g += 3, out += 4) {
        const int a = w ? w[4 * x + 3] : 0;
        for (int k = 0; k < 3; ++k)
          out[k] = static_cast<unsigned char>((g[k] * (255 - a) + (w ? w[4 * x + k] : 0) * a) / 255);
        out[3] = 255;
      }
    }
    m.texture = picture_of(cvc::image(size, size, cvc::image::pixel_format::RGBA,
                                      cvc::image::data_type::u8, rgba.data()));
  }

  // ---- what a node draws ----

  Mesh read_mesh(const ari::mirror_node &n) {
    Mesh m;
    if (n.mesh.geometry)
      m = mesh_of(*n.mesh.geometry);
    m.key = ++state.last_key;
    m.uri = n.mesh.uri;
    m.subpath = n.mesh.subpath;
    drape(n, m);
    paint(n, m);
    std::error_code ec;
    if (!m.texture && std::filesystem::is_regular_file(n.material.texture, ec))
      m.texture = picture_of(cvc::read_image(*rt.app, n.material.texture));
    return m;
  }

  // The same for a mesh with a picture of its own, into `state`: its buffers stay while its geometry
  // does.
  const Mesh &read_painted(const ari::mirror_node &n) {
    DrainState::Kept &k = state.painted[n.id];
    if (!k.mesh.key || k.geometry != n.mesh.geometry) {
      k.mesh = read_mesh(n);
      k.geometry = n.mesh.geometry;
    }
    const ari::mirror_texture &t = *n.mesh.texture;
    k.mesh.texture = Picture{};
    if (t.width > 0 && t.height > 0 && t.rgba.size() >= std::size_t(4) * t.width * t.height)
      k.mesh.texture = picture_of(cvc::image(t.width, t.height, cvc::image::pixel_format::RGBA,
                                             cvc::image::data_type::u8, t.rgba.data()));
    return k.mesh;
  }

  // An instances node's shared mesh: its geometry, or the model file its URI names (a generated
  // world's asset, cvcGL's load_model_mesh: its finest rung, in the world's frame).
  Mesh read_look(const ari::mirror_look &look) {
    Mesh m;
    if (look.mesh.geometry) {
      m = mesh_of(*look.mesh.geometry);
    } else if (!look.mesh.uri.empty()) {
      cvc::model model;
      std::error_code ec;
      cvc::world::model_asset a;
      if (std::filesystem::is_regular_file(look.mesh.uri, ec)) {
        model = cvc::read_model(*rt.app, look.mesh.uri);
      } else if (cvc::world::model_catalog_of(*rt.app).find(look.name, a) && !a.lods.empty()) {
        if (a.data_node.empty()) {
          model = cvc::read_model(*rt.app, a.path(0));
        } else {
          const ari::DataBytes bytes = ari::data_file(*rt.app, a.data_node, a.lods[0].file);
          if (!bytes)
            throw std::runtime_error("model '" + look.name + "' is not in its package");
          model = cvc::read_model_from_memory(
              *rt.app, bytes->data(), bytes->size(),
              std::filesystem::path(a.lods[0].file).extension().string());
        }
      } else {
        throw std::runtime_error("model '" + look.name + "' (" + look.mesh.uri + ") is not here");
      }
      m = mesh_of(model.merged());
      for (std::vector<float> *v : {&m.positions, &m.normals})
        for (std::size_t i = 0; i + 2 < v->size(); i += 3) {
          const double in[3] = {(*v)[i], (*v)[i + 1], (*v)[i + 2]};
          double out[3];
          cvc::world::model_to_world(in, out);
          for (int k = 0; k < 3; ++k)
            (*v)[i + k] = float(out[k]);
        }
      for (const auto &mat : model.materials)
        if (mat.has_base_color_texture()) {
          m.texture = picture_of(mat.base_color_texture);
          break;
        }
    }
    m.uri = look.mesh.uri;
    m.subpath = look.mesh.subpath;
    return m;
  }

  void node(const ari::mirror_node &n, std::uint32_t what) {
    const bool added = (what & dirty::added) != 0;
    cvc_ue_node v = sized<cvc_ue_node>();
    v.kind = static_cast<int32_t>(n.kind);
    v.id = n.id;
    v.parent = n.parent;
    v.name = n.name.c_str();
    v.type = n.type.c_str();
    std::copy(n.local.begin(), n.local.end(), v.local);
    v.visible = n.visible ? 1 : 0;
    std::vector<const char *> tags;
    for (const std::string &t : n.tags)
      tags.push_back(t.c_str());
    v.tag_count = static_cast<int32_t>(tags.size());
    v.tags = tags.data();

    const ari::mirror_material &mt = n.material;
    cvc_ue_material mat = sized<cvc_ue_material>();
    for (int k = 0; k < 3; ++k) {
      mat.color[k] = mt.color[k];
      mat.emissive[k] = mt.emissive[k];
    }
    mat.vertex_colors = mt.vertex_colors || tinted(n) ? 1 : 0;
    const bool ground = is_ground(n);
    if (ground || draped(n)) { // its colour is the picture's (cvcGL's style_terrain, setTexture)
      mat.color[0] = mat.color[1] = mat.color[2] = 1.0f;
      mat.vertex_colors = 0;
    }
    mat.opacity = mt.opacity;
    mat.opaque = mt.opaque ? 1 : 0;
    mat.ambient = mt.ambient;
    mat.diffuse = mt.diffuse;
    mat.specular = mt.specular;
    mat.specular_power = mt.specular_power;
    if (ground) {
      mat.ambient = 0.4f;
      mat.diffuse = 0.85f;
      mat.specular = 0.0f;
    }
    mat.pbr = mt.pbr ? 1 : 0;
    mat.metallic = mt.metallic;
    mat.roughness = mt.roughness;
    mat.coat = mt.coat;
    mat.coat_roughness = mt.coat_roughness;
    mat.lit = mt.lit ? 1 : 0;
    mat.casts_shadow = mt.casts_shadow ? 1 : 0;
    mat.texture = mt.texture.c_str();
    mat.shader = mt.shader.c_str();
    mat.depth_offset = mt.depth_offset;
    v.material = &mat;

    // Everything a pointer below names lives to the end of this call.
    Mesh mesh, look_mesh;
    cvc_ue_mesh mesh_view, look_mesh_view;
    if (n.kind == ari::mirror_kind::mesh && (added || (what & dirty::geometry))) {
      if (n.mesh.texture) {
        mesh_view = read_painted(n).view();
      } else {
        mesh = read_mesh(n);
        mesh_view = mesh.view();
      }
      v.mesh = &mesh_view;
    }

    cvc_ue_instances in = sized<cvc_ue_instances>();
    cvc_ue_look look = sized<cvc_ue_look>();
    if (n.kind == ari::mirror_kind::instances &&
        (added ||
         (what & (dirty::instances | dirty::colors | dirty::wheels | dirty::look)))) {
      const ari::mirror_instances &s = n.instances;
      if (s.poses.size() < 16 * s.count)
        throw std::runtime_error("fewer poses than instances");
      in.count = static_cast<uint32_t>(s.count);
      in.poses = s.poses.data();
      const auto each = [&](const auto &values, std::size_t per) {
        return s.count && values.size() >= per * s.count ? values.data() : nullptr;
      };
      in.colors = each(s.colors, 3);
      in.colors2 = each(s.colors2, 3);
      in.hidden = each(s.hidden, 1);
      in.ids = each(s.ids, 1);
      if (s.wheels_per > 0) {
        in.wheels = each(s.wheels, 6 * std::size_t(s.wheels_per));
        in.wheels_per = in.wheels ? static_cast<uint32_t>(s.wheels_per) : 0;
      }
      if (added || (what & dirty::look)) {
        const ari::mirror_look &l = s.look;
        look.name = l.name.c_str();
        look.size = {l.size.length,    l.size.width,        l.size.height,
                     l.size.wheelbase, l.size.track,        l.size.wheel_radius,
                     l.size.axle_x,    l.size.base_z};
        look.uri = l.vehicle.uri.c_str();
        look.subpath = l.vehicle.subpath.c_str();
        look.path = l.vehicle.path.c_str();
        look.chassis = l.vehicle.chassis.c_str();
        look.wheel = l.vehicle.wheel.c_str();
        look.rig_file = l.vehicle.rig_file.c_str();
        if (l.k == ari::mirror_look::kind::vehicle) {
          look.kind = CVC_UE_LOOK_VEHICLE;
        } else {
          look.kind = CVC_UE_LOOK_MESH;
          // The instances are there without it: the host stands something else in its place.
          try {
            look_mesh = read_look(l);
            look_mesh.key = ++state.last_key;
            if (!look_mesh.indices.empty()) {
              look_mesh_view = look_mesh.view();
              look.mesh = &look_mesh_view;
            }
          } catch (const std::exception &e) {
            rt.warn("drain: node '" + n.name + "': " + e.what());
          }
        }
        in.look = &look;
      }
      v.instances = &in;
    }

    cvc_ue_lines lines = sized<cvc_ue_lines>();
    std::vector<float> points;
    const auto to_floats = [&points](const std::vector<double> &from) {
      points.resize(from.size());
      std::transform(from.begin(), from.end(), points.begin(), [](double x) { return float(x); });
      return points.data();
    };
    if (n.kind == ari::mirror_kind::lines && (added || (what & dirty::lines))) {
      const ari::mirror_lines &s = n.lines;
      lines.point_count = static_cast<uint32_t>(s.points.size() / 3);
      lines.segment_count = static_cast<uint32_t>(s.segments.size() / 2);
      for (const std::uint32_t i : s.segments)
        if (i >= lines.point_count)
          throw std::runtime_error("a line segment names a point it does not have");
      lines.points = to_floats(s.points);
      lines.colors = s.colors.size() == s.points.size() ? s.colors.data() : nullptr;
      lines.segments = s.segments.data();
      lines.width = s.width;
      lines.tubes = s.tubes ? 1 : 0;
      v.lines = &lines;
    }

    cvc_ue_points dots = sized<cvc_ue_points>();
    if (n.kind == ari::mirror_kind::points && (added || (what & dirty::points))) {
      const ari::mirror_points &s = n.points;
      dots.count = static_cast<uint32_t>(s.points.size() / 3);
      dots.glyph = s.g == ari::mirror_points::glyph::disc ? 1 : 0;
      dots.size = s.size;
      dots.points = to_floats(s.points);
      dots.colors = s.colors.size() == s.points.size() ? s.colors.data() : nullptr;
      dots.headings = s.headings.size() == dots.count ? s.headings.data() : nullptr;
      v.points = &dots;
    }

    to.changed(to.user, &v, what);
    ++calls;
  }
};

} // namespace

extern "C" int64_t cvc_ue_drain(cvc_ue_runtime *rt, const cvc_ue_visitor *visitor) {
  if (!rt || !visitor || visitor->struct_size < sizeof(visitor->struct_size))
    return CVC_UE_E_ARG;
  if (rt->draining)
    return rt->fail(CVC_UE_E_STATE, "drain: called from a drain's visitor");
  // What the caller's cvc_ue.h knows of the visitor; the rest null.
  cvc_ue_visitor to{};
  std::memcpy(&to, visitor, std::min<std::size_t>(visitor->struct_size, sizeof(to)));
  struct Flag {
    bool &on;
    ~Flag() { on = false; }
  } flag{rt->draining};
  rt->draining = true;
  CVC_UE_GUARD(rt, {
    if (!rt->drain_state)
      rt->drain_state = std::make_shared<DrainState>();
    Drain d(*rt, to, *static_cast<DrainState *>(rt->drain_state.get()));
    rt->scene_adapter->mirror().drain(d);
    return d.calls;
  })
}
