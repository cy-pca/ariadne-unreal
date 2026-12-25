// cvc_ue.dll: the C ABI over libcvc's Ariadne runtime that the Unreal plugin loads (cvc_ue.h).
//
// B0: a runtime is a cvc::app plus a cvc::ariadne::AppRuntime with no SceneAdapter. AppRuntime
// then runs a scene's world (physics, the world's vehicles) itself, headless, and draws nothing
// (app_runtime.h, scene_world()). The runtime still claims the gl.scene capability, so a document
// whose requires: lists it (every nav document does) loads: the Unreal plugin is the host that
// will draw its scene, and until it does (the mirror scene adapter, B1) the report below says what
// that scene holds.
//
// Every entry point catches everything: no C++ exception crosses the C boundary.

#define CVC_UE_BUILDING 1
#include "cvc_ue.h"

#include <cvc/ariadne/app_runtime.h>
#include <cvc/ariadne/data.h>
#include <cvc/ariadne/loader.h>
#include <cvc/ariadne/net_host.h>
#include <cvc/ariadne/scene.h>
#include <cvc/ariadne/scene_world.h>
#include <cvc/ariadne/world_vehicles.h>
#include <cvc/core/app.h>
#include <cvc/core/config.h>
#include <cvc/physics/world.h>
#include <cvc/state/state.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <exception>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {

namespace ari = cvc::ariadne;

#if defined(_WIN32)
// cvc.dll delay-loads some of its dependencies (libcurl, OpenSSL, ImageMagick): Windows looks for
// them only when first used, on the process's search path, which need not hold the directory this
// shim was loaded from (an Unreal plugin loads it by full path and its directory is on the search
// path only for that load). So before the first runtime, load every DLL that a DLL beside this one
// delay-loads and that is also beside this one, by its full path: the delay-load helper then finds
// it already loaded. System DLLs (not beside it) are left to Windows.
std::filesystem::path own_directory() {
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                              GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&own_directory), &self))
    return {};
  std::wstring buf(32768, L'\0');
  const DWORD n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()));
  if (n == 0 || n >= buf.size())
    return {};
  buf.resize(n);
  return std::filesystem::path(buf).parent_path();
}

// The names a loaded module delay-loads (its PE delay-import directory).
std::vector<std::string> delay_imports(HMODULE module) {
  std::vector<std::string> names;
  const auto *base = reinterpret_cast<const unsigned char *>(module);
  const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
  if (dos->e_magic != IMAGE_DOS_SIGNATURE)
    return names;
  const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE ||
      nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)
    return names;
  const IMAGE_DATA_DIRECTORY &dir =
      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
  if (dir.VirtualAddress == 0 || dir.Size == 0)
    return names;
  for (const auto *d =
           reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR *>(base + dir.VirtualAddress);
       d->DllNameRVA != 0; ++d) {
    if (d->Attributes.RvaBased)
      names.emplace_back(reinterpret_cast<const char *>(base + d->DllNameRVA));
  }
  return names;
}

// What preload_delay_imports found: a DLL of this shim's set that the process had already loaded
// from somewhere else (Windows then gives libcvc that copy). Written once, before any runtime.
std::vector<std::string> g_dll_notes;

std::filesystem::path module_path(HMODULE m) {
  std::wstring buf(32768, L'\0');
  const DWORD n = GetModuleFileNameW(m, buf.data(), static_cast<DWORD>(buf.size()));
  if (n == 0 || n >= buf.size())
    return {};
  buf.resize(n);
  return std::filesystem::path(buf);
}

void preload_delay_imports() {
  const std::filesystem::path dir = own_directory();
  if (dir.empty())
    return;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (entry.path().extension() != ".dll")
      continue;
    if (HMODULE m = GetModuleHandleW(entry.path().filename().c_str())) {
      const std::filesystem::path at = module_path(m);
      if (!at.empty() && !std::filesystem::equivalent(at.parent_path(), dir, ec))
        g_dll_notes.push_back(entry.path().filename().string() + " is the copy loaded from " +
                              at.string());
    }
  }
  std::vector<HMODULE> work;
  std::set<std::string> seen;
  for (const char *start : {"cvc_ue.dll", "cvc.dll"})
    if (HMODULE m = GetModuleHandleA(start))
      work.push_back(m);
  while (!work.empty()) {
    HMODULE m = work.back();
    work.pop_back();
    for (const std::string &name : delay_imports(m)) {
      std::string key = name;
      std::transform(key.begin(), key.end(), key.begin(),
                     [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (!seen.insert(key).second || GetModuleHandleA(name.c_str()))
        continue;
      const std::filesystem::path file = dir / name;
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec))
        continue; // a system DLL: Windows finds it
      // Its own imports come from its directory too.
      if (HMODULE loaded =
              LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH))
        work.push_back(loaded);
    }
  }
}
#endif

