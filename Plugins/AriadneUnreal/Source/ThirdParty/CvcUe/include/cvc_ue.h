/*
 * cvc_ue.h: the C ABI of cvc_ue.dll, the shim between Unreal and libcvc's Ariadne runtime.
 *
 * This header is plain C and includes nothing from libcvc, Boost or Jolt: it is the only thing an
 * Unreal translation unit sees of them. The shim itself is C++20 inside (shim/src/cvc_ue.cpp); no
 * exception crosses this boundary. Functions that can fail return CVC_UE_OK (0) or a negative
 * CVC_UE_E_* code, and cvc_ue_last_error() says why.
 *
 * Threading: one runtime is driven from one thread (Unreal's game thread). Separate runtimes may
 * run on separate threads.
 *
 * API v1 (B1): a runtime loads an Ariadne .ari document, runs it a frame at a time (cvc_ue_tick in
 * real time, cvc_ue_step at a fixed rate) and hands its scene to the host as what changed since the
 * last frame (cvc_ue_drain): nodes with their transforms, meshes, materials and instances, the
 * lights, and the viewers' cameras. The UI op list comes later.
 *
 * Versions: CVC_UE_API_VERSION goes up when an existing declaration changes meaning. A struct grows
 * only at its end, and carries struct_size, so a caller and a DLL of the same API version may differ
 * in how many fields they know: read a field only when struct_size covers it.
 *
 * The scene's frame is libcvc's: right-handed, metres, +z up; matrices are row-major and act on
 * column vectors (the translation is [3], [7], [11]); triangles are wound counter-clockwise seen
 * from outside. Colours are display values, 0..1, as the document gives them (not linear light).
 */
#ifndef CVC_UE_H
#define CVC_UE_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#if defined(CVC_UE_BUILDING)
#define CVC_UE_API __declspec(dllexport)
#else
#define CVC_UE_API __declspec(dllimport)
#endif
#else
#define CVC_UE_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define CVC_UE_API_VERSION 1u

enum {
  CVC_UE_OK = 0,
  CVC_UE_E_ARG = -1,     /* a null or bad argument */
  CVC_UE_E_STATE = -2,   /* not now: no document loaded, say */
  CVC_UE_E_LOAD = -3,    /* the document did not load (cvc_ue_last_error says why) */
  CVC_UE_E_NET = -4,     /* the network could not be turned on */
  CVC_UE_E_RUNTIME = -5, /* libcvc threw; the message is in cvc_ue_last_error */
  CVC_UE_E_TRUNCATED = -6
};

/* Message levels passed to a log callback. */
enum { CVC_UE_LOG_INFO = 0, CVC_UE_LOG_WARNING = 1, CVC_UE_LOG_ERROR = 2 };

typedef struct cvc_ue_runtime cvc_ue_runtime; /* opaque */

/* What a loaded document's scene holds, and how far it has run. Set struct_size to
 * sizeof(cvc_ue_report) before calling cvc_ue_get_report: fields past the size the caller knows
 * are not written, so an older caller keeps working with a newer shim. */
