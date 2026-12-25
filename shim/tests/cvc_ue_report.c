/* cvc_ue_report: load an Ariadne document through cvc_ue.dll, step it headless, print the report.
 *
 * Written in C on purpose: it sees only cvc_ue.h, as the Unreal plugin does.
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
 *     --quiet                 do not echo the runtime's log as it happens
 */
#include "cvc_ue.h"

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

static int usage(void) {
  fprintf(stderr, "usage: cvc_ue_report [--net-allow ORIGIN] [--frames N] [--fetch-timeout S]\n"
                  "                     [--components DIR] [--expect-nodes N]\n"
                  "                     [--expect-data-ready N] [--expect-vehicles N]\n"
                  "                     [--expect-ticks N] [--quiet] DOCUMENT [-- ARGS...]\n");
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
  cvc_ue_runtime *rt;
  cvc_ue_report report;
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
  if (cvc_ue_step(rt, (uint32_t)frames) != CVC_UE_OK) {
    fprintf(stderr, "step: %s\n", cvc_ue_last_error(rt));
    failed = 1;
  }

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
  cvc_ue_destroy(rt);
  return failed;
}
