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
  `cvc::ariadne::AppRuntime`.
- **`Plugins/AriadneUnreal/`** is the Unreal plugin. Its modules see only the shim's C header:
  no libcvc, Boost or Jolt header ever reaches an Unreal translation unit. It loads `cvc_ue.dll`
  at run time.
- **`AriadneNavCity/`** is a sample project that enables the plugin.

Planned, in order:

1. B0: the shim loads a document headless and reports its scene; the plugin prints the same
   report from a console command.
2. B1: a mirror scene adapter in the shim, drained each frame: the static city, its lights and
   its camera in Unreal.
3. B2: vehicles (the Humvee rig, wheels steered and rolled by libcvc) and swarms (instanced).
4. B3: Ariadne's UI: Slate/UMG by default, ImGui as an alternative chosen at run time
   (`ariadne.ui=slate|imgui`).
5. B4: a graphics pass (Lumen, virtual shadow maps, materials) and parity screenshots against
   `arigl`.

## Building (Windows, Unreal Engine 5.7)

Needs Visual Studio 2022 with the C++ tools, Unreal Engine 5.7, and the
[cvcpkg](https://github.com/cy-pca/cvcpkg) CLI.

1. **libcvc**, from cvcpkg, into a prefix outside the repository:

   ```
   cvcpkg install libcvc cmake ninja --prefix C:\src\ariadne-unreal-deps
   ```

2. **The shim.** `shim\build.cmd` configures, builds and stages it: `cvc_ue.dll`, `cvc.dll` and
   every DLL they load go to `Plugins\AriadneUnreal\Binaries\ThirdParty\CvcUe\Win64`, and libcvc's
   component documents to `...\CvcUe\share` (all ignored by git).

   ```
   shim\build.cmd C:\src\ariadne-unreal-deps
   ```

3. **The documents.** The nav documents are libcvc's examples. Fetch them at the libcvc release the
   shim is built against (into `AriadneNavCity\Documents`, ignored by git):

   ```
   sh shim/tools/fetch-nav-documents.sh v4.0.23
   ```

4. **The console test.** `cvc_ue_report` loads a document through the C API, steps it headless
   and prints what its scene holds. `ctest` runs it on `nav_city_drive.ari` and
   `nav_fleet_swarm.ari` when the build was given the documents' directory
   (`shim\build.cmd <deps> <documents dir>`):

   ```
   set PATH=C:\src\ariadne-unreal-deps\bin;%PATH%
   shim\build\cvc_ue_report.exe --net-allow https://cvcpkg.org AriadneNavCity\Documents\nav_fleet_swarm.ari
   ```

5. **The editor**, with the plugin:

   ```
   "C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat" AriadneNavCityEditor Win64 Development -Project=%CD%\AriadneNavCity\AriadneNavCity.uproject
   ```

   Then, in the editor's console: `ariadne.report Documents/nav_fleet_swarm.ari`. The report goes
   to the Output Log (`LogAriadne`). The sample project turns the network on for
   `https://cvcpkg.org` (`ariadne.net_allow` in `Config/DefaultEngine.ini`), where the documents'
   data comes from; the first run downloads it, later runs read the local cache.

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