// The most warnings a runtime keeps for its text report (the count keeps going).
constexpr std::size_t kKeptWarnings = 64;

thread_local std::string g_create_error;

// What the load hook saw of the parsed document.
struct SceneSummary {
  int nodes = 0;
  int top_nodes = 0;
  int custom_nodes = 0;
  int lights = 0;
  int cameras = 0;
  int extra_scenes = 0;
  std::map<std::string, int> node_types; // type -> count
  std::vector<ari::SceneData> data;      // the document's data: entries
  std::string name;                      // meta: name
};

void count_nodes(const std::vector<ari::SceneNode> &nodes, const std::set<std::string> &customs,
                 SceneSummary &s) {
  for (const ari::SceneNode &n : nodes) {
    ++s.nodes;
    ++s.node_types[n.type];
    if (customs.count(n.type))
      ++s.custom_nodes;
    count_nodes(n.children, customs, s);
  }
}

std::vector<std::string> split_list(const std::string &text) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (c == ',' || std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty())
        out.push_back(std::move(cur));
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty())
    out.push_back(std::move(cur));
  return out;
}

} // namespace

struct cvc_ue_runtime {
  std::string prefix;
  std::unique_ptr<cvc::app> app;
  std::unique_ptr<ari::AppRuntime> art; // destroyed before app (declared after it)
  std::string error;
  cvc_ue_log_fn log = nullptr;
  void *log_user = nullptr;
  bool loaded = false;
  std::string document;
  std::uint64_t frames = 0;
  SceneSummary scene;
  std::size_t warning_count = 0;
  std::vector<std::string> warnings; // the first kKeptWarnings since the load

  void emit(int32_t level, const std::string &msg) {
    if (log)
      log(log_user, level, msg.c_str());
  }
  void warn(const std::string &w) {
    ++warning_count;
    if (warnings.size() < kKeptWarnings)
      warnings.push_back(w);
    emit(CVC_UE_LOG_WARNING, w);
  }
  int32_t fail(int32_t code, std::string msg) {
    error = std::move(msg);
    emit(CVC_UE_LOG_ERROR, error);
    return code;
  }
  // The data: entry `name`'s store node (its status, files, ...), "" when it has none.
  std::string data_node(const std::string &name) const {
    const std::string link = (prefix.empty() ? std::string() : prefix + ".") + "data." + name;
    return art ? art->data_store()->resolve(link) : std::string();
  }
  std::string state_value(const std::string &key) const {
    if (key.empty())
      return std::string();
    return cvc::state::instance(*app)(key).value();
  }
};

#define CVC_UE_GUARD(rt, body)                                                                      \
  try {                                                                                            \
    body                                                                                           \
  } catch (const std::exception &e) {                                                              \
    return (rt)->fail(CVC_UE_E_RUNTIME, std::string("libcvc: ") + e.what());                       \
  } catch (...) {                                                                                  \
    return (rt)->fail(CVC_UE_E_RUNTIME, "libcvc: unknown exception");                              \
  }

