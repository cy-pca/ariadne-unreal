// The buffers cvc_ue_drain hands over (cvc_ue_mesh, cvc_ue_image), made from libcvc's geometry and
// pictures. Internal to the shim.
#pragma once

#include "cvc_ue.h"

#include <cvc/geometry/geometry.h>
#include <cvc/image/image.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace shim {

// One of cvc_ue.h's structs, empty, its struct_size set.
template <class T> T sized() {
  T t{};
  t.struct_size = static_cast<uint32_t>(sizeof(T));
  return t;
}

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

// `img` as a picture, its key from its pixels.
Picture picture_of(const cvc::image &img);

struct Mesh {
  std::uint64_t key = 0;
  std::vector<float> positions, normals, colors, uvs, tints;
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
    v.tints = tints.empty() ? nullptr : tints.data();
    return v;
  }
};

using vec3 = std::array<double, 3>;
vec3 unit(vec3 v);

// `g`'s triangles (its quads as two each), with its colours and UVs where it has them. A mesh with
// no normals gets each vertex's as the mean of its faces', as cvcGL gives it one
// (GeometryNode::ensureNormals).
Mesh mesh_of(const cvc::geometry &g);

} // namespace shim