typedef struct cvc_ue_report {
  uint32_t struct_size;
  int32_t loaded;          /* 1 once a document has loaded */
  uint64_t frames;         /* frames stepped since the load */
  uint64_t world_tick;     /* the world's physics tick (0 when no world runs here) */
  int32_t scene_nodes;     /* every node of the document's scene:, nested ones included */
  int32_t scene_top_nodes; /* the scene's top-level nodes */
  int32_t custom_nodes;    /* nodes of a type the document declares in customs: (nav_swarm, ...) */
  int32_t lights;          /* the scene's lights: entries */
  int32_t cameras;         /* its named cameras: entries */
  int32_t extra_scenes;    /* the document's scenes: entries (each a scene of its own) */
  int32_t data_entries;    /* its data: entries */
  int32_t data_ready;      /* of those, the ones that finished loading */
  int32_t world_running;   /* 1 when the scene's world (physics, vehicles) runs here */
  int32_t world_bodies;    /* bodies in that world */
  int32_t world_vehicles;  /* vehicles (entities) in that world */
  int32_t warnings;        /* warnings since the load */
  /* v1: the mirrored scene as it is now (what cvc_ue_drain has handed over or is about to). */
  int32_t mirror_nodes;          /* every node, of any kind */
  int32_t mirror_groups;
  int32_t mirror_meshes;
  int32_t mirror_instance_nodes;
  int32_t mirror_line_nodes;
  int32_t mirror_point_nodes;
  int32_t mirror_cameras;        /* viewers with a camera (main, ...) */
  uint64_t mirror_triangles;     /* in the mesh nodes (not times instances) */
  uint64_t mirror_instances;     /* over every instances node */
} cvc_ue_report;

/* The API version this DLL implements (CVC_UE_API_VERSION when it was built). */
CVC_UE_API uint32_t cvc_ue_api_version(void);
/* The libcvc version the shim was built against, e.g. "4.0.23". Static storage. */
CVC_UE_API const char *cvc_ue_libcvc_version(void);

/* A runtime: a cvc::app and an Ariadne AppRuntime binding documents under `prefix` ("ui" when
 * null or empty). Null on failure; cvc_ue_last_error(NULL) says why. */
CVC_UE_API cvc_ue_runtime *cvc_ue_create(const char *prefix);
CVC_UE_API void cvc_ue_destroy(cvc_ue_runtime *rt);

/* The last error on `rt` (or, with NULL, the last cvc_ue_create failure on this thread). Valid
 * until the next call on the same runtime. Never null. */
CVC_UE_API const char *cvc_ue_last_error(const cvc_ue_runtime *rt);

/* Receive the runtime's warnings and the document's (print ...) output as they happen. The
 * callback runs on the thread that drives the runtime. Null `cb` turns it off. */
typedef void (*cvc_ue_log_fn)(void *user, int32_t level, const char *message);
CVC_UE_API int32_t cvc_ue_set_log_callback(cvc_ue_runtime *rt, cvc_ue_log_fn cb, void *user);

/* Setup, before cvc_ue_load. */
/* Another directory cvc:// imports are searched in (beside the one next to libcvc). */
CVC_UE_API int32_t cvc_ue_add_component_path(cvc_ue_runtime *rt, const char *dir);
/* Turn the network on for this runtime's documents, allowing the origins in `allow`, separated by
 * commas or whitespace (e.g. "https://cvcpkg.org"). cvcpkg:// data needs it the first time; later
 * runs read the local cache. */
CVC_UE_API int32_t cvc_ue_enable_net(cvc_ue_runtime *rt, const char *allow);
/* The document's command line (its args: block), e.g. {"--agents", "12"}. */
CVC_UE_API int32_t cvc_ue_set_args(cvc_ue_runtime *rt, int32_t argc, const char *const *argv);

/* Load an .ari document (a file path, or a cvc:// URI), in place of the one before. Its clock then
 * runs only as cvc_ue_tick and cvc_ue_step move it. */
CVC_UE_API int32_t cvc_ue_load(cvc_ue_runtime *rt, const char *path);

/* Load every data: entry the document names (a lazy one too) and wait up to `timeout_seconds` for
 * them, for its swarms to be built from them and for its vehicles' models; no time passes in the
 * document meanwhile.
 * Returns how many entries are ready (>= 0), or an error. Without it they turn up as frames run. */
CVC_UE_API int32_t cvc_ue_fetch_data(cvc_ue_runtime *rt, double timeout_seconds);

