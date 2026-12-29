/* cvc_ue_report: load an Ariadne document through cvc_ue.dll, run it headless, drain its scene each
 * frame as a renderer would, and print the report and what the drain gave.
 *
 * Written in C on purpose: it sees only cvc_ue.h, as the Unreal plugin does. It keeps the scene's
 * nodes as the drain hands them over and fails when the drain breaks a promise of cvc_ue.h's: a
 * child before its parent, a removal of a node it was never given, a buffer that is missing or
 * indexes past its end, a value that is not finite, a change handed over twice.
 *
 *   cvc_ue_report [options] DOCUMENT.ari [-- DOCUMENT ARGS...]
 *     --net-allow ORIGIN      turn the network on for ORIGIN (repeatable), e.g. https://cvcpkg.org
 *     --frames N              frames to step after the load (default 120)
 *     --fetch-timeout S       seconds to wait for the document's data: entries (default 600;
 *                             0 skips fetching)
 *     --components DIR        another cvc:// search directory
 *     --expect-nodes N        fail unless the scene has at least N nodes
 *     --expect-data-ready N   fail unless at least N data: entries are ready
 *     --expect-vehicles N     fail unless the world runs at least N vehicles
 *     --expect-ticks N        fail unless the world's physics tick reached at least N
 *     --set KEY=VALUE         write a key of the document's state after the load (repeatable)
 *     --expect-triangles N    fail unless the drained meshes hold at least N triangles
 *     --expect-instances N    fail unless the drained instances nodes hold at least N instances
 *     --expect-moving N       fail unless at least N of them moved after they were added
 *     --expect-lights N       fail unless the stage has at least N lights
 *     --expect-mesh NAME      fail unless a mesh node NAME has triangles (repeatable)
 *     --expect-textured NAME  fail unless a mesh node NAME has a texture and UVs (repeatable)
 *     --quiet                 do not echo the runtime's log as it happens
 */
#include "cvc_ue.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_quiet = 0;

static void on_log(void *user, int32_t level, const char *message) {
  (void)user;
  if (g_quiet && level == CVC_UE_LOG_INFO)
    return;
  fprintf(stderr, "[%s] %s\n",
          level == CVC_UE_LOG_ERROR ? "error" : level == CVC_UE_LOG_WARNING ? "warn" : "info",
          message);
}

/* ---- the scene, as the drain hands it over ---- */

typedef struct node {
  uint64_t id, parent;
  int32_t kind;
  char name[96];
  uint32_t triangles, instances;
  int textured;
  int moved; /* the instances that moved since the node was added, the most in one frame */
  double *poses;
} node;

typedef struct scene {
  node *nodes;
  size_t count, cap;
  int stages, lights, cameras;
  int main_camera;
  cvc_ue_camera camera; /* the main one (its strings are gone) */
  int broken;           /* promises broken: each printed, the first few */
} scene;

static void broken(scene *s, const char *what, const char *name) {
  if (++s->broken <= 10)
    fprintf(stderr, "FAIL: drain: %s: %s\n", name && *name ? name : "(scene)", what);
}

static node *find_node(scene *s, uint64_t id) {
  size_t i;
  for (i = 0; i < s->count; ++i)
    if (s->nodes[i].id == id)
      return &s->nodes[i];
  return NULL;
}

static int finite_f(const float *v, size_t n) {
  size_t i;
  for (i = 0; i < n; ++i)
    if (!isfinite(v[i]))
      return 0;
  return 1;
}

static int finite_d(const double *v, size_t n) {
  size_t i;
  for (i = 0; i < n; ++i)
    if (!isfinite(v[i]))
      return 0;
  return 1;
}

