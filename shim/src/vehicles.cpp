#include "vehicles.h"

#include "runtime.h"

#include <cvc/model/model.h>
#include <cvc/model/model_file_io.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace shim {

namespace {

namespace ari = cvc::ariadne;

bool over_the_network(const std::string &uri) {
  return uri.rfind("cvcpkg://", 0) == 0 || uri.rfind("http://", 0) == 0 ||
         uri.rfind("https://", 0) == 0;
}

std::string text_of_file(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    throw std::runtime_error(path + " cannot be read");
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// A glb's mesh, its picture with it.
Mesh read_part(cvc_ue_runtime &rt, const std::string &bytes, const std::string &name) {
  const cvc::model model = cvc::read_model_from_memory(
      *rt.app, bytes.data(), bytes.size(), std::filesystem::path(name).extension().string());
  Mesh m = mesh_of(model.merged());
  if (m.indices.empty())
    throw std::runtime_error(name + " has no triangles");
  for (const auto &mat : model.materials)
    if (mat.has_base_color_texture()) {
      m.texture = picture_of(mat.base_color_texture);
      break;
    }
  return m;
}

// y up, z forward to x forward, z up.
void stand_up(std::vector<float> &v) {
  for (std::size_t i = 0; i + 2 < v.size(); i += 3) {
    const float x = v[i], y = v[i + 1], z = v[i + 2];
    v[i] = z;
    v[i + 1] = x;
    v[i + 2] = y;
  }
}

struct Box {
  double lo[3], hi[3];
  double size(int k) const { return hi[k] - lo[k]; }
  double mid(int k) const { return 0.5 * (lo[k] + hi[k]); }
};
Box box_of(const std::vector<float> &v) {
  constexpr double big = std::numeric_limits<double>::max();
  Box b{{big, big, big}, {-big, -big, -big}};
  for (std::size_t i = 0; i < v.size(); ++i) {
    b.lo[i % 3] = std::min<double>(b.lo[i % 3], v[i]);
    b.hi[i % 3] = std::max<double>(b.hi[i % 3], v[i]);
  }
  return b;
}

using rgb = std::array<float, 3>;

// What the model's picture shows at each vertex (white with no picture). These models are painted
// from a palette: a triangle's corners are all in one of its squares.
std::vector<rgb> colors_at_vertices(const Mesh &m) {
  const std::size_t n = m.positions.size() / 3;
  std::vector<rgb> out(n, rgb{1.0f, 1.0f, 1.0f});
  const cvc::image &img = m.texture.rgba;
  if (!m.texture || m.uvs.size() != 2 * n)
    return out;
  const int w = img.width(), h = img.height();
  for (std::size_t i = 0; i < n; ++i) {
    const double u = m.uvs[2 * i] - std::floor(m.uvs[2 * i]);
    const double v = m.uvs[2 * i + 1] - std::floor(m.uvs[2 * i + 1]);
    const int x = std::min(w - 1, int(u * w)), y = std::min(h - 1, int((1.0 - v) * h));
    const unsigned char *p = img.data() + (std::size_t(y) * w + x) * 4;
    out[i] = {p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f};
  }
  return out;
}

double brightest(const rgb &c) { return std::max({c[0], c[1], c[2]}); }

// The colour most of the mesh's surface has: a vehicle's paint.
rgb paint_of(const Mesh &m, const std::vector<rgb> &colors) {
  std::map<rgb, double> area;
  const auto at = [&m](std::uint32_t v, int k) { return double(m.positions[3 * std::size_t(v) + k]); };
  for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
    const std::uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
    double u[3], v[3];
    for (int k = 0; k < 3; ++k) {
      u[k] = at(b, k) - at(a, k);
      v[k] = at(c, k) - at(a, k);
    }
    area[colors[a]] += std::hypot(u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                                  u[0] * v[1] - u[1] * v[0]);
  }
  rgb most{1.0f, 1.0f, 1.0f};
  double best = -1.0;
  for (const auto &[color, a] : area)
    if (a > best) {
      best = a;
      most = color;
    }
  return most;
}

// A vertex in the vehicle's paint (any shade of it) is painted in its instance's colour, shaded as
// the picture shades it; any other keeps the picture's colour.
void paint(Mesh &m, const std::vector<rgb> &colors, const rgb &body) {
  const double full = std::max(brightest(body), 1e-6);
  m.colors.clear();
  m.tints.clear();
  for (const rgb &c : colors) {
    const double b = std::max(brightest(c), 1e-6);
    bool painted = true;
    for (int k = 0; k < 3; ++k)
      painted = painted && std::fabs(c[k] / b - body[k] / full) < 0.05;
    const float shade = float(std::min(1.0, b / full));
    for (int k = 0; k < 3; ++k)
      m.colors.push_back(painted ? shade : c[k]);
    m.tints.push_back(painted ? 1.0f : 0.0f);
  }
  m.texture = Picture{}; // all of it is in the vertices now
  m.uvs.clear();
}

std::unique_ptr<VehicleModel> read(cvc_ue_runtime &rt, const VehicleSource &from,
                                   const std::string &chassis, const std::string &wheel,
                                   const std::string &rig_text) {
  ari::vehicle_rig rig = from.rig;
  if (rig.hubs.empty()) {
    ari::Value value;
    std::string why;
    if (!ari::parse_value(rig_text, value, &why) || !ari::parse_vehicle_rig(value, rig, &why))
      throw std::runtime_error(from.rig_file + ": " + why);
  }
  auto m = std::make_unique<VehicleModel>();
  m->chassis = read_part(rt, chassis, from.chassis);
  m->wheel = read_part(rt, wheel, from.wheel);
  std::vector<std::array<double, 3>> hubs = rig.hubs;
  if (rig.y_up) {
    for (Mesh *part : {&m->chassis, &m->wheel}) {
      stand_up(part->positions);
      stand_up(part->normals);
    }
    for (std::array<double, 3> &h : hubs)
      h = {h[2], h[0], h[1]};
  }
  const std::vector<rgb> body = colors_at_vertices(m->chassis);
  const rgb color = paint_of(m->chassis, body);
  paint(m->wheel, colors_at_vertices(m->wheel), color);
  paint(m->chassis, body, color);
  m->paint = color;

  const Box w = box_of(m->wheel.positions); // about its hub
  for (std::size_t i = 0; i < m->wheel.positions.size(); ++i)
    m->wheel.positions[i] = float(m->wheel.positions[i] - w.mid(int(i % 3)));
  m->radius = rig.radius > 0.0 ? rig.radius : 0.5 * std::max(w.size(0), w.size(2));
  if (!(m->radius > 0.0) || hubs.empty())
    throw std::runtime_error(from.wheel + ": a wheel with no size, or a rig with no hubs");
  double high = 0.0;
  for (std::size_t i = 0; i < hubs.size(); ++i) {
    m->hubs.push_back({hubs[i][0], hubs[i][1], hubs[i][2], i < rig.steers.size() && rig.steers[i]});
    high += hubs[i][2] / double(hubs.size());
  }
  m->ground = high - m->radius;
  const Box c = box_of(m->chassis.positions);
  m->length = c.size(0);
  m->width = c.size(1);
  m->height = c.hi[2] - m->ground;
  m->back = c.lo[0];
  m->wheel_mirror = rig.mirror == "none" ? 0 : rig.mirror == "reflect" ? 2 : 1;
  return m;
}

// The hubs' spread and middle along x (k 0) or y (1).
std::pair<double, double> spread(const std::vector<Hub> &hubs, double Hub::*k) {
  double lo = hubs.front().*k, hi = lo;
  for (const Hub &h : hubs) {
    lo = std::min(lo, h.*k);
    hi = std::max(hi, h.*k);
  }
  return {hi - lo, 0.5 * (lo + hi)};
}

} // namespace

