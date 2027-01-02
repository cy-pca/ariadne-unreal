// A vehicle model in parts (a chassis, one wheel, and the rig that places its copies): read from
// its files or its package, and fitted to a vehicle's size. Internal to the shim.
#pragma once

#include "mesh.h"

#include <cvc/ariadne/world_rules.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

struct cvc_ue_runtime;

namespace shim {

struct Hub {
  double x = 0.0, y = 0.0, z = 0.0;
  bool steers = false;
};

// Where a model in parts is: in the package or directory `uri` (and `subpath` in it), or with no
// uri, files.
struct VehicleSource {
  std::string uri, subpath, chassis, wheel, rig_file;
  cvc::ariadne::vehicle_rig rig; // the document's own, in place of rig_file, when it has hubs
  auto key() const { return std::tie(uri, subpath, chassis, wheel, rig_file); }
};
// The Humvee every nav document draws (cvcpkg.org: cy-pca/vehicle-humvee, CC-BY-4.0).
VehicleSource humvee_source();
// What a document's look names; with no chassis, when it is not in parts.
VehicleSource source_of(const cvc::ariadne::vehicle_look &look);

// A model as its files have it, turned so that x is forward, y left and z up (m).
struct VehicleModel {
  Mesh chassis, wheel; // the wheel about its hub; both with each vertex's colour and tint
  double length = 0.0, width = 0.0, height = 0.0; // the chassis's extent; its top above the ground
  double back = 0.0;                              // its rearmost point's x
  double radius = 0.0;                            // a wheel's
  double ground = 0.0;                            // z of the ground its wheels stand on
  std::vector<Hub> hubs;
  int wheel_mirror = 1; // cvc_ue_look::wheel_mirror
  std::array<float, 3> paint{1.0f, 1.0f, 1.0f};
};

// The model at a vehicle's size, in the vehicle's frame, as cvc_ue_look hands it over.
struct FittedVehicle {
  Mesh chassis, wheel;
  cvc_ue_vehicle_size size{};
  std::vector<Hub> hubs;
  std::vector<double> hub_values; // [4 hubs]: x, y, z, 1 when it steers
  int wheel_mirror = 1;
  std::array<float, 3> paint{1.0f, 1.0f, 1.0f};
  bool own_paint = false; // cvc_ue_look::own_paint
};
// Fitted so that its hubs are the vehicle's wheelbase and track apart about its axles' middle, its
// wheels have the vehicle's radius, and they stand on the vehicle's ground (size.base_z).
std::shared_ptr<FittedVehicle> fit(const VehicleModel &m, const cvc_ue_vehicle_size &size,
                                   std::uint64_t &last_mesh_key);
// The model's own proportions at `length`, its rear axle over the vehicle's origin.
cvc_ue_vehicle_size own_size(const VehicleModel &m, double length);

// The models a runtime has read, each once.
class VehicleModels {
public:
  explicit VehicleModels(cvc_ue_runtime &rt) : rt_(rt) {}
  // The model at `source`, or null: it is on its way (ask again), or it cannot be had (a warning
  // says why, once; none when the network it would come over is off).
  const VehicleModel *get(const VehicleSource &source);
  // The datasets models are still on their way in (the data store's nodes).
  std::vector<std::string> waiting() const;

private:
  struct Entry {
    std::string store; // its package's node in the data store
    std::unique_ptr<VehicleModel> model;
    bool failed = false;
  };
  cvc_ue_runtime &rt_;
  std::map<std::tuple<std::string, std::string, std::string, std::string, std::string>, Entry>
      entries_;
};

} // namespace shim