static void on_stage(void *user, const cvc_ue_stage *stage) {
  scene *s = (scene *)user;
  int32_t i;
  ++s->stages;
  s->lights = stage->light_count;
  for (i = 0; i < stage->light_count; ++i) {
    const cvc_ue_light *l = &stage->lights[i];
    const double len = sqrt(l->direction[0] * l->direction[0] + l->direction[1] * l->direction[1] +
                            l->direction[2] * l->direction[2]);
    if (!(fabs(len - 1.0) < 1e-4) || !finite_f(l->position, 3) || !(l->intensity > 0.0f))
      broken(s, "a light with no direction or intensity", "stage");
  }
}

static void on_removed(void *user, uint64_t id, const char *name) {
  scene *s = (scene *)user;
  node *n = find_node(s, id);
  size_t i;
  if (!n) {
    broken(s, "removed, but never added", name);
    return;
  }
  for (i = 0; i < s->count; ++i)
    if (s->nodes[i].parent == id)
      broken(s, "removed before its child", name);
  free(n->poses);
  *n = s->nodes[--s->count];
}

static void on_mesh(scene *s, node *n, const cvc_ue_mesh *m) {
  uint32_t i;
  if ((m->vertex_count && (!m->positions || !m->normals)) || (m->index_count && !m->indices) ||
      m->index_count % 3) {
    broken(s, "a mesh with buffers missing", n->name);
    return;
  }
  for (i = 0; i < m->index_count; ++i)
    if (m->indices[i] >= m->vertex_count) {
      broken(s, "a mesh index past its vertices", n->name);
      break;
    }
  if (!finite_f(m->positions, 3 * (size_t)m->vertex_count) ||
      !finite_f(m->normals, 3 * (size_t)m->vertex_count) ||
      (m->uvs && !finite_f(m->uvs, 2 * (size_t)m->vertex_count)) ||
      (m->colors && !finite_f(m->colors, 3 * (size_t)m->vertex_count)))
    broken(s, "a mesh value that is not finite", n->name);
  if (m->texture.width > 0 && (!m->texture.rgba || !m->texture.key))
    broken(s, "a texture with no pixels or key", n->name);
  n->triangles = m->index_count / 3;
  n->textured = m->texture.width > 0 && m->texture.height > 0 && m->uvs != NULL;
}

static void on_instances(scene *s, node *n, const cvc_ue_instances *in, uint32_t what) {
  int moved = 0;
  uint32_t i;
  if ((what & (CVC_UE_DIRTY_ADDED | CVC_UE_DIRTY_LOOK)) && !in->look)
    broken(s, "instances with a new look and none given", n->name);
  if (in->count && !in->poses) {
    broken(s, "instances with no poses", n->name);
    return;
  }
  if (!finite_d(in->poses, 16 * (size_t)in->count) ||
      (in->wheels && !finite_d(in->wheels, 6 * (size_t)in->count * in->wheels_per)))
    broken(s, "an instance value that is not finite", n->name);
  if (n->poses && n->instances == in->count) {
    for (i = 0; i < in->count; ++i)
      moved += memcmp(n->poses + 16 * (size_t)i, in->poses + 16 * (size_t)i, 128) != 0;
  } else {
    free(n->poses);
    n->poses = (double *)malloc(128 * ((size_t)in->count + 1));
  }
  if (n->poses && in->count)
    memcpy(n->poses, in->poses, 128 * (size_t)in->count);
  n->instances = in->count;
  if (moved > n->moved)
    n->moved = moved;
}

