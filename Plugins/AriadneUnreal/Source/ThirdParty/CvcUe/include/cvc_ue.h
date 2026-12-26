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
 * API v0 (B0): create a runtime, load an Ariadne .ari document, step it headless, and report what
 * its scene holds. Later versions add the mirrored scene and the UI op list; the version number
 * goes up when an existing declaration changes.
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

#define CVC_UE_API_VERSION 0u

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

/* Load an .ari document (a file path, or a cvc:// URI). Its world is paused: it runs only the
 * steps cvc_ue_step asks for. */
CVC_UE_API int32_t cvc_ue_load(cvc_ue_runtime *rt, const char *path);

/* Load every data: entry the document names (a lazy one too) and wait up to `timeout_seconds` for
 * them. Returns how many are ready (>= 0), or an error. */
CVC_UE_API int32_t cvc_ue_fetch_data(cvc_ue_runtime *rt, double timeout_seconds);

/* Run `frames` frames: each steps the world one quantum and drains the runtime once. */
CVC_UE_API int32_t cvc_ue_step(cvc_ue_runtime *rt, uint32_t frames);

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
