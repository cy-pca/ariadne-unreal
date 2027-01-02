#include "mesh.h"

#include <cmath>
#include <cstring>

namespace shim {

namespace {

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

} // namespace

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

vec3 unit(vec3 v) {
  const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (!(l > 1e-300))
    return {0.0, 0.0, 0.0};
  return {v[0] / l, v[1] / l, v[2] / l};
}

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

} // namespace shim