/* Run one frame in which `dt_seconds` of wall time pass (a host's frame time): the document's
 * programs, its clock (at the speed the document runs it, unless it is paused), its world, its
 * swarms, and the cameras. 0 is a frame in which no time passes; negative is an error.
 *
 * A swarm's navigator runs on a thread of its own, in steps that fall where they may among a
 * host's frames. A tick shows its vehicles between two of them, a step or so behind the newest, so
 * that they move evenly; cvc_ue_step, and a tick of 0, show them where the newest step has them. */
CVC_UE_API int32_t cvc_ue_tick(cvc_ue_runtime *rt, double dt_seconds);

/* Run `frames` frames of 1/30 s each, whatever the real time (arigl's snapshots step the same). */
CVC_UE_API int32_t cvc_ue_step(cvc_ue_runtime *rt, uint32_t frames);

/* A viewer's width / height ("main" when `viewer` is null), for its map and slice views' fit. */
CVC_UE_API int32_t cvc_ue_set_aspect(cvc_ue_runtime *rt, const char *viewer, double aspect);

/* Read or write one key of the document's state (sim.paused, viewers.main.camera.mode, ...), as a
 * widget bound to it would. cvc_ue_state_get writes at most `cap` bytes including the terminating
 * NUL and returns the value's full length, 0 when the key is unset, or a negative error. */
CVC_UE_API int64_t cvc_ue_state_get(cvc_ue_runtime *rt, const char *key, char *buf, size_t cap);
CVC_UE_API int32_t cvc_ue_state_set(cvc_ue_runtime *rt, const char *key, const char *value);

/* ---- the scene ----------------------------------------------------------------------------- */

typedef struct cvc_ue_light {
  uint32_t struct_size;
  int32_t kind;       /* CVC_UE_LIGHT_* */
  int32_t role;       /* CVC_UE_LIGHT_ROLE_*: what the document's rig uses it for */
  int32_t casts_shadow;
  float position[3];  /* spot and point lights: where it is */
  float direction[3]; /* the unit vector its light travels along */
  float color[3];
  float intensity;    /* the document's: about 1 for a key light */
  float cone_deg;     /* spot: half its opening angle */
} cvc_ue_light;
enum { CVC_UE_LIGHT_DIRECTIONAL = 0, CVC_UE_LIGHT_SPOT = 1, CVC_UE_LIGHT_POINT = 2 };
enum {
  CVC_UE_LIGHT_ROLE_NONE = 0, /* a light of its own, not a rig's */
  CVC_UE_LIGHT_ROLE_KEY = 1,  /* the main light: the sun of a rig with sun: true */
  CVC_UE_LIGHT_ROLE_FILL = 2, /* shadowless, opposite the key */
  CVC_UE_LIGHT_ROLE_BACK = 3,
  CVC_UE_LIGHT_ROLE_WASH = 4,       /* shadowless, from overhead */
  CVC_UE_LIGHT_ROLE_ENVIRONMENT = 5 /* shadowless, from straight above, over everything */
};

/* The scene's stage, as its document declares it. A rig: is given as the lights it places. */
typedef struct cvc_ue_stage {
  uint32_t struct_size;
  int32_t light_count;
  const cvc_ue_light *lights;
  float ambient;          /* the rig's ambient: how lit the shadowed sides are, 0..1; < 0: unset */
  int32_t has_background; /* the view's background: one colour, or a vertical gradient */
  float background_top[3];
  float background_bottom[3];
  int32_t shadows;         /* 1: the lights that cast shadows do */
  double shadow_radius;    /* how far from what the camera looks at shadows matter, m; 0 unset */
  int32_t has_environment; /* the light from all round: straight up, the horizon, straight down */
  float environment_sky[3];
  float environment_horizon[3];
  float environment_ground[3];
  /* The view tags the main view shows and hides (main_view:). With `main_show` empty, everything
   * but `main_hide`; an untagged node is always shown. */
  int32_t main_show_count;
  const char *const *main_show;
  int32_t main_hide_count;
  const char *const *main_hide;
} cvc_ue_stage;