static void on_changed(void *user, const cvc_ue_node *v, uint32_t what) {
  scene *s = (scene *)user;
  node *n = find_node(s, v->id);
  if (what & CVC_UE_DIRTY_ADDED) {
    if (n || v->id == 0) {
      broken(s, "added twice", v->name);
      return;
    }
    if (v->parent && !find_node(s, v->parent))
      broken(s, "added before its parent", v->name);
    if (s->count == s->cap) {
      s->cap = s->cap ? 2 * s->cap : 256;
      s->nodes = (node *)realloc(s->nodes, s->cap * sizeof(node));
      if (!s->nodes)
        exit(3);
    }
    n = &s->nodes[s->count++];
    memset(n, 0, sizeof(*n));
    n->id = v->id;
    n->parent = v->parent;
    n->kind = v->kind;
    snprintf(n->name, sizeof(n->name), "%s", v->name);
    if ((v->kind == CVC_UE_NODE_MESH && !v->mesh) ||
        (v->kind == CVC_UE_NODE_INSTANCES && !v->instances) ||
        (v->kind == CVC_UE_NODE_LINES && !v->lines) || (v->kind == CVC_UE_NODE_POINTS && !v->points))
      broken(s, "added without what it draws", v->name);
  } else if (!n) {
    broken(s, "changed, but never added", v->name);
    return;
  }
  if (!v->material)
    broken(s, "no material", v->name);
  if (!finite_d(v->local, 16))
    broken(s, "a transform that is not finite", v->name);
  if ((what & CVC_UE_DIRTY_GEOMETRY) && v->kind == CVC_UE_NODE_MESH && !v->mesh)
    broken(s, "new geometry and no mesh", v->name);
  if (v->mesh)
    on_mesh(s, n, v->mesh);
  if (v->instances)
    on_instances(s, n, v->instances, what);
  if (v->lines) {
    uint32_t i;
    for (i = 0; i < 2 * v->lines->segment_count; ++i)
      if (v->lines->segments[i] >= v->lines->point_count) {
        broken(s, "a line index past its points", v->name);
        break;
      }
    if (!finite_f(v->lines->points, 3 * (size_t)v->lines->point_count))
      broken(s, "a line point that is not finite", v->name);
  }
  if (v->points && !finite_f(v->points->points, 3 * (size_t)v->points->count))
    broken(s, "a point that is not finite", v->name);
}

static void on_camera(void *user, const cvc_ue_camera *c) {
  scene *s = (scene *)user;
  ++s->cameras;
  if (!finite_d(c->eye, 3) || !finite_d(c->focal, 3) || !finite_d(c->up, 3) ||
      (c->eye[0] == c->focal[0] && c->eye[1] == c->focal[1] && c->eye[2] == c->focal[2]))
    broken(s, "a camera that looks nowhere", c->viewer);
  if (strcmp(c->viewer, "main") == 0) {
    s->main_camera = 1;
    s->camera = *c;
  }
}

static int has_mesh(const scene *s, const char *name, int textured) {
  size_t i;
  for (i = 0; i < s->count; ++i)
    if (strcmp(s->nodes[i].name, name) == 0 && s->nodes[i].triangles > 0 &&
        (!textured || s->nodes[i].textured))
      return 1;
  return 0;
}

#define MAX_NAMES 16

