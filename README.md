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
  mesh buffers, materials, instance poses, the light rig and the cameras. It also loads the
  vehicles' models and keeps swarms moving evenly (see [Vehicles](#vehicles)).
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
- B2: the vehicles are Humvees whose wheels steer and roll, drawn as instanced meshes, and the three
  documents run live, with their own cameras (`--follow` chases one).

The two documents' own cities (network off), `arigl` on the left and Unreal on the right:

![nav_fleet_swarm.ari in arigl and in Unreal](docs/b1-fleet.png)
![nav_city_drive.ari in arigl and in Unreal](docs/b1-drive.png)

The Humvees, in `nav_city_swarm` with `--follow 0` and a city it makes itself (not quite the same
moment in the two), and the 240 of `nav_fleet_swarm`:

![A Humvee of nav_city_swarm.ari in arigl and in Unreal](docs/b2-swarm.png)
![nav_fleet_swarm.ari with its Humvees in arigl and in Unreal](docs/b2-fleet.png)

[A chase through `nav_city_drive`](docs/b2-chase.mp4) (14 s, with the same kind of city).

Planned, in order:

1. B3: Ariadne's UI: Slate/UMG by default, ImGui as an alternative chosen at run time
   (`ariadne.ui=slate|imgui`).
2. B4: a graphics pass (Lumen, virtual shadow maps, materials) and parity screenshots against
   `arigl`.

## Building (Windows, Unreal Engine 5.7)