/* A viewer's camera, as its viewers.<viewer>.camera keys have it now. */
typedef struct cvc_ue_camera {
  uint32_t struct_size;
  int32_t mode; /* 0 orbit, 1 fly, 2 track, 3 map, 4 slice */
  const char *viewer; /* "main", or another's */
  double eye[3], focal[3], up[3];
  double fov_deg;        /* vertical; 30 (libcvc's own) when the document sets none */
  int32_t parallel;      /* 1: a parallel projection, `parallel_scale` its half-height (m) */
  double parallel_scale;
  double clip_near, clip_far; /* 0, 0: the renderer's own */
} cvc_ue_camera;

/* A picture, RGBA, row 0 its top. `key` names its contents: the same key is the same picture. */
typedef struct cvc_ue_image {
  uint32_t struct_size;
  int32_t width, height; /* 0: none */
  uint64_t key;
  const uint8_t *rgba; /* [4 width height] */
} cvc_ue_image;

/* Triangles in a node's frame. `key` names the buffers (not the texture): the same key as the node's
 * mesh before is the same buffers, and only its texture is new (a swarm's fog, painted as it goes). */
typedef struct cvc_ue_mesh {
  uint32_t struct_size;
  uint32_t vertex_count;
  uint32_t index_count; /* 3 a triangle */
  uint64_t key;
  const float *positions; /* [3 vertex_count] */
  const float *normals;   /* [3 vertex_count], unit */
  const float *colors;    /* [3 vertex_count]; null: none */
  const float *uvs;       /* [2 vertex_count], (0, 0) the picture's bottom-left; null: none */
  const uint32_t *indices;
  cvc_ue_image texture;
  /* Where it came from, when the document names a file or an asset; "" otherwise. */
  const char *uri;
  const char *subpath;
  /* [vertex_count] how much of an instance's colour each vertex takes: 1, painted in it (its own
   * colour then only shades it); 0, its own colour (a tyre, a lamp). Null: 1 for every one. */
  const float *tints;
} cvc_ue_mesh;

typedef struct cvc_ue_material {
  uint32_t struct_size;
  float color[3];
  int32_t vertex_colors; /* 1: each vertex's (or instance's) own colour, where it has one */
  float opacity;         /* < 1: translucent, unless `opaque` */
  int32_t opaque;
  float ambient, diffuse, specular, specular_power; /* Phong, as libcvc's renderer lights it */
  int32_t pbr;                                      /* 1: the document gives these */
  float metallic, roughness;
  float emissive[3];
  float coat, coat_roughness;
  int32_t lit;          /* 0: flat, never shaded */
  int32_t casts_shadow; /* every surface receives shadows */
  const char *texture;  /* a file or URI the renderer reads; "" none */
  const char *shader;   /* a named preset (terrain_bump); "" none */
  double depth_offset;  /* > 0: drawn over what is coplanar with it */
} cvc_ue_material;

