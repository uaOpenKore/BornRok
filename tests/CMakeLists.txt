# Dependency-free unit tests for core/. Built with a tiny in-tree harness
# (tests/microtest.hpp) so they run with nothing but a C++20 compiler.
# Out of the default build (S. 15.12), except the core-only build whose point the tests are; an existing build
# dir keeps CLIENT_BUILD_TESTS=ON in its cache, so this is what drops it from `cmake --build`.
if(CLIENT_CORE_ONLY)
  set(_tests_all "")
else()
  set(_tests_all EXCLUDE_FROM_ALL)
endif()
add_executable(client_core_tests ${_tests_all}
  test_main.cpp
  test_io.cpp
  test_math.cpp
  test_droptarget.cpp
  test_glyphfit.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/ui/EmbeddedFontSans.cpp  # the two faces test_glyphfit measures
  test_textcaret.cpp
  test_textfold.cpp
  test_upscalecachegrow.cpp
  test_drivermem.cpp
  test_detailgovernor.cpp
  test_routeplan.cpp
  test_bcsolid.cpp
  test_upscalesourceindex.cpp
  test_upscalepart.cpp
  test_sha512.cpp
  test_patcher.cpp
  test_ini.cpp
  test_spr.cpp
  test_sprdye.cpp
  test_act.cpp
  test_pngsprite.cpp
  test_spritecomposer.cpp
  test_gat.cpp
  test_gnd.cpp
  test_rsw.cpp
  test_rsm.cpp
  test_bmp.cpp
  test_tga.cpp
  test_imageio.cpp
  test_gr2.cpp
  test_particles.cpp
  test_groundmesh.cpp
  test_pointlights.cpp
  test_sunview.cpp
  test_clothsway.cpp
  test_expfloat.cpp
  test_skyclouds.cpp
  test_effectlights.cpp
  test_elementdye.cpp
  test_reliefcut.cpp
  test_modelmesh.cpp
  test_pathfind.cpp
  test_warplinks.cpp
  test_worldplace.cpp
  test_neighborground.cpp
  test_protocol.cpp
  test_bidi.cpp
  test_cluster.cpp
  test_jobnames.cpp
  test_skillnames.cpp
  test_skillcastdelay.cpp
  test_skilldesc.cpp
  test_grfalias.cpp
  test_mp3nametable.cpp
  test_resnametable.cpp
  test_exenametable.cpp
  test_clientinfo.cpp
  test_socket.cpp
  test_bproxy.cpp
  test_korefiles.cpp
  test_thread.cpp
  test_perf.cpp
  test_framepacer.cpp
  test_bcencode.cpp
  test_kernels.cpp
)
target_include_directories(client_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
# the BC7 reference decoder, to check what the encoder writes (test only)
target_sources(client_core_tests PRIVATE ${UARO_CLIENT_ROOT}/third_party/bc7enc/bc7decomp.cpp)
target_include_directories(client_core_tests PRIVATE ${UARO_CLIENT_ROOT}/third_party/bc7enc)
target_link_libraries(client_core_tests PRIVATE uaro::core uaro::formats uaro::world uaro::net uaro::patcher)
target_compile_definitions(client_core_tests PRIVATE UARO_VERSION_STR="${UARO_VERSION}")

# Resource-layer tests (GRF/VFS) build a synthetic GRF with zlib, so they need
# both the resource library and zlib. Added only when resource/ was built.
if(TARGET uaro::resource)
  target_sources(client_core_tests PRIVATE test_grf.cpp test_vfs.cpp test_assetregistry.cpp test_prepstats.cpp test_texdiskcache.cpp test_zip.cpp test_itemdb.cpp test_langtext.cpp test_contentroute.cpp
                 test_bodypalremap.cpp test_worldsheet_place.cpp test_nightwindows.cpp test_buildcalc.cpp)
  target_link_libraries(client_core_tests PRIVATE uaro::resource ZLIB::ZLIB)
endif()

add_test(NAME client_core_tests COMMAND client_core_tests)
