# ariadne-unreal

Ariadne (`.ari`) documents on Unreal Engine 5. An Unreal plugin hosts libcvc's Ariadne runtime,
so a document's scene, its world (vehicles, physics) and its UI run inside Unreal and are drawn
with Unreal's materials, lighting and widgets.

The first documents it targets are libcvc's nav city demos (`nav_city_drive.ari`,
`nav_fleet_swarm.ari`, `nav_city_swarm.ari`): Humvee convoys and swarms crossing Austin, which
libcvc's own `arigl` host runs today.

## How it fits together

- **`shim/`** builds `cvc_ue.dll`, a C-ABI shim over the cvcpkg `libcvc` package (C++20 inside;
  exported C functions over opaque handles; every exception is caught at the boundary). It hosts
  `cvc::ariadne::AppRuntime` with libcvc's `SceneMirror`, which keeps the document's scene as a
  plain tree of nodes, and each frame hands over what changed in it (`cvc_ue_drain`): transforms,
  mesh buffers, materials, instance poses, the light rig and the cameras.
- **`Plugins/AriadneUnreal/`** is the Unreal plugin. Its modules see only the shim's C header:
  no libcvc, Boost or Jolt header ever reaches an Unreal translation unit. It loads `cvc_ue.dll`
  at run time.
  - `AriadneCore` loads the shim and runs documents (`FAriadneRuntime`).
  - `AriadneScene` draws a document's scene: `AAriadneSceneActor` turns each drained node into a
    component (dynamic meshes, instanced meshes, lines), the light rig into a sun with a sky, and
    follows the document's main camera.
  - `AriadneSceneEditor` makes the plugin's materials (`Content/Materials`) from code.
- **`AriadneNavCity/`** is a sample project that enables the plugin and opens a document as it
  starts.

Done so far:

- B0: the shim loads a document headless and reports its scene; the plugin prints the same report
  from a console command.
- B1: the document's scene in Unreal, drained from libcvc's `SceneMirror` each frame: the city, its
  lights and its camera. Vehicles are boxes of their own size and colour.

The two documents' own cities (network off), `arigl` on the left and Unreal on the right:

![nav_fleet_swarm.ari in arigl and in Unreal](docs/b1-fleet.png)
![nav_city_drive.ari in arigl and in Unreal](docs/b1-drive.png)

Planned, in order:

1. B2: vehicles (the Humvee rig, wheels steered and rolled by libcvc) and swarms (instanced).
2. B3: Ariadne's UI: Slate/UMG by default, ImGui as an alternative chosen at run time
   (`ariadne.ui=slate|imgui`).
3. B4: a graphics pass (Lumen, virtual shadow maps, materials) and parity screenshots against
   `arigl`.

## Building (Windows, Unreal Engine 5.7)

Needs Visual Studio 2022 with the C++ tools, Unreal Engine 5.7, and the
[cvcpkg](https://github.com/cy-pca/cvcpkg) CLI.

1. **libcvc**, from cvcpkg, into a prefix outside the repository:

   ```
   cvcpkg install libcvc cmake ninja --prefix C:\src\ariadne-unreal-deps
   ```

   The shim needs libcvc 4.0.24, the first with `SceneMirror`. Until that is released, build
   libcvc's core (no VTK) from [transfix/libcvc#2128](https://github.com/transfix/libcvc/pull/2128)
   and install it into the prefix instead.

2. **The shim.** `shim\build.cmd` configures, builds and stages it: `cvc_ue.dll`, `cvc.dll` and
   every DLL they load go to `Plugins\AriadneUnreal\Binaries\ThirdParty\CvcUe\Win64`, and libcvc's
   component documents to `...\CvcUe\share` (all ignored by git).

   ```
   shim\build.cmd C:\src\ariadne-unreal-deps
   ```

3. **The documents.** The nav documents are libcvc's examples. Fetch them (into
   `AriadneNavCity\Documents`, ignored by git) as they are in the libcvc the shim is built against;
   the script takes a release's tag or a commit, and has that commit as its default:

   ```
   sh shim/tools/fetch-nav-documents.sh
   ```