/* What every instance of an instances node looks like. */
enum {
  CVC_UE_LOOK_MESH = 0,   /* `mesh`, in each instance's frame */
  CVC_UE_LOOK_VEHICLE = 1 /* a vehicle `size` big (its model: `chassis`, `wheel`, ...) */
};
typedef struct cvc_ue_vehicle_size { /* metres; the vehicle faces +x */
  double length, width, height;      /* the chassis box */
  double wheelbase, track, wheel_radius;
  double axle_x; /* the axles' middle, ahead of the chassis box's centre */
  double base_z; /* the model's base below the instance's origin (<= 0) */
} cvc_ue_vehicle_size;
typedef struct cvc_ue_look {
  uint32_t struct_size;
  int32_t kind;            /* CVC_UE_LOOK_* */
  const char *name;        /* the document's name for it (humvee, arrow, ...) */
  const cvc_ue_mesh *mesh; /* LOOK_MESH; null when it could not be read */
  cvc_ue_vehicle_size size;
  /* LOOK_VEHICLE: where its model is: a package or directory (`uri`, and `subpath` in it) and the
   * files there, in parts (chassis, wheel, rig_file) or in one (path). Any may be "". */
  const char *uri, *subpath, *path, *chassis, *wheel, *rig_file;
  /* LOOK_VEHICLE: that model in parts, read and fitted to `size`, in the instance's frame. Null
   * until it is here (then the look comes again, CVC_UE_DIRTY_LOOK) and when it never is: the
   * network is off, or there is no model. Stand a box `size` big in its place. */
  const cvc_ue_mesh *chassis_mesh;
  /* One wheel about its hub, its axle along y, rolling toward +x. Wheel w of an instance (its six
   * values x, y, z, steer, spin, down) is drawn at
   *   pose T(x, y, z) Rz(steer) Ry(spin) M,
   * M being the identity, but for a wheel on the right (y < 0) what wheel_mirror says. */
  const cvc_ue_mesh *wheel_mesh;
  int32_t wheel_mirror; /* 0 none; 1 half a turn about +z; 2 mirrored in y */
  /* Where the wheels go when the instances have none of their own: x, y, z, and 1 when it steers. */
  uint32_t hub_count;
  const double *hubs; /* [4 hub_count] */
  /* The model's own paint (the colour its chassis's tinted vertices stand for). own_paint 1: the
   * document leaves the model its own colours, and libcvc's renderer then draws the few vehicles
   * nearest the camera in them and the rest in their instance's; 0: every one in its instance's. */
  float paint[3];
  int32_t own_paint;
} cvc_ue_look;

typedef struct cvc_ue_instances {
  uint32_t struct_size;
  uint32_t count;
  const cvc_ue_look *look; /* null unless CVC_UE_DIRTY_LOOK (or ADDED) is set */
  const double *poses;     /* [16 count] each instance's frame in the node's, row-major */
  const float *colors;     /* [3 count]; null: the material's */
  const float *colors2;    /* [3 count] a second colour (a vehicle's trim); null: none */
  const uint8_t *hidden;   /* [count] 1: not drawn; null: every one is */
  const uint64_t *ids;     /* [count] each instance's entity; null: none */
  uint32_t wheels_per;     /* wheels an instance, 0 when its plant has none */
  const double *wheels; /* [6 count wheels_per] in the instance's frame: x, y, z of the wheel's
                         * centre, steer (rad about +z), spin (rad about its axle, +y), 1 when it
                         * touches the ground */
  /* Whose wheels those are: 0, libcvc's (the vehicle's plant: Jolt's, a four-wheel model's); 1, the
   * shim's. libcvc gives a swarm's vehicles no wheels, and never steers those of a fleet on nav's
   * own bicycle (plant: kinematic), so once the model is here the shim steers and rolls these by
   * how each vehicle moves: as wheels that do not slip do on the way it goes. */
  int32_t wheels_derived;
} cvc_ue_instances;

typedef struct cvc_ue_lines {
  uint32_t struct_size;
  uint32_t point_count;
  uint32_t segment_count;
  const float *points;      /* [3 point_count] in the node's frame */
  const float *colors;      /* [3 point_count]; null: the material's */
  const uint32_t *segments; /* [2 segment_count] pairs of points */
  double width;             /* pixels */
  int32_t tubes;            /* 1: lit tubes `width` pixels across, not flat lines */
} cvc_ue_lines;

typedef struct cvc_ue_points {
  uint32_t struct_size;
  uint32_t count;
  int32_t glyph;         /* 0 a flat pentagon, 1 a flat disc in a dark ring */
  double size;           /* its radius, m */
  const float *points;   /* [3 count] in the node's frame */
  const float *colors;   /* [3 count]; null: the material's */
  const float *headings; /* [count] rad about +z; null: none */
} cvc_ue_points;