VehicleSource humvee_source() {
  VehicleSource s;
  s.uri = "cvcpkg://cy-pca/vehicle-humvee";
  s.subpath = "share/cvc-scenes/shared";
  s.chassis = "humvee/chassis.glb";
  s.wheel = "humvee/wheel.glb";
  s.rig_file = "humvee/rig.json";
  return s;
}

VehicleSource source_of(const ari::vehicle_look &look) {
  VehicleSource s;
  s.uri = look.uri;
  s.subpath = look.subpath;
  s.chassis = look.chassis;
  s.wheel = look.wheel;
  s.rig_file = look.rig_file;
  s.rig = look.rig;
  return s;
}

cvc_ue_vehicle_size own_size(const VehicleModel &m, double length) {
  const double k = m.length > 0.0 && length > 0.0 ? length / m.length : 1.0;
  const auto [wheelbase, x] = spread(m.hubs, &Hub::x);
  const auto [track, y] = spread(m.hubs, &Hub::y);
  cvc_ue_vehicle_size s{};
  s.length = k * m.length;
  s.width = k * m.width;
  s.height = k * (m.height - m.radius); // (the box above its wheels' middles: as libcvc's)
  s.wheelbase = k * wheelbase;
  s.track = k * track;
  s.wheel_radius = k * m.radius;
  s.axle_x = 0.5 * s.wheelbase;
  s.base_z = 0.0;
  return s;
}