4. **The console test.** `cvc_ue_report` loads a document through the C API, steps it headless
   and prints what its scene holds, draining the scene every frame and checking what comes over.
   `ctest` runs it on the three nav documents, each with the network off and on, when the build was
   given the documents' directory (`shim\build.cmd <deps> <documents dir>`):

   ```
   set PATH=C:\src\ariadne-unreal-deps\bin;%PATH%
   shim\build\cvc_ue_report.exe --net-allow https://cvcpkg.org AriadneNavCity\Documents\nav_fleet_swarm.ari
   ```

5. **The editor**, with the plugin:

   ```
   "C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat" AriadneNavCityEditor Win64 Development -Project=%CD%\AriadneNavCity\AriadneNavCity.uproject
   ```

   Press Play: the sample opens `ariadne.document` (`Config/DefaultEngine.ini`). It turns the
   network on for `https://cvcpkg.org` (`ariadne.net_allow`), where the documents' data comes from;
   the first run downloads it, later runs read the local cache. With `ariadne.net_allow` empty the
   documents make their own cities.

## Console commands

| Command | Does |
| --- | --- |
| `ariadne.open [DOCUMENT] [-- ARGS...]` | runs an `.ari` document and shows its scene in the game world |
| `ariadne.close` | ends it and removes its scene |
| `ariadne.shot FILE.png [FRAMES] [-quit]` | saves the scene after FRAMES (120) frames of 1/30 s, as `arigl snapshot` does |
| `ariadne.report [DOCUMENT] [FRAMES] [-wait]` | runs a document headless and logs what its scene holds (`LogAriadne`) |

A picture from the command line, to set beside `arigl snapshot --width 960 --height 540 --frames 120`:

```
UnrealEditor.exe %CD%\AriadneNavCity\AriadneNavCity.uproject -game -windowed -ResX=960 -ResY=540 -ini:Engine:[ConsoleVariables]:ariadne.document= "-ExecCmds=ariadne.open Documents/nav_city_drive.ari -- --no-ui,ariadne.shot drive.png 120 -quit"
```

The look can be changed before a document is opened: `ariadne.sun` and `ariadne.sky` scale the
light of its sun and of the sky, and `ariadne.background 0` shows the sky behind the scene in place
of the document's own colours.

## Materials

`M_Ariadne` is the one master material, with a parameter for each thing a document's `material:`
says; `MI_AriadneTranslucent` and `MI_AriadneUnlit` are instances of it. `M_AriadneBackground` is
the gradient a document has behind its scene. All are made by code (`Source/AriadneSceneEditor`).
To change them, edit it and run:

```
UnrealEditor-Cmd.exe %CD%\AriadneNavCity\AriadneNavCity.uproject -run=AriadneMaterials
```

## Licensing

This repository is MIT-licensed (see `LICENSE`).

[libcvc](https://github.com/transfix/libcvc) is LGPL-2.1. The plugin uses it only as shared
libraries: `cvc_ue.dll` links `cvc.dll` dynamically, and both are loaded at run time beside the
plugin. No libcvc code is compiled into an Unreal module, so a user can replace libcvc's DLLs with
their own build, as the LGPL requires, and the plugin's own code stays separate from Epic's EULA.

Unreal Engine is under Epic's EULA. No Unreal Engine source or binaries are committed here; build
against your own engine install.

## Data

Scenes (the Austin city bundle, `cvcpkg://cy-pca/scene-austin-south`) and vehicles
(`cvcpkg://cy-pca/vehicle-humvee`) come from [cvcpkg](https://cvcpkg.org) at run time, as the
documents name them. **The Austin bundle's satellite imagery is Esri's: never commit it, or any
texture, mesh or screenshot asset made from it, to this repository.**