enum {
  CVC_UE_NODE_GROUP = 0, /* children and a transform, nothing drawn of its own */
  CVC_UE_NODE_MESH = 1,
  CVC_UE_NODE_INSTANCES = 2,
  CVC_UE_NODE_LINES = 3,
  CVC_UE_NODE_POINTS = 4
};
/* What changed on a node since the last drain. */
enum {
  CVC_UE_DIRTY_ADDED = 1 << 0, /* new: everything below is given */
  CVC_UE_DIRTY_TRANSFORM = 1 << 1,
  CVC_UE_DIRTY_VISIBLE = 1 << 2,
  CVC_UE_DIRTY_MATERIAL = 1 << 3,
  CVC_UE_DIRTY_GEOMETRY = 1 << 4,  /* mesh (its texture too) */
  CVC_UE_DIRTY_INSTANCES = 1 << 5, /* the instances' poses, and their count */
  CVC_UE_DIRTY_COLORS = 1 << 6,    /* the instances' colours or hidden flags */
  CVC_UE_DIRTY_WHEELS = 1 << 7,
  CVC_UE_DIRTY_LOOK = 1 << 8,
  CVC_UE_DIRTY_LINES = 1 << 9,
  CVC_UE_DIRTY_POINTS = 1 << 10,
  CVC_UE_DIRTY_TAGS = 1 << 11
};

/* A node of the scene. The pointers to what it draws are null unless what they hold changed: `mesh`
 * with GEOMETRY, `instances` with INSTANCES, COLORS, WHEELS or LOOK, `lines` with LINES, `points`
 * with POINTS, each also with ADDED on a node of that kind. */
typedef struct cvc_ue_node {
  uint32_t struct_size;
  int32_t kind; /* CVC_UE_NODE_* */
  uint64_t id;  /* never 0, never used again */
  uint64_t parent; /* 0: a top-level node */
  const char *name;
  const char *type; /* the document's: geometry, nav_swarm, generated_world, ... */
  double local[16]; /* its frame in its parent's */
  int32_t visible;  /* its own: a hidden parent hides it too */
  int32_t tag_count; /* its view tags; a parent's hold for it too */
  const char *const *tags;
  const cvc_ue_material *material; /* always given */
  const cvc_ue_mesh *mesh;
  const cvc_ue_instances *instances;
  const cvc_ue_lines *lines;
  const cvc_ue_points *points;
} cvc_ue_node;

/* What cvc_ue_drain calls. Every pointer passed is valid only during the call. A null function is
 * skipped. Set struct_size to sizeof(cvc_ue_visitor). */
typedef struct cvc_ue_visitor {
  uint32_t struct_size;
  void *user;
  void (*stage)(void *user, const cvc_ue_stage *stage);
  void (*removed)(void *user, uint64_t id, const char *name);
  void (*changed)(void *user, const cvc_ue_node *node, uint32_t what); /* CVC_UE_DIRTY_* bits */
  void (*camera)(void *user, const cvc_ue_camera *camera);
} cvc_ue_visitor;

/* Hand the visitor what changed since the last drain, each change once: the stage, the nodes gone
 * (children before their parent), the nodes added or changed (parents before children), then the
 * cameras that moved. Call it after each cvc_ue_tick. The visitor must not call back into this
 * runtime, and nothing may be thrown through it. Returns how many calls it made, or an error. */
CVC_UE_API int64_t cvc_ue_drain(cvc_ue_runtime *rt, const cvc_ue_visitor *visitor);

/* The report, into `out` (out->struct_size set by the caller). */
CVC_UE_API int32_t cvc_ue_get_report(cvc_ue_runtime *rt, cvc_ue_report *out);

/* The report as text (counts, node types, data entries and their status, recent warnings), one
 * item a line. Writes at most `cap` bytes including the terminating NUL (nothing when `buf` is
 * null) and returns the full length without the NUL, or a negative error. */
CVC_UE_API int64_t cvc_ue_report_text(cvc_ue_runtime *rt, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* CVC_UE_H */