/* The calls a host makes besides loading, stepping and draining, on a loaded document. */
static int check_calls(cvc_ue_runtime *rt) {
  char buf[8];
  int bad = 0;
#define CHECK(what)                                                                                \
  if (!(what)) {                                                                                   \
    fprintf(stderr, "FAIL: %s (%s)\n", #what, cvc_ue_last_error(rt));                              \
    bad = 1;                                                                                       \
  }
  CHECK(cvc_ue_state_get(rt, "cvc_ue_test.word", buf, sizeof(buf)) == 0 && buf[0] == '\0')
  CHECK(cvc_ue_state_set(rt, "cvc_ue_test.word", "twelve chars") == CVC_UE_OK)
  /* All of its length, and as much of it as fits. */
  CHECK(cvc_ue_state_get(rt, "cvc_ue_test.word", buf, sizeof(buf)) == 12 &&
        strcmp(buf, "twelve ") == 0)
  CHECK(cvc_ue_state_get(rt, "cvc_ue_test.word", NULL, 0) == 12)
  CHECK(cvc_ue_state_get(rt, "", buf, sizeof(buf)) == CVC_UE_E_ARG)
  CHECK(cvc_ue_set_aspect(rt, NULL, 16.0 / 9.0) == CVC_UE_OK)
  CHECK(cvc_ue_set_aspect(rt, "main", -1.0) == CVC_UE_E_ARG)
  CHECK(cvc_ue_tick(rt, 0.0) == CVC_UE_OK)
  CHECK(cvc_ue_tick(rt, 1.0 / 60.0) == CVC_UE_OK)
  CHECK(cvc_ue_tick(rt, -1.0) == CVC_UE_E_ARG)
  CHECK(cvc_ue_drain(rt, NULL) == CVC_UE_E_ARG)
#undef CHECK
  return bad;
}

static int usage(void) {
  fprintf(stderr, "usage: cvc_ue_report [--net-allow ORIGIN] [--frames N] [--fetch-timeout S]\n"
                  "                     [--components DIR] [--expect-nodes N]\n"
                  "                     [--expect-data-ready N] [--expect-vehicles N]\n"
                  "                     [--expect-ticks N] [--set KEY=VALUE]\n"
                  "                     [--expect-triangles N] [--expect-instances N]\n"
                  "                     [--expect-moving N] [--expect-lights N]\n"
                  "                     [--expect-mesh NAME] [--expect-textured NAME]\n"
                  "                     [--quiet] DOCUMENT [-- ARGS...]\n");
  return 2;
}

int main(int argc, char **argv) {
  char allow[1024] = "";
  const char *components = NULL;
  const char *document = NULL;
  long frames = 120;
  double fetch_timeout = 600.0;
  long expect_nodes = -1, expect_ready = -1, expect_vehicles = -1, expect_ticks = -1;
  int doc_argc = 0;
  const char *const *doc_argv = NULL;
  long expect_triangles = -1, expect_instances = -1, expect_moving = -1, expect_lights = -1;
  const char *sets[MAX_NAMES], *meshes[MAX_NAMES], *textured[MAX_NAMES];
  int set_count = 0, mesh_count = 0, textured_count = 0;
  cvc_ue_runtime *rt;
  cvc_ue_report report;
  scene seen;
  cvc_ue_visitor visitor;
  int64_t drained = 0;
  long frame;
  int failed = 0;
  int64_t n;
  char *text;
  int i;

  for (i = 1; i < argc; ++i) {
    const char *a = argv[i];
    const char *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (strcmp(a, "--") == 0) {
      doc_argc = argc - i - 1;
      doc_argv = (const char *const *)(argv + i + 1);
      break;
    } else if (strcmp(a, "--quiet") == 0) {
      g_quiet = 1;
    } else if (v && strcmp(a, "--net-allow") == 0) {
      if (strlen(allow) + strlen(v) + 2 >= sizeof(allow))
        return usage();
      strcat(allow, allow[0] ? "," : "");
      strcat(allow, v);
      ++i;
    } else if (v && strcmp(a, "--frames") == 0) {
      frames = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--fetch-timeout") == 0) {
      fetch_timeout = strtod(v, NULL);
      ++i;
    } else if (v && strcmp(a, "--components") == 0) {
      components = v;
      ++i;
    } else if (v && strcmp(a, "--expect-nodes") == 0) {
      expect_nodes = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-data-ready") == 0) {
      expect_ready = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-vehicles") == 0) {
      expect_vehicles = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-ticks") == 0) {
      expect_ticks = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-triangles") == 0) {
      expect_triangles = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-instances") == 0) {
      expect_instances = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-moving") == 0) {
      expect_moving = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--expect-lights") == 0) {
      expect_lights = strtol(v, NULL, 10);
      ++i;
    } else if (v && strcmp(a, "--set") == 0 && set_count < MAX_NAMES && strchr(v, '=')) {
      sets[set_count++] = v;
      ++i;
    } else if (v && strcmp(a, "--expect-mesh") == 0 && mesh_count < MAX_NAMES) {
      meshes[mesh_count++] = v;
      ++i;
    } else if (v && strcmp(a, "--expect-textured") == 0 && textured_count < MAX_NAMES) {
      textured[textured_count++] = v;
      ++i;
    } else if (a[0] == '-' && a[1] == '-') {
      return usage();
    } else if (!document) {
      document = a;
    } else {
      return usage();
    }
  }
  if (!document || frames < 0)
    return usage();

  printf("cvc_ue API %u, libcvc %s\n", cvc_ue_api_version(), cvc_ue_libcvc_version());
  rt = cvc_ue_create("ui");
  if (!rt) {
    fprintf(stderr, "cvc_ue_create: %s\n", cvc_ue_last_error(NULL));
    return 1;
  }
  cvc_ue_set_log_callback(rt, on_log, NULL);
  if (components && cvc_ue_add_component_path(rt, components) != CVC_UE_OK)
    fprintf(stderr, "components: %s\n", cvc_ue_last_error(rt));
  if (allow[0] && cvc_ue_enable_net(rt, allow) != CVC_UE_OK) {
    fprintf(stderr, "net: %s\n", cvc_ue_last_error(rt));
    cvc_ue_destroy(rt);
    return 1;
  }
  if (doc_argc > 0 && cvc_ue_set_args(rt, doc_argc, doc_argv) != CVC_UE_OK)
    fprintf(stderr, "args: %s\n", cvc_ue_last_error(rt));
  if (cvc_ue_load(rt, document) != CVC_UE_OK) {
    fprintf(stderr, "%s\n", cvc_ue_last_error(rt));
    cvc_ue_destroy(rt);
    return 1;
  }
  if (fetch_timeout > 0.0 && cvc_ue_fetch_data(rt, fetch_timeout) < 0)
    fprintf(stderr, "fetch: %s\n", cvc_ue_last_error(rt));
  for (i = 0; i < set_count; ++i) {
    char key[256];
    const char *eq = strchr(sets[i], '=');
    snprintf(key, sizeof(key), "%.*s", (int)(eq - sets[i]), sets[i]);
    if (cvc_ue_state_set(rt, key, eq + 1) != CVC_UE_OK) {
      fprintf(stderr, "set %s: %s\n", sets[i], cvc_ue_last_error(rt));
      failed = 1;
    }
  }

  memset(&seen, 0, sizeof(seen));
  memset(&visitor, 0, sizeof(visitor));
  visitor.struct_size = sizeof(visitor);
  visitor.user = &seen;
  visitor.stage = on_stage;
  visitor.removed = on_removed;
  visitor.changed = on_changed;
  visitor.camera = on_camera;
  for (frame = 0; frame <= frames && !failed; ++frame) {
    /* Frame 0: the scene as it opened. */
    if (frame > 0 && cvc_ue_step(rt, 1) != CVC_UE_OK) {
      fprintf(stderr, "step: %s\n", cvc_ue_last_error(rt));
      failed = 1;
    }
    n = cvc_ue_drain(rt, &visitor);
    if (n < 0) {
      fprintf(stderr, "drain: %s\n", cvc_ue_last_error(rt));
      failed = 1;
    } else {
      drained += n;
    }
  }
  if (!failed && cvc_ue_drain(rt, &visitor) != 0) {
    fprintf(stderr, "FAIL: a second drain of one frame handed something over\n");
    failed = 1;
  }
  if (seen.broken)
    failed = 1;

  n = cvc_ue_report_text(rt, NULL, 0);
  if (n < 0) {
    fprintf(stderr, "report: %s\n", cvc_ue_last_error(rt));
    cvc_ue_destroy(rt);
    return 1;
  }
  text = (char *)malloc((size_t)n + 1);
  if (text && cvc_ue_report_text(rt, text, (size_t)n + 1) >= 0)
    fputs(text, stdout);
  free(text);

  memset(&report, 0, sizeof(report));
  report.struct_size = sizeof(report);
  if (cvc_ue_get_report(rt, &report) != CVC_UE_OK) {
    fprintf(stderr, "report: %s\n", cvc_ue_last_error(rt));
    failed = 1;
  } else {
    if (expect_nodes >= 0 && report.scene_nodes < expect_nodes) {
      fprintf(stderr, "FAIL: %d scene nodes, expected at least %ld\n", report.scene_nodes,
              expect_nodes);
      failed = 1;
    }
    if (expect_ready >= 0 && report.data_ready < expect_ready) {
      fprintf(stderr, "FAIL: %d data entries ready, expected at least %ld\n", report.data_ready,
              expect_ready);
      failed = 1;
    }
    if (expect_vehicles >= 0 && report.world_vehicles < expect_vehicles) {
      fprintf(stderr, "FAIL: %d world vehicles, expected at least %ld\n", report.world_vehicles,
              expect_vehicles);
      failed = 1;
    }
    if (expect_ticks >= 0 && report.world_tick < (uint64_t)expect_ticks) {
      fprintf(stderr, "FAIL: world tick %llu, expected at least %ld\n",
              (unsigned long long)report.world_tick, expect_ticks);
      failed = 1;
    }
  }
  {
    uint64_t triangles = 0, instances = 0, moving = 0;
    size_t k;
    for (k = 0; k < seen.count; ++k) {
      triangles += seen.nodes[k].triangles;
      instances += seen.nodes[k].instances;
      moving += (uint64_t)seen.nodes[k].moved;
      free(seen.nodes[k].poses);
    }
    printf("drain: %lld calls over %ld frames: %zu nodes, %llu triangles, %llu instances (%llu "
           "moved), %d lights\n",
           (long long)drained, frames, seen.count, (unsigned long long)triangles,
           (unsigned long long)instances, (unsigned long long)moving, seen.lights);
    if (seen.main_camera)
      printf("camera: main at %.1f %.1f %.1f, looking at %.1f %.1f %.1f, %.1f degrees\n",
             seen.camera.eye[0], seen.camera.eye[1], seen.camera.eye[2], seen.camera.focal[0],
             seen.camera.focal[1], seen.camera.focal[2], seen.camera.fov_deg);
#define EXPECT(what, have, want)                                                                   \
  if ((want) >= 0 && (uint64_t)(have) < (uint64_t)(want)) {                                        \
    fprintf(stderr, "FAIL: %llu %s, expected at least %ld\n", (unsigned long long)(have), (what),  \
            (long)(want));                                                                         \
    failed = 1;                                                                                    \
  }
    EXPECT("drained triangles", triangles, expect_triangles)
    EXPECT("drained instances", instances, expect_instances)
    EXPECT("instances that moved", moving, expect_moving)
    EXPECT("lights", seen.lights, expect_lights)
#undef EXPECT
    if (seen.count != (size_t)report.mirror_nodes) {
      fprintf(stderr, "FAIL: %zu nodes drained, the mirror holds %d\n", seen.count,
              report.mirror_nodes);
      failed = 1;
    }
    if (instances != report.mirror_instances) {
      fprintf(stderr, "FAIL: %llu instances drained, the mirror holds %llu\n",
              (unsigned long long)instances, (unsigned long long)report.mirror_instances);
      failed = 1;
    }
    if (seen.stages < 1 || !seen.main_camera) {
      fprintf(stderr, "FAIL: the drain gave %d stages and %s main camera\n", seen.stages,
              seen.main_camera ? "a" : "no");
      failed = 1;
    }
    for (i = 0; i < mesh_count; ++i)
      if (!has_mesh(&seen, meshes[i], 0)) {
        fprintf(stderr, "FAIL: no mesh node '%s' with triangles\n", meshes[i]);
        failed = 1;
      }
    for (i = 0; i < textured_count; ++i)
      if (!has_mesh(&seen, textured[i], 1)) {
        fprintf(stderr, "FAIL: no mesh node '%s' with a texture and UVs\n", textured[i]);
        failed = 1;
      }
    free(seen.nodes);
  }
  if (check_calls(rt))
    failed = 1;
  cvc_ue_destroy(rt);
  return failed;
}
