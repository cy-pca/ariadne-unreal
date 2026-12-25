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