Needs Visual Studio 2022 with the C++ tools, Unreal Engine 5.7, and the
[cvcpkg](https://github.com/cy-pca/cvcpkg) CLI.

1. **libcvc**, from cvcpkg, into a prefix outside the repository:

   ```
   cvcpkg install libcvc cmake ninja --prefix C:\src\ariadne-unreal-deps
   ```

   The shim needs libcvc 4.0.25, the first release with `SceneMirror`. **It is not out yet**
   (2027-01-02: [transfix/libcvc#2230](https://github.com/transfix/libcvc/pull/2230) is its version
   bump). Until it is, build libcvc's core (no VTK) from its master, at
   [transfix/libcvc#2128](https://github.com/transfix/libcvc/pull/2128) or later, and install it into
   the prefix instead. Before that bump it calls itself 4.0.24, so the shim has to be told to take it
   (the third argument below).

2. **The shim.** `shim\build.cmd` configures, builds and stages it: `cvc_ue.dll`, `cvc.dll` and
   every DLL they load go to `Plugins\AriadneUnreal\Binaries\ThirdParty\CvcUe\Win64`, and libcvc's
   component documents to `...\CvcUe\share` (all ignored by git).

   ```
   shim\build.cmd C:\src\ariadne-unreal-deps
   ```

   With the documents' directory as a second argument `ctest` can run them (step 4), and with a
   libcvc built from master as above, 4.0.24 as the third:

   ```
   shim\build.cmd C:\src\ariadne-unreal-deps %CD%\AriadneNavCity\Documents 4.0.24
   ```

3. **The documents.** The nav documents are libcvc's examples. Fetch them (into
   `AriadneNavCity\Documents`, ignored by git) as they are in the libcvc the shim is built against;
   the script takes a release's tag or a commit, and has that commit as its default:

   ```
   sh shim/tools/fetch-nav-documents.sh
   ```

4. **The console test.** `cvc_ue_report` loads a document through the C API, steps it headless
   and prints what its scene holds, draining the scene every frame and checking what comes over.
   `ctest` runs it on the three nav documents, each with the network off and on, and once more live
   (60 ticks a second) to check that the Humvees' wheels roll and steer as they drive:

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
| `ariadne.measure [SECONDS] [-quit]` | logs the frame rate over SECONDS (20) of the document running live, and how true its Humvees' wheels roll and steer as drawn |
| `ariadne.set KEY VALUE` | sets a key of the running document's state |
| `ariadne.report [DOCUMENT] [FRAMES] [-wait]` | runs a document headless and logs what its scene holds (`LogAriadne`) |

A picture from the command line, to set beside `arigl snapshot --width 960 --height 540 --frames 120`:

```
UnrealEditor.exe %CD%\AriadneNavCity\AriadneNavCity.uproject -game -windowed -ResX=960 -ResY=540 -ini:Engine:[ConsoleVariables]:ariadne.document= "-ExecCmds=ariadne.open Documents/nav_city_drive.ari -- --no-ui,ariadne.shot drive.png 120 -quit"
```

A swarm steps on a thread of its own, so where its vehicles are after 120 frames depends on the
machine. `ariadne.set swarm.lockstep 1` between the two commands makes the picture repeatable (and is
far too slow for running live).

To chase a Humvee, give the document the vehicle's number (`nav_city_drive` and `nav_city_swarm`):

```
UnrealEditor.exe %CD%\AriadneNavCity\AriadneNavCity.uproject -game -windowed -ResX=1920 -ResY=1080 -ini:Engine:[ConsoleVariables]:ariadne.document= "-ExecCmds=ariadne.open Documents/nav_city_drive.ari -- --no-ui --follow 5"
```

The look can be changed before a document is opened: `ariadne.sun` and `ariadne.sky` scale the
light of its sun and of the sky, and `ariadne.background 0` shows the sky behind the scene in place
of the document's own colours.

## Vehicles

With the network on, `cvcpkg://cy-pca/vehicle-humvee` gives a chassis, one wheel, and a rig that says
where the wheels go. The shim loads it once, fits it to each document's vehicles and hands it over
as two meshes (`cvc_ue_look::chassis_mesh`, `wheel_mesh`); Unreal draws every vehicle of a layer as
instances of the two, moved each frame and never rebuilt. With the network off, or without the
package, a fleet's vehicles are boxes and a swarm's are libcvc's own arrows.

- **Whose wheels.** libcvc gives a fleet's vehicles wheels when their plant has them (Jolt's, the
  four-wheel model's), and those are drawn as they come. It gives a swarm's none, and never steers
  those of a fleet on nav's own bicycle (`plant: kinematic`). The three nav documents are of these
  two kinds, so their wheels are the shim's: it steers and rolls each one by the way its hub goes, as
  a wheel that does not slip does (`cvc_ue_instances::wheels_derived`).
- **Evenly.** A swarm's navigator steps on its own thread, and its newest step is all libcvc shows.
  `cvc_ue_tick` shows the swarm a step or so behind that, between two steps and at the clock's own
  pace, with its flags, its chase camera and its wheels; `cvc_ue_step` and `ariadne.shot` show the
  newest step, as `arigl snapshot` does.
- **Where it sits.** nav's position is a vehicle's rear axle, so that is where a swarm's Humvee has
  its own. `arigl` centres the model there, which puts it about 1.5 m further back.
- **Colour.** Close by, a Humvee is in its own paint; from 60 to 120 m away it turns to its convoy's
  colour. (`arigl` paints the ten nearest and gives the rest their convoy's.)

`ariadne.measure` on an RTX 4070 Laptop at 1920x1080 (2027-01-02, libcvc at transfix/libcvc#2128, a
development build, with other programs keeping the CPU about 90% busy), in frames a second:

| Document | Vehicles | Network on | Network off |
| --- | --- | --- | --- |
| `nav_city_drive` | 60 | 123 (95 with `--follow 5`) | 133 |
| `nav_fleet_swarm` | 240 | 73 | 76 |
| `nav_city_swarm` | 800 | 75 | 119 |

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
documents name them. The Humvee is "Low Poly Humvee FREE" by MadTrollStudio, CC BY 4.0, split into
chassis and wheel. **The Austin bundle's satellite imagery is Esri's: never commit it, or any
texture, mesh or screenshot asset made from it, to this repository.**
