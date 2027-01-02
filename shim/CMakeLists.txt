# cvc_ue: the C-ABI shim between the Unreal plugin and libcvc's Ariadne runtime.
#
# Builds cvc_ue.dll against an installed libcvc (the cvcpkg `libcvc` package, core-only and
# shared), and cvc_ue_report, a console test that loads a document through the C API.
#
#   cvcpkg install libcvc --prefix <deps>
#   cmake -S shim -B shim/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=<deps>
#   cmake --build shim/build
#   cmake --install shim/build      # stages the DLLs and libcvc's data into the plugin
#
# The install prefix defaults to the plugin's Binaries/ThirdParty/CvcUe: the DLLs go to Win64/,
# libcvc's component documents to share/libcvc/ariadne (libcvc finds them beside cvc.dll, at
# <cvc.dll>/../share/libcvc/ariadne).
cmake_minimum_required(VERSION 3.24)
project(cvc_ue VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

# 4.0.25 is the first libcvc with the SceneMirror (cvc/ariadne/scene_mirror.h). One built from
# libcvc's master before its version went up has it too and calls itself 4.0.24: for that one,
# -DCVC_UE_LIBCVC_VERSION=4.0.24.
set(CVC_UE_LIBCVC_VERSION 4.0.25 CACHE STRING "The libcvc to build against, or a later one")
find_package(cvc ${CVC_UE_LIBCVC_VERSION} REQUIRED CONFIG)
# The prefix libcvc came from: its bin/ holds the DLLs cvc_ue.dll needs at run time.
get_filename_component(CVC_UE_LIBCVC_PREFIX "${cvc_DIR}/../../.." ABSOLUTE)
message(STATUS "cvc_ue: libcvc ${cvc_VERSION} from ${CVC_UE_LIBCVC_PREFIX}")
if(NOT EXISTS "${CVC_UE_LIBCVC_PREFIX}/include/cvc/ariadne/scene_mirror.h")
  message(FATAL_ERROR "cvc_ue: this libcvc has no SceneMirror; 4.0.25 is the first release with it")
endif()

set(CVC_UE_PLUGIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Plugins/AriadneUnreal")
set(CVC_UE_INCLUDE_DIR "${CVC_UE_PLUGIN_DIR}/Source/ThirdParty/CvcUe/include")
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  get_filename_component(_cvc_ue_stage "${CVC_UE_PLUGIN_DIR}/Binaries/ThirdParty/CvcUe" ABSOLUTE)
  set(CMAKE_INSTALL_PREFIX "${_cvc_ue_stage}" CACHE PATH "Where cmake --install stages" FORCE)
endif()

add_library(cvc_ue SHARED src/cvc_ue.cpp src/mesh.cpp src/mesh.h src/motion.cpp src/motion.h
            src/runtime.h src/scene.cpp src/vehicles.cpp src/vehicles.h
            "${CVC_UE_INCLUDE_DIR}/cvc_ue.h")
target_include_directories(cvc_ue PUBLIC "$<BUILD_INTERFACE:${CVC_UE_INCLUDE_DIR}>")
target_compile_definitions(cvc_ue PRIVATE CVC_UE_BUILDING=1)
target_link_libraries(cvc_ue PRIVATE cvc::cvc)
set_target_properties(cvc_ue PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(MSVC)
  target_compile_options(cvc_ue PRIVATE /W3 /utf-8 /permissive- /Zc:__cplusplus /EHsc)
endif()

add_executable(cvc_ue_report tests/cvc_ue_report.c)
target_link_libraries(cvc_ue_report PRIVATE cvc_ue)

# --- tests --------------------------------------------------------------------------------------
# The nav documents are libcvc's examples (examples/ariadne/documents at the installed version):
# point CVC_UE_DOCUMENTS_DIR at them (tools/fetch-nav-documents.sh fetches them). Each runs twice:
# with the network off, on the city it makes itself, and with it on for cvcpkg.org, where the first
# run downloads the Austin bundle and the Humvee and later runs read the local cache. Both drain
# the scene every frame. swarm.lockstep makes a swarm's frames the same on every machine.
#
# The _live ones run as an application does, 60 ticks a second with the navigators on their own
# threads, with the Humvee: its wheels have to roll and steer as the vehicles go, and the vehicles to
# move evenly. Those need a machine with time to spare for them, so they run by themselves.
set(CVC_UE_DOCUMENTS_DIR "" CACHE PATH "Directory holding libcvc's nav_*.ari example documents")
enable_testing()
if(CVC_UE_DOCUMENTS_DIR)
  function(cvc_ue_document_test name document)
    add_test(NAME ${name} COMMAND cvc_ue_report --quiet --frames 120 --expect-lights 1 ${ARGN}
                                  "${CVC_UE_DOCUMENTS_DIR}/${document}.ari")
    set_tests_properties(${name} PROPERTIES TIMEOUT 1200
                         ENVIRONMENT_MODIFICATION
                         "PATH=path_list_prepend:${CVC_UE_LIBCVC_PREFIX}/bin")
  endfunction()
  set(_net --net-allow https://cvcpkg.org --expect-data-ready 1)
  set(_drive --set swarm.lockstep=1 --expect-nodes 10 --expect-instances 60 --expect-moving 30)
  set(_swarm --set swarm.lockstep=1 --expect-nodes 10 --expect-instances 800 --expect-moving 400)
  set(_fleet --expect-nodes 1 --expect-vehicles 240 --expect-ticks 1 --expect-instances 240
             --expect-moving 120 --expect-textured land_terrain --expect-mesh rally_0_ball)
  cvc_ue_document_test(nav_city_drive_offline nav_city_drive ${_drive}
                       --expect-triangles 1000)
  cvc_ue_document_test(nav_city_swarm_offline nav_city_swarm ${_swarm}
                       --expect-triangles 1000)
  cvc_ue_document_test(nav_fleet_swarm_offline nav_fleet_swarm ${_fleet})
  cvc_ue_document_test(nav_city_drive nav_city_drive ${_net} ${_drive}
                       --expect-textured city_terrain --expect-models 60)
  cvc_ue_document_test(nav_city_swarm nav_city_swarm ${_net} ${_swarm}
                       --expect-textured city_terrain --expect-models 800)
  cvc_ue_document_test(nav_fleet_swarm nav_fleet_swarm ${_net} ${_fleet} --expect-models 240)

  # (The last --frames is the one that counts.)
  set(_live ${_net} --live 60 --frames 480 --expect-smooth 80)
  cvc_ue_document_test(nav_city_drive_live nav_city_drive ${_live} --expect-models 60
                       --expect-rolling 45)
  cvc_ue_document_test(nav_city_swarm_live nav_city_swarm ${_live} --expect-models 800
                       --expect-rolling 600)
  cvc_ue_document_test(nav_fleet_swarm_live nav_fleet_swarm ${_live} --expect-models 240
                       --expect-rolling 180)
  set_tests_properties(nav_city_drive_live nav_city_swarm_live nav_fleet_swarm_live
                       PROPERTIES RUN_SERIAL ON)
endif()

# --- staging into the plugin --------------------------------------------------------------------
# cvc_ue.dll and every DLL it loads from libcvc's prefix (not Windows' own, not the MSVC runtime),
# then libcvc's run-time data.
install(TARGETS cvc_ue
        RUNTIME_DEPENDENCIES
          DIRECTORIES "${CVC_UE_LIBCVC_PREFIX}/bin"
          # The MSVC runtime is the system's (the VC++ redistributable Unreal needs too).
          PRE_EXCLUDE_REGEXES "^api-ms-" "^ext-ms-" "^msvcp140" "^vcruntime140" "^vcomp140"
                              "^concrt140"
          POST_EXCLUDE_REGEXES "[/\\\\][Ss]ystem32[/\\\\]" "[/\\\\][Ss]ys[Ww][Oo][Ww]64[/\\\\]"
        RUNTIME DESTINATION Win64
        LIBRARY DESTINATION Win64
        ARCHIVE DESTINATION lib COMPONENT devel EXCLUDE_FROM_ALL)
install(DIRECTORY "${CVC_UE_LIBCVC_PREFIX}/share/libcvc/ariadne" DESTINATION share/libcvc)
install(DIRECTORY "${CVC_UE_LIBCVC_PREFIX}/share/cvc" DESTINATION share)
install(FILES "${CVC_UE_LIBCVC_PREFIX}/share/libcvc-deps/lockfile.yaml"
        DESTINATION share/libcvc-deps OPTIONAL)