extern "C" {

uint32_t cvc_ue_api_version(void) { return CVC_UE_API_VERSION; }

const char *cvc_ue_libcvc_version(void) { return CVC_VERSION_STRING; }

cvc_ue_runtime *cvc_ue_create(const char *prefix) {
  try {
#if defined(_WIN32)
    static std::once_flag preloaded;
    std::call_once(preloaded, preload_delay_imports);
#endif
    auto rt = std::make_unique<cvc_ue_runtime>();
    rt->prefix = (prefix && *prefix) ? prefix : "ui";
    rt->app = std::make_unique<cvc::app>();
    rt->art = std::make_unique<ari::AppRuntime>(*rt->app, rt->prefix);
    // The host that draws the scene is Unreal (see the top of this file).
    rt->art->runtime().set_scene_capable(true);
    cvc_ue_runtime *raw = rt.get();
    rt->art->set_warning_listener([raw](const std::string &w) { raw->warn(w); });
    rt->art->set_print_listener(
        [raw](const std::string &line) { raw->emit(CVC_UE_LOG_INFO, line); });
    rt->art->add_load_hook([raw](ari::LoadResult &lr, const std::string &) {
      SceneSummary s;
      std::set<std::string> customs;
      for (const ari::CustomRequirement &c : lr.customs)
        if (c.kind == ari::CustomRequirement::Kind::Node)
          customs.insert(c.name);
      s.top_nodes = static_cast<int>(lr.scene.nodes.size());
      count_nodes(lr.scene.nodes, customs, s);
      s.lights = static_cast<int>(lr.scene.lights.size());
      s.cameras = static_cast<int>(lr.scene.cameras.size());
      s.extra_scenes = static_cast<int>(lr.scenes.size());
      s.data = lr.scene.data;
      s.name = lr.meta.name;
      raw->scene = std::move(s);
    });
    g_create_error.clear();
    return rt.release();
  } catch (const std::exception &e) {
    g_create_error = std::string("libcvc: ") + e.what();
  } catch (...) {
    g_create_error = "libcvc: unknown exception";
  }
  return nullptr;
}

void cvc_ue_destroy(cvc_ue_runtime *rt) {
  if (!rt)
    return;
  try {
    rt->art.reset();
    rt->app.reset();
  } catch (...) {
    // Nothing can be reported from a destructor; the memory goes either way.
  }
  delete rt;
}

const char *cvc_ue_last_error(const cvc_ue_runtime *rt) {
  return rt ? rt->error.c_str() : g_create_error.c_str();
}

int32_t cvc_ue_set_log_callback(cvc_ue_runtime *rt, cvc_ue_log_fn cb, void *user) {
  if (!rt)
    return CVC_UE_E_ARG;
  rt->log = cb;
  rt->log_user = user;
  return CVC_UE_OK;
}

int32_t cvc_ue_add_component_path(cvc_ue_runtime *rt, const char *dir) {
  if (!rt || !dir || !*dir)
    return CVC_UE_E_ARG;
  CVC_UE_GUARD(rt, {
    rt->art->add_component_path(dir);
    return CVC_UE_OK;
  })
}

int32_t cvc_ue_enable_net(cvc_ue_runtime *rt, const char *allow) {
  if (!rt)
    return CVC_UE_E_ARG;
  CVC_UE_GUARD(rt, {
    ari::NetHostConfig config;
    config.enabled = true;
    config.allow = split_list(allow ? allow : "");
    const std::string why = rt->art->enable_net(config);
    if (!why.empty())
      return rt->fail(CVC_UE_E_NET, "enable_net: " + why);
    return CVC_UE_OK;
  })
}

int32_t cvc_ue_set_args(cvc_ue_runtime *rt, int32_t argc, const char *const *argv) {
  if (!rt || argc < 0 || (argc > 0 && !argv))
    return CVC_UE_E_ARG;
  CVC_UE_GUARD(rt, {
    std::vector<std::string> args;
    for (int32_t i = 0; i < argc; ++i)
      args.emplace_back(argv[i] ? argv[i] : "");
    rt->art->set_document_args(std::move(args));
    return CVC_UE_OK;
  })
}

int32_t cvc_ue_load(cvc_ue_runtime *rt, const char *path) {
  if (!rt || !path || !*path)
    return CVC_UE_E_ARG;
  rt->loaded = false;
  rt->frames = 0;
  rt->warning_count = 0;
  rt->warnings.clear();
  rt->scene = SceneSummary{};
  try {
    std::vector<std::string> warns = rt->art->load(path);
    for (const std::string &w : warns)
      rt->warn(w);
    rt->document = path;
    rt->loaded = true;
    // Step only when asked (cvc_ue_step): the same N frames give the same world on every host.
    rt->art->pause_world(true);
    rt->art->drain(); // the world anchors on the paused clock
    rt->error.clear();
    return CVC_UE_OK;
  } catch (const std::exception &e) {
    return rt->fail(CVC_UE_E_LOAD, std::string("load '") + path + "': " + e.what());
  } catch (...) {
    return rt->fail(CVC_UE_E_LOAD, std::string("load '") + path + "': unknown exception");
  }
}

int32_t cvc_ue_fetch_data(cvc_ue_runtime *rt, double timeout_seconds) {
  if (!rt)
    return CVC_UE_E_ARG;
  if (!rt->loaded)
    return rt->fail(CVC_UE_E_STATE, "fetch_data: no document is loaded");
  CVC_UE_GUARD(rt, {
    auto store = rt->art->data_store();
    std::vector<std::string> nodes;
    for (const ari::SceneData &d : rt->scene.data) {
      const std::string node = rt->data_node(d.name);
      if (node.empty()) {
        rt->warn("fetch_data: data entry '" + d.name + "' is bound to no dataset");
        continue;
      }
      store->touch(node); // a lazy entry starts loading now
      nodes.push_back(node);
    }
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::duration<double>(std::max(0.0, timeout_seconds));
    int32_t ready = 0;
    for (const std::string &node : nodes) {
      const double left =
          std::chrono::duration<double>(deadline - std::chrono::steady_clock::now()).count();
      if (store->wait(node, std::max(0.0, left)))
        ++ready;
    }
    rt->art->drain(); // the document sees what finished
    return ready;
  })
}

int32_t cvc_ue_step(cvc_ue_runtime *rt, uint32_t frames) {
  if (!rt)
    return CVC_UE_E_ARG;
  if (!rt->loaded)
    return rt->fail(CVC_UE_E_STATE, "step: no document is loaded");
  CVC_UE_GUARD(rt, {
    for (uint32_t i = 0; i < frames; ++i) {
      rt->art->step_world(1);
      rt->art->drain();
      ++rt->frames;
    }
    return CVC_UE_OK;
  })
}

int32_t cvc_ue_get_report(cvc_ue_runtime *rt, cvc_ue_report *out) {
  if (!rt || !out || out->struct_size == 0)
    return CVC_UE_E_ARG;
  CVC_UE_GUARD(rt, {
    cvc_ue_report r{};
    r.struct_size = static_cast<uint32_t>(sizeof(cvc_ue_report));
    r.loaded = rt->loaded ? 1 : 0;
    r.frames = rt->frames;
    const SceneSummary &s = rt->scene;
    r.scene_nodes = s.nodes;
    r.scene_top_nodes = s.top_nodes;
    r.custom_nodes = s.custom_nodes;
    r.lights = s.lights;
    r.cameras = s.cameras;
    r.extra_scenes = s.extra_scenes;
    r.data_entries = static_cast<int32_t>(s.data.size());
    for (const ari::SceneData &d : s.data)
      if (rt->state_value(rt->data_node(d.name)) == "ready")
        ++r.data_ready;
    if (rt->loaded) {
      if (ari::SceneWorld *w = rt->art->running_world()) {
        r.world_running = 1;
        r.world_tick = w->world().tick();
        r.world_bodies = static_cast<int32_t>(w->bodies().size());
        if (const ari::WorldVehicles *v = w->vehicles())
          r.world_vehicles = static_cast<int32_t>(v->entities().size());
      }
    }
    r.warnings = static_cast<int32_t>(rt->warning_count);
    const std::size_t n = std::min<std::size_t>(out->struct_size, sizeof(cvc_ue_report));
    std::memcpy(out, &r, n);
    out->struct_size = static_cast<uint32_t>(n);
    return CVC_UE_OK;
  })
}

int64_t cvc_ue_report_text(cvc_ue_runtime *rt, char *buf, size_t cap) {
  if (!rt)
    return CVC_UE_E_ARG;
  try {
    cvc_ue_report r{};
    r.struct_size = sizeof(r);
    if (const int32_t rc = cvc_ue_get_report(rt, &r); rc != CVC_UE_OK)
      return rc;
    const SceneSummary &s = rt->scene;
    std::ostringstream o;
    o << "document: " << (rt->document.empty() ? "(none)" : rt->document) << "\n";
    if (!s.name.empty())
      o << "name: " << s.name << "\n";
    o << "libcvc: " << CVC_VERSION_STRING << "\n";
    o << "frames: " << r.frames << "\n";
    o << "scene nodes: " << r.scene_nodes << " (" << r.scene_top_nodes << " top-level, "
      << r.custom_nodes << " of custom types)\n";
    o << "node types:";
    for (const auto &[type, count] : s.node_types)
      o << " " << type << "=" << count;
    o << "\n";
    o << "lights: " << r.lights << "\n";
    o << "cameras: " << r.cameras << "\n";
    o << "scenes: entries: " << r.extra_scenes << "\n";
    o << "data: " << r.data_ready << " of " << r.data_entries << " ready\n";
    for (const ari::SceneData &d : s.data) {
      const std::string node = rt->data_node(d.name);
      const std::string status = node.empty() ? "unbound" : rt->state_value(node);
      o << "  " << d.name << " <- " << d.uri << ": " << (status.empty() ? "idle" : status);
      if (!node.empty()) {
        const std::string files = rt->state_value(node + ".files");
        if (!files.empty())
          o << ", " << files << " files";
        const std::string err = rt->state_value(node + ".error");
        if (!err.empty())
          o << " (" << err << ")";
      }
      o << "\n";
    }
    o << "world: " << (r.world_running ? "running" : "none");
    if (r.world_running)
      o << ", tick " << r.world_tick << ", " << r.world_bodies << " bodies, " << r.world_vehicles
        << " vehicles";
    o << "\n";
#if defined(_WIN32)
    for (const std::string &note : g_dll_notes)
      o << "dll: " << note << "\n";
#endif
    o << "warnings: " << r.warnings << "\n";
    for (const std::string &w : rt->warnings)
      o << "  " << w << "\n";
    const std::string text = o.str();
    if (buf && cap > 0) {
      const std::size_t n = std::min(text.size(), cap - 1);
      std::memcpy(buf, text.data(), n);
      buf[n] = '\0';
    }
    return static_cast<int64_t>(text.size());
  } catch (const std::exception &e) {
    return rt->fail(CVC_UE_E_RUNTIME, std::string("libcvc: ") + e.what());
  } catch (...) {
    return rt->fail(CVC_UE_E_RUNTIME, "libcvc: unknown exception");
  }
}

} // extern "C"
