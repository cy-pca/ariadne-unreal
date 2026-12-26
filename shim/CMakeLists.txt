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
project(cvc_ue VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)

find_package(cvc 4.0.23 REQUIRED CONFIG)
# The prefix libcvc came from: its bin/ holds the DLLs cvc_ue.dll needs at run time.
get_filename_component(CVC_UE_LIBCVC_PREFIX "${cvc_DIR}/../../.." ABSOLUTE)
message(STATUS "cvc_ue: libcvc ${cvc_VERSION} from ${CVC_UE_LIBCVC_PREFIX}")

set(CVC_UE_PLUGIN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Plugins/AriadneUnreal")
set(CVC_UE_INCLUDE_DIR "${CVC_UE_PLUGIN_DIR}/Source/ThirdParty/CvcUe/include")
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  get_filename_component(_cvc_ue_stage "${CVC_UE_PLUGIN_DIR}/Binaries/ThirdParty/CvcUe" ABSOLUTE)
  set(CMAKE_INSTALL_PREFIX "${_cvc_ue_stage}" CACHE PATH "Where cmake --install stages" FORCE)
endif()

add_library(cvc_ue SHARED src/cvc_ue.cpp "${CVC_UE_INCLUDE_DIR}/cvc_ue.h")
target_include_directories(cvc_ue PUBLIC "$<BUILD_INTERFACE:${CVC_UE_INCLUDE_DIR}>")
target_link_libraries(cvc_ue PRIVATE cvc::cvc)
set_target_properties(cvc_ue PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
if(MSVC)
  target_compile_options(cvc_ue PRIVATE /W3 /utf-8 /permissive- /Zc:__cplusplus /EHsc)
endif()

add_executable(cvc_ue_report tests/cvc_ue_report.c)
target_link_libraries(cvc_ue_report PRIVATE cvc_ue)

# --- tests --------------------------------------------------------------------------------------
# The nav documents are libcvc's examples (examples/ariadne/documents at the installed version):
# point CVC_UE_DOCUMENTS_DIR at them (tools/fetch-nav-documents.sh fetches them). The first run
# downloads the Austin bundle and the Humvee from cvcpkg.org; later runs read the local cache.
set(CVC_UE_DOCUMENTS_DIR "" CACHE PATH "Directory holding libcvc's nav_*.ari example documents")
enable_testing()
if(CVC_UE_DOCUMENTS_DIR)
  set(_env "PATH=path_list_prepend:${CVC_UE_LIBCVC_PREFIX}/bin")
  add_test(NAME nav_city_drive
           COMMAND cvc_ue_report --quiet --net-allow https://cvcpkg.org --frames 120
                   --expect-nodes 10 --expect-data-ready 1
                   "${CVC_UE_DOCUMENTS_DIR}/nav_city_drive.ari")
  add_test(NAME nav_fleet_swarm
           COMMAND cvc_ue_report --quiet --net-allow https://cvcpkg.org --frames 120
                   --expect-nodes 1 --expect-data-ready 1 --expect-vehicles 1 --expect-ticks 1
                   "${CVC_UE_DOCUMENTS_DIR}/nav_fleet_swarm.ari")
  set_tests_properties(nav_city_drive nav_fleet_swarm PROPERTIES
                       ENVIRONMENT_MODIFICATION "${_env}" TIMEOUT 1200)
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