std::shared_ptr<FittedVehicle> fit(const VehicleModel &m, const cvc_ue_vehicle_size &size,
                                   std::uint64_t &last_mesh_key) {
  const auto [wheelbase, mid_x] = spread(m.hubs, &Hub::x);
  const auto [track, mid_y] = spread(m.hubs, &Hub::y);
  const double k = size.wheel_radius > 0.0 ? size.wheel_radius / m.radius : 1.0;
  const double scale[3] = {wheelbase > 0.0 && size.wheelbase > 0.0 ? size.wheelbase / wheelbase : k,
                           track > 0.0 && size.track > 0.0 ? size.track / track : k, k};
  const double move[3] = {size.axle_x - scale[0] * mid_x, -scale[1] * mid_y,
                          size.base_z - k * m.ground};
  auto out = std::make_shared<FittedVehicle>();
  out->size = size;
  out->wheel_mirror = m.wheel_mirror;
  out->paint = m.paint;
  out->chassis = m.chassis;
  out->chassis.key = ++last_mesh_key;
  for (std::size_t i = 0; i < out->chassis.positions.size(); ++i)
    out->chassis.positions[i] =
        float(scale[i % 3] * out->chassis.positions[i] + move[i % 3]);
  for (std::size_t i = 0; i + 2 < out->chassis.normals.size(); i += 3) {
    float *n = &out->chassis.normals[i];
    const vec3 u = unit({n[0] / scale[0], n[1] / scale[1], n[2] / scale[2]});
    for (int j = 0; j < 3; ++j)
      n[j] = float(u[j]);
  }
  out->wheel = m.wheel;
  out->wheel.key = ++last_mesh_key;
  for (float &x : out->wheel.positions)
    x = float(k * x);
  for (const Hub &h : m.hubs) {
    const Hub at{scale[0] * h.x + move[0], scale[1] * h.y + move[1], scale[2] * h.z + move[2],
                 h.steers};
    out->hubs.push_back(at);
    out->hub_values.insert(out->hub_values.end(), {at.x, at.y, at.z, at.steers ? 1.0 : 0.0});
  }
  return out;
}

const VehicleModel *VehicleModels::get(const VehicleSource &source) {
  if (source.chassis.empty() || source.wheel.empty())
    return nullptr;
  Entry &e = entries_[source.key()];
  if (e.model || e.failed)
    return e.model.get();
  try {
    if (source.uri.empty()) {
      e.model = read(rt_, source, text_of_file(source.chassis), text_of_file(source.wheel),
                     source.rig.hubs.empty() ? text_of_file(source.rig_file) : std::string());
      return e.model.get();
    }
    if (e.store.empty()) {
      if (over_the_network(source.uri) && !rt_.net)
        return nullptr;
      ari::DataSpec spec;
      spec.uri = source.uri;
      spec.path = source.subpath;
      e.store = rt_.art->data_store()->load(spec);
    }
    const std::string status = ari::data_status(*rt_.app, e.store);
    if (status == "error")
      throw std::runtime_error(
          ari::read_or<std::string>(*rt_.app, e.store + cvc::state::SEPARATOR + "error", ""));
    if (status != "ready")
      return nullptr;
    const auto file = [&](const std::string &name) {
      const ari::DataBytes bytes = ari::data_file(*rt_.app, e.store, name);
      if (!bytes)
        throw std::runtime_error("there is no " + name + " in it");
      return *bytes;
    };
    e.model = read(rt_, source, file(source.chassis), file(source.wheel),
                   source.rig.hubs.empty() ? file(source.rig_file) : std::string());
  } catch (const std::exception &ex) {
    e.failed = true;
    rt_.warn("the vehicle model " + (source.uri.empty() ? source.chassis : source.uri) + ": " +
             ex.what() + "; its vehicles are drawn without it");
  }
  return e.model.get();
}

std::vector<std::string> VehicleModels::waiting() const {
  std::vector<std::string> out;
  for (const auto &[key, e] : entries_)
    if (!e.model && !e.failed && !e.store.empty())
      out.push_back(e.store);
  return out;
}

} // namespace shim
