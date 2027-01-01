# ---------------------------------------------------------------------------
# Console backend switch (console-port prep). Empty = desktop/SDL (default): NOTHING
# changes. When a console toolchain sets it (prospero/nx/xbox), we define CLIENT_CONSOLE
# so the engine routes user data (configs/saves) through the ConsoleServices container
# API -- the console's dedicated storage -- instead of loose files. Must be set BEFORE the
# targets below so add_compile_definitions applies to them. See docs/console-port-plan-km.md.
# ---------------------------------------------------------------------------
set(CLIENT_CONSOLE_BACKEND "" CACHE STRING "Console backend (prospero/nx/xbox); empty = desktop. Defines CLIENT_CONSOLE.")
if(CLIENT_CONSOLE_BACKEND)
  add_compile_definitions(CLIENT_CONSOLE=1 CLIENT_CONSOLE_BACKEND_NAME="${CLIENT_CONSOLE_BACKEND}")
  message(STATUS "Console backend: ${CLIENT_CONSOLE_BACKEND} (CLIENT_CONSOLE defined -- user data via ConsoleServices)")
endif()

# The version string (VERSION, read in the root CMakeLists.txt): a file that starts to use it goes into this list.
set_property(SOURCE main.cpp net/Protocol.cpp game/LoginScene.cpp game/GameScene.cpp
  APPEND PROPERTY COMPILE_DEFINITIONS UARO_VERSION_STR="${UARO_VERSION}")

# ---------------------------------------------------------------------------
# core: dependency-free foundation (math, io, log, time, events).
# Always built; safe to compile with nothing but a C++20 compiler.
# ---------------------------------------------------------------------------
add_library(client_core STATIC
  core/simd/Kernels.cpp
  core/simd/KernelsBase.cpp
  core/Log.cpp
  core/compress/Lz4.cpp
  core/time/Clock.cpp
  core/thread/ThreadRole.cpp
  core/crypto/Sha512.cpp
  core/SysMem.cpp
  core/BcEncode.cpp
  core/text/Bidi.cpp
  ${UARO_CLIENT_ROOT}/third_party/bc7enc/bc7enc.cpp  # BC7 for the lazy upscale's sprites / UI (S. 20.12)
)
target_include_directories(client_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(client_core PRIVATE ${UARO_CLIENT_ROOT}/third_party/bc7enc)
target_compile_features(client_core PUBLIC cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(client_core PUBLIC Threads::Threads)
add_library(uaro::core ALIAS client_core)
# The AVX2 build of the CPU kernels, in the same exe (S. 17.12: one BornRok.exe for old and new CPUs; Kernels.cpp
# picks it by cpuid). x86/x64 desktop only: no AVX2 on ARM, and macOS may build a universal arm64+x86_64 binary.
set(CLIENT_TARGET_X86 OFF)
if(CMAKE_GENERATOR_PLATFORM)  # multi-config VS: trust the -A platform (x64 / Win32 / ARM64)
  if(CMAKE_GENERATOR_PLATFORM MATCHES "^(x64|Win32)$")
    set(CLIENT_TARGET_X86 ON)
  endif()
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "(x86_64|AMD64|amd64|i[3-6]86|x86)")
  set(CLIENT_TARGET_X86 ON)
endif()
option(CLIENT_KERNELS_AVX2 "Build the AVX2 variant of the CPU kernels into the exe (picked at run time)" ON)
if(CLIENT_KERNELS_AVX2 AND CLIENT_TARGET_X86 AND NOT APPLE AND NOT ANDROID AND NOT CLIENT_CONSOLE_BACKEND)
  target_sources(client_core PRIVATE core/simd/KernelsAvx2.cpp)
  if(MSVC)
    # /fp:precise (the default) keeps a*b+c unfused under /arch:AVX2: the same results as the baseline kernels
    set_source_files_properties(core/simd/KernelsAvx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
  else()
    set_source_files_properties(core/simd/KernelsAvx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-ffp-contract=off")
  endif()
  set_source_files_properties(core/simd/Kernels.cpp PROPERTIES COMPILE_DEFINITIONS UARO_KERNELS_AVX2=1)
endif()

# ---------------------------------------------------------------------------
# resource: GRF archive reader + virtual filesystem. Depends only on core + zlib
# (no SDL/bgfx), so it is built and unit-tested in the offline/core-only config
# too, whenever zlib is available.
# ---------------------------------------------------------------------------
find_package(ZLIB GLOBAL)  # GLOBAL so tests/ (a sibling scope) sees ZLIB::ZLIB
if(NOT ZLIB_FOUND AND CLIENT_CONSOLE_BACKEND)
  # Console cross-build: vcpkg can't build zlib for the vendor triplet, but the vendor SDK ships
  # zlib.h (already on the toolchain's include path). Provide a HEADER-ONLY ZLIB::ZLIB so the
  # resource layer COMPILES now; the real libz is resolved at the final-title LINK -- the same
  # deferred stage as the vendor GPU backend (NVN/AGC/GNM). A desktop build never reaches here
  # (ZLIB_FOUND via vcpkg). Provide a real libz for the shipping title.
  find_path(UARO_CONSOLE_ZLIB_H zlib.h)
  if(UARO_CONSOLE_ZLIB_H)
    add_library(ZLIB::ZLIB INTERFACE IMPORTED GLOBAL)
    set_target_properties(ZLIB::ZLIB PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${UARO_CONSOLE_ZLIB_H}")
    set(ZLIB_FOUND TRUE)
    message(STATUS "zlib: vendor SDK header at ${UARO_CONSOLE_ZLIB_H} -> ZLIB::ZLIB header-only "
                   "(compiles now; link a real libz at the title stage)")
  endif()
endif()
if(ZLIB_FOUND)
  add_library(client_resource STATIC
    resource/Grf.cpp
    resource/PosFile.cpp
    resource/GrfDecrypt.cpp
    resource/Zip.cpp
    resource/Cp949.cpp
    resource/Vfs.cpp
    resource/AssetRegistry.cpp
    resource/TexDiskCache.cpp
    resource/ContentRoute.cpp
    resource/ItemDb.cpp
    resource/LangText.cpp
    resource/LegacyCodepages.cpp
    resource/EmbeddedQuestTitles.cpp
    resource/EmbeddedItemWeights.cpp
    resource/EmbeddedItemLooks.cpp
    resource/EmbeddedMvpSpawns.cpp
    resource/EmbeddedReference.cpp
    resource/EmbeddedCalc.cpp   # the build calculator (S. 2027-01-01)
    resource/BuildCalc.cpp
    resource/CraftCalc.cpp
    resource/EmbeddedSkillTree.cpp
    resource/EmbeddedWorldSheet.cpp
    resource/EmbeddedWorldAtlas.cpp
    resource/LuaTables.cpp
    resource/GrfData.cpp
    resource/CardIllust.cpp
    resource/CardIllustKr.cpp
    resource/BodyPalRemapTable.cpp
  )
  target_include_directories(client_resource PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(client_resource PUBLIC uaro::core PRIVATE ZLIB::ZLIB uaro::lua51)
  add_library(uaro::resource ALIAS client_resource)
else()
  message(WARNING "ZLIB not found: resource/ (GRF/VFS) will not be built")
endif()

# ---------------------------------------------------------------------------
# formats: asset-format parsers (SPR now; ACT/GND/GAT/RSW/RSM later). core only,
# so it builds and is unit-tested in the offline/core-only config.
# ---------------------------------------------------------------------------
add_library(client_formats STATIC
  formats/Spr.cpp
  formats/SprDye.cpp
  formats/Act.cpp
  formats/PngSprite.cpp
  formats/Str.cpp
  formats/Evff.cpp
  formats/Gat.cpp
  formats/Gnd.cpp
  formats/Rsw.cpp
  formats/Rsm.cpp
  formats/Bmp.cpp
  formats/Tga.cpp
  formats/Imf.cpp
  formats/Flc.cpp
  formats/Png.cpp
  formats/Webp.cpp
  formats/ImageIO.cpp
  formats/Gr2.cpp
  formats/Gr2Oodle.cpp
)
target_include_directories(client_formats PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_formats PUBLIC uaro::core)
# libwebp: optional HD image format (.webp — smaller than PNG, alpha supported). Without it
# decodeImage simply won't handle WebP (Webp::decode returns nullopt); other formats unaffected.
# On the Windows/console presets the triplet is *-windows-static, so vcpkg builds libwebp as a static
# archive and this find_package pulls the static WebP::* targets -> libwebp is baked into the exe (no
# DLL). NOT QUIET so the configure log clearly shows found/not-found (S.: "добавь libwebp в статичную
# линковку" -- confirm the static target actually resolves).
find_package(WebP CONFIG)
if(NOT WebP_FOUND)
  find_package(WebP)          # module mode (system FindWebP, if any)
endif()
message(STATUS "webp: WebP_FOUND=${WebP_FOUND} WebP_DIR=${WebP_DIR}")
set(UARO_WEBP_TARGET "")
foreach(_wt WebP::webpdecoder WebP::webp WebP::libwebp WebP::libwebpdecoder webp webpdecoder)
  if(NOT UARO_WEBP_TARGET AND TARGET ${_wt})
    set(UARO_WEBP_TARGET ${_wt})
  endif()
endforeach()
# Fallback 1: no CMake package target -> find the lib+header by hand (also covers the vcpkg static
# tree directly) so webp still enables instead of silently ignoring every .webp override.
if(NOT UARO_WEBP_TARGET)
  find_library(UARO_WEBP_LIB NAMES webp libwebp webpdecoder libwebpdecoder)
  find_path(UARO_WEBP_INC NAMES webp/decode.h)
  if(UARO_WEBP_LIB AND UARO_WEBP_INC)
    set(UARO_WEBP_TARGET "${UARO_WEBP_LIB}")
    set(UARO_WEBP_MANUAL_INC "${UARO_WEBP_INC}")
    # static libwebp needs sharpyuv too; link it if it sits alongside.
    find_library(UARO_SHARPYUV_LIB NAMES sharpyuv libsharpyuv)
    if(UARO_SHARPYUV_LIB)
      list(APPEND UARO_WEBP_TARGET "${UARO_SHARPYUV_LIB}")
    endif()
  endif()
endif()
# Fallback 2: pkg-config (system libwebp on Linux/macOS).
if(NOT UARO_WEBP_TARGET)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(UARO_WEBP_PC QUIET libwebp)
    if(UARO_WEBP_PC_FOUND)
      set(UARO_WEBP_TARGET "${UARO_WEBP_PC_LINK_LIBRARIES}")
      set(UARO_WEBP_MANUAL_INC "${UARO_WEBP_PC_INCLUDE_DIRS}")
    endif()
  endif()
endif()
if(UARO_WEBP_TARGET)
  # The decode preference lives in readPreferPng (client_resource), so BOTH libs need the flag: the
  # resource lib to gate the .webp preference, the formats lib to compile the actual decoder.
  target_compile_definitions(client_formats PRIVATE CLIENT_WITH_WEBP=1)
  target_compile_definitions(client_resource PRIVATE CLIENT_WITH_WEBP=1)
  target_link_libraries(client_formats PRIVATE ${UARO_WEBP_TARGET})
  if(UARO_WEBP_MANUAL_INC)
    target_include_directories(client_formats PRIVATE ${UARO_WEBP_MANUAL_INC})
  endif()
  message(STATUS "webp: ${UARO_WEBP_TARGET} -> .webp images ENABLED")
else()
  # No libwebp: readPreferPng must NOT prefer a .webp it cannot decode (that rendered every override
  # as a white/undecodable texture). Without the flag it falls back to .png/.bmp -> correct render.
  message(STATUS "webp: libwebp not found -> .webp preference DISABLED (PNG/BMP/TGA still work)")
endif()

add_library(uaro::formats ALIAS client_formats)

# ---------------------------------------------------------------------------
# world: builds renderable geometry from parsed assets (GND -> ground mesh).
# core + formats only (no SDL/bgfx), so it builds and is tested offline.
# ---------------------------------------------------------------------------
add_library(client_world STATIC
  world/GroundMesh.cpp
  world/WaterShore.cpp
  world/ModelMesh.cpp
  world/ModelFoot.cpp
  world/ClothSway.cpp
  world/SkyClouds.cpp
  world/ReliefCut.cpp
  world/SpriteComposer.cpp
  world/Pathfind.cpp
  world/RoutePlan.cpp
  world/WarpLinks.cpp
  world/WarpRunIn.cpp
  world/WorldPlace.cpp
  world/NeighborGround.cpp
)
target_include_directories(client_world PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_world PUBLIC uaro::core uaro::formats)
add_library(uaro::world ALIAS client_world)

# MapLoader pulls assets through the VFS (resource layer), so it is compiled only
# when zlib/resource are available.
if(TARGET uaro::resource)
  target_sources(client_world PRIVATE world/MapLoader.cpp world/NightWindows.cpp world/TownLamps.cpp world/EmbeddedNightWindows.cpp)
  target_link_libraries(client_world PUBLIC uaro::resource)
endif()

# ---------------------------------------------------------------------------
# net: cross-platform TCP sockets + the login/char/map packet codec + clientinfo
# parsing. core only (plus the OS socket lib), so the codec is unit-tested offline.
# ---------------------------------------------------------------------------
add_library(client_net STATIC
  net/Socket.cpp
  net/Connection.cpp
  net/BProxyMirror.cpp
  net/BProxy.cpp
  bot/KoreFiles.cpp
  net/Protocol.cpp
  net/PacketTable.cpp
  net/ClientInfo.cpp
  net/JobNames.cpp
  net/SkillNames.cpp
  net/SkillCastDelay.cpp
)
target_include_directories(client_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_net PUBLIC uaro::core)
if(WIN32)
  target_link_libraries(client_net PUBLIC ws2_32 iphlpapi)
endif()
add_library(uaro::net ALIAS client_net)

# ---------------------------------------------------------------------------
# patcher: pre-game updater core (manifest parse + platform id). Depends on core
# only, so it builds and is unit-tested in the offline config. The HTTP layer
# (libcurl) + the in-client UI phase are added in the full build below.
# ---------------------------------------------------------------------------
add_library(client_patcher STATIC
  patcher/PatchManifest.cpp
  patcher/LocalReuse.cpp
  patcher/PlatformId.cpp
  patcher/ContentQuality.cpp
  patcher/PatcherConfig.cpp
  patcher/GDriveUrl.cpp
)
target_include_directories(client_patcher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_patcher PUBLIC uaro::core)
add_library(uaro::patcher ALIAS client_patcher)

if(CLIENT_CORE_ONLY)
  message(STATUS "uaRO client: core-only build, skipping platform/render/app")
  return()
endif()

if(NOT TARGET uaro::resource)
  message(FATAL_ERROR "ZLIB is required for the full client build (resource layer)")
endif()

# ---------------------------------------------------------------------------
# Full build: pull in windowing + rendering backends.
# ---------------------------------------------------------------------------
# Xbox (UWP / Dev Mode): the native WinRT backend (platform/winrt/) replaces the SDL platform layer,
# so SDL is not needed and audio is stubbed for the first bring-up. Selected by
# CLIENT_CONSOLE_BACKEND=xbox (which also defines CLIENT_CONSOLE). Needs a WindowsStore toolchain
# (CMAKE_SYSTEM_NAME=WindowsStore) + C++/WinRT. See the "xbox-uwp" preset + docs/xbox-uwp-build-km.md.
set(CLIENT_XBOX OFF)
if(CLIENT_CONSOLE_BACKEND STREQUAL "xbox")
  set(CLIENT_XBOX ON)
  add_compile_definitions(CLIENT_UWP=1)  # RenderDevice -> Direct3D12; applies to targets defined below
  # C++/WinRT (winrt/base.h) picks <coroutine> vs the deprecated <experimental/coroutine> by the C++
  # level (__cpp_lib_coroutine / _MSVC_LANG / __cplusplus). The UWP project defaults can drop the
  # standard back below C++20, and MSVC also leaves __cplusplus at 199711 without /Zc:__cplusplus, so
  # cppwinrt pulled <experimental/coroutine> (which errors without /await). Force C++20 + real
  # __cplusplus on every xbox TU so it selects the standard <coroutine>.
  add_compile_options(/std:c++20 /Zc:__cplusplus)
  message(STATUS "uaRO: Xbox UWP target (WinRT platform, SDL disabled, audio stubbed)")
endif()

# Native consoles (Nintendo Switch / PlayStation): like Xbox they SWAP the platform TU (console/<vendor>/
# instead of platform/sdl/) and drop SDL, but they keep an ordinary main()/nnMain() entry (no UWP/WinRT).
# Selected by CLIENT_CONSOLE_BACKEND=nx|prospero|orbis. The vendor SDK toolchain is supplied by the
# licensee (see the "nx"/"prospero" presets + docs/switch-build-km.md, docs/ps-build-km.md). The
# console/<vendor>/*.cpp files carry `// TODO(SDK):` markers the licensee fills before building.
set(CLIENT_NX OFF)
set(CLIENT_PROSPERO OFF)   # PS5
set(CLIENT_ORBIS OFF)      # PS4
if(CLIENT_CONSOLE_BACKEND STREQUAL "nx")
  set(CLIENT_NX ON)
  add_compile_definitions(CLIENT_NX=1)
  message(STATUS "uaRO: Nintendo Switch target (console/nx platform, NVN renderer, SDL disabled)")
elseif(CLIENT_CONSOLE_BACKEND STREQUAL "prospero")
  set(CLIENT_PROSPERO ON)
  add_compile_definitions(CLIENT_PROSPERO=1)
  message(STATUS "uaRO: PlayStation 5 target (console/prospero platform, AGC renderer, SDL disabled)")
elseif(CLIENT_CONSOLE_BACKEND STREQUAL "orbis")
  set(CLIENT_ORBIS ON)
  add_compile_definitions(CLIENT_ORBIS=1)
  message(STATUS "uaRO: PlayStation 4 target (console/prospero platform, GNM renderer, SDL disabled)")
endif()
# True for any backend that provides its own Platform/Window TU and must not link SDL.
if(CLIENT_NX OR CLIENT_PROSPERO OR CLIENT_ORBIS)
  set(CLIENT_CONSOLE_NATIVE ON)
else()
  set(CLIENT_CONSOLE_NATIVE OFF)
endif()

if(NOT CLIENT_XBOX AND NOT CLIENT_CONSOLE_NATIVE)
  find_package(SDL3 CONFIG REQUIRED)
endif()
find_package(bgfx CONFIG REQUIRED)

# Patcher HTTP layer (libcurl). Added to the patcher lib only in the full build,
# where curl is available; the core-only test build skips it.
# CONFIG first (vcpkg); the module FindCURL covers a system curl built with autotools (no CURLConfig.cmake),
# e.g. the Freedesktop SDK the Flathub source build uses.
find_package(CURL CONFIG QUIET)
if(NOT TARGET CURL::libcurl)
  find_package(CURL MODULE REQUIRED)
endif()
target_sources(client_patcher PRIVATE net/Http.cpp patcher/PatchRunner.cpp)
target_link_libraries(client_patcher PUBLIC CURL::libcurl)

# platform: the concrete Platform::*/Window::* the engine links (compile-time swap, no vtable).
# Desktop/Android = SDL3; Xbox = native WinRT (platform/winrt/) + no SDL link.
if(CLIENT_XBOX)
  add_library(client_platform STATIC
    platform/winrt/WinrtPlatform.cpp
    platform/winrt/WinrtConsoleServices.cpp
    platform/ConsoleServices.cpp   # desktop file-backed impl kept as the default before install
  )
  target_include_directories(client_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  # windowsapp = the C++/WinRT umbrella import lib (CoreWindow, Gaming.Input, Storage, Display).
  target_link_libraries(client_platform PUBLIC uaro::core PRIVATE windowsapp)
elseif(CLIENT_CONSOLE_NATIVE)
  # Native console: the vendor backend under console/<vendor>/ supplies Platform/Window/fs +
  # ConsoleServices. These files carry `// TODO(SDK):` markers; the licensee links the vendor SDK
  # (the include dirs/libs come from the SDK toolchain file the "nx"/"prospero" preset points at).
  if(CLIENT_NX)
    set(_console_dir ${UARO_CLIENT_ROOT}/console/nx)
    set(_console_srcs ${_console_dir}/NxPlatform.cpp ${_console_dir}/NxConsoleServices.cpp)
  else()  # prospero (PS5) or orbis (PS4) — same PlayStation slot
    set(_console_dir ${UARO_CLIENT_ROOT}/console/prospero)
    set(_console_srcs ${_console_dir}/PsPlatform.cpp ${_console_dir}/PsConsoleServices.cpp)
  endif()
  add_library(client_platform STATIC
    ${_console_srcs}
    platform/ConsoleServices.cpp   # desktop file-backed impl kept as the default before install
  )
  # The console TUs include our headers ("platform/..", "core/..") AND their own (NxConsoleServices.hpp);
  # expose both the src root and the vendor dir. Vendor SDK includes/libs are injected by the toolchain.
  target_include_directories(client_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${_console_dir})
  target_link_libraries(client_platform PUBLIC uaro::core)
else()
  add_library(client_platform STATIC
    platform/sdl/SdlPlatform.cpp
    platform/sdl/SysInfo.cpp       # OS / CPU / GPU driver / display facts for the log (S. 19.12)
    platform/ConsoleServices.cpp   # console-port prep: lifecycle/save/user, desktop = file-backed no-op
  )
  target_include_directories(client_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(client_platform PUBLIC uaro::core PRIVATE SDL3::SDL3)
endif()
add_library(uaro::platform ALIAS client_platform)

# render: bgfx implementation of the render abstraction
add_library(client_render STATIC
  render/RenderDevice.cpp
  render/VulkanProbe.cpp   # Vulkan driver version for the log (S. 19.12)
  render/SpriteBatch.cpp
  render/EmbeddedShaders.cpp
  render/SharedTextures.cpp
  render/Xbr.cpp
)
target_include_directories(client_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# bgfx is PUBLIC: render's public headers (SpriteBatch.hpp/Texture.hpp) expose
# bgfx types, so consumers (client_app) need bgfx's include directories too.
target_link_libraries(client_render PUBLIC uaro::core bgfx::bgfx bgfx::bx bgfx::bimg)
if(ANDROID)
  target_link_libraries(client_render PUBLIC android)  # ANativeWindow_acquire / _release
endif()
add_library(uaro::render ALIAS client_render)

# upscale: the lazy neural x2 (S. 20.12, docs/specs/2026-12-20-lazy-upscale-design.md) -- waifu2x cunet on ncnn's own
# Vulkan device. PC only (Windows x64 / Linux / macOS / ChromeOS): with ncnn found (vcpkg ncnn[vulkan]) it is built
# with CLIENT_WITH_UPSCALE, otherwise (Android, iOS, consoles, no ncnn) the same API compiles as a no-op. Windows ARM64
# has no ncnn (vcpkg): there the upscale runs on DirectML alone (S. 22.12 «да нужен»), see CLIENT_UPSCALE_DML below.
option(CLIENT_WITH_UPSCALE "Build the lazy neural upscale (needs ncnn with Vulkan)" ON)
set(_upscale_sources upscale/Upscaler.cpp)
set(_upscale_on OFF)
set(_upscale_ncnn OFF)
set(_win_arm64 OFF)
if(WIN32 AND (CMAKE_GENERATOR_PLATFORM MATCHES "ARM64|arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64"))
  set(_win_arm64 ON)
endif()
if(CLIENT_WITH_UPSCALE AND NOT ANDROID AND NOT IOS AND NOT CLIENT_XBOX AND NOT CLIENT_CONSOLE_BACKEND)
  find_package(ncnn CONFIG QUIET)
  if(ncnn_FOUND)
    set(_upscale_on ON)
    set(_upscale_ncnn ON)
    list(APPEND _upscale_sources upscale/UpscaleModel.cpp upscale/UpscaleModel0.cpp upscale/UpscaleModel1.cpp
                                 upscale/UpscaleModel2.cpp)
  elseif(_win_arm64 AND NOT WINDOWS_STORE AND (NOT DEFINED CLIENT_UPSCALE_DML OR CLIENT_UPSCALE_DML))
    set(_upscale_on ON)  # DirectML only (the runtime below)
    message(STATUS "Lazy upscale: Windows ARM64 -- DirectML only (no ncnn)")
  else()
    message(STATUS "Lazy upscale: ncnn not found -- built without it (vcpkg: ncnn[vulkan])")
  endif()
endif()
add_library(client_upscale STATIC ${_upscale_sources})
target_include_directories(client_upscale PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_upscale PUBLIC uaro::core uaro::resource)
if(_upscale_on)
  target_compile_definitions(client_upscale PRIVATE CLIENT_WITH_UPSCALE=1)
  if(_upscale_ncnn)
    target_compile_definitions(client_upscale PRIVATE UARO_UPSCALE_NCNN=1)
    target_link_libraries(client_upscale PRIVATE ncnn)
    message(STATUS "Lazy upscale: on (ncnn ${ncnn_VERSION})")
  endif()
endif()
add_library(uaro::upscale ALIAS client_upscale)

# DirectML for the upscale on Windows x64 (S. 21.12: 4.5-4.9 ms a tile on a 780M against ~13-14 ms on ncnn Vulkan).
# Only the exe is handed out (S. 21.12 «никаких доп папок»): onnxruntime.dll, DirectML.dll and the ONNX model go INTO
# the exe as RCDATA resources; the client writes them out to <data dir>/cache/ml/<tag>/ and loads them from there.
# The two DLLs come from the official NuGet packages (hash-checked), once per build dir; only the C API header is in
# the tree (third_party/onnxruntime, MIT). Without them the client keeps ncnn Vulkan.
set(_upscale_ml_dir "")
option(CLIENT_UPSCALE_DML "Windows x64 / ARM64: the upscale on DirectML (ONNX Runtime inside the exe)" ON)
if(_upscale_on AND WIN32 AND CLIENT_UPSCALE_DML)
  target_include_directories(client_upscale PRIVATE ${UARO_CLIENT_ROOT}/third_party/onnxruntime/include)
  set(_upscale_ml_dir "${CMAKE_BINARY_DIR}/ml-runtime")
  set(_ort_ver "1.24.4")  # must offer ORT_API_VERSION of third_party/onnxruntime/include (24)
  set(_dml_ver "1.15.4")
  set(_nuget "https://api.nuget.org/v3-flatcontainer")
  # the same two packages carry both arches: runtimes/win-arm64/native + bin/arm64-win (S. 22.12)
  if(_win_arm64)
    set(_ort_rid "win-arm64")
    set(_dml_rid "arm64-win")
    set(_upscale_ml_dir "${CMAKE_BINARY_DIR}/ml-runtime-arm64")
    set(_ml_tag_arch "-arm64")  # its own cache/ml/<tag>/ (x64 keeps its tag: no re-extract there)
  else()
    set(_ml_tag_arch "")
    set(_ort_rid "win-x64")
    set(_dml_rid "x64-win")
  endif()
  if(NOT EXISTS "${_upscale_ml_dir}/onnxruntime.dll" OR NOT EXISTS "${_upscale_ml_dir}/DirectML.dll")
    message(STATUS "Lazy upscale: fetching ONNX Runtime ${_ort_ver} (DirectML) + DirectML ${_dml_ver} from NuGet")
    file(DOWNLOAD "${_nuget}/microsoft.ml.onnxruntime.directml/${_ort_ver}/microsoft.ml.onnxruntime.directml.${_ort_ver}.nupkg"
         "${_upscale_ml_dir}/ort.nupkg" STATUS _st
         EXPECTED_HASH SHA256=57e9f11b73437bef7a309496135d4c1f96b1a8e9ddba60013fa27bfc1d788681)
    file(DOWNLOAD "${_nuget}/microsoft.ai.directml/${_dml_ver}/microsoft.ai.directml.${_dml_ver}.nupkg"
         "${_upscale_ml_dir}/dml.nupkg" STATUS _st2
         EXPECTED_HASH SHA256=4e7cb7ddce8cf837a7a75dc029209b520ca0101470fcdf275c1f49736a3615b9)
    file(ARCHIVE_EXTRACT INPUT "${_upscale_ml_dir}/ort.nupkg" DESTINATION "${_upscale_ml_dir}/x"
         PATTERNS "runtimes/${_ort_rid}/native/onnxruntime.dll")
    file(ARCHIVE_EXTRACT INPUT "${_upscale_ml_dir}/dml.nupkg" DESTINATION "${_upscale_ml_dir}/x"
         PATTERNS "bin/${_dml_rid}/DirectML.dll")
    file(COPY_FILE "${_upscale_ml_dir}/x/runtimes/${_ort_rid}/native/onnxruntime.dll" "${_upscale_ml_dir}/onnxruntime.dll")
    file(COPY_FILE "${_upscale_ml_dir}/x/bin/${_dml_rid}/DirectML.dll" "${_upscale_ml_dir}/DirectML.dll")
    file(REMOVE_RECURSE "${_upscale_ml_dir}/x")
    file(REMOVE "${_upscale_ml_dir}/ort.nupkg" "${_upscale_ml_dir}/dml.nupkg")  # 200 MB of other arches / pdbs
  endif()
  foreach(_m cunet_noise3_x2_132.onnx cunet_noise3_x2_100.onnx)  # the 96 and the 64 px tile
    file(COPY_FILE "${UARO_CLIENT_ROOT}/assets/upscale/${_m}" "${_upscale_ml_dir}/${_m}" ONLY_IF_DIFFERENT)
  endforeach()
  target_compile_definitions(client_upscale PRIVATE UARO_UPSCALE_ML_TAG="ort${_ort_ver}-dml${_dml_ver}${_ml_tag_arch}")
  # IDs as Upscaler.cpp's kResOrt / kResDml / kResModel / kResModel64
  file(TO_CMAKE_PATH "${_upscale_ml_dir}" _mlp)
  file(WRITE "${CMAKE_BINARY_DIR}/upscale_ml.rc"
       "7001 RCDATA \"${_mlp}/onnxruntime.dll\"\n7002 RCDATA \"${_mlp}/DirectML.dll\"\n"
       "7003 RCDATA \"${_mlp}/cunet_noise3_x2_132.onnx\"\n7004 RCDATA \"${_mlp}/cunet_noise3_x2_100.onnx\"\n")
  message(STATUS "Lazy upscale: DirectML runtime from ${_upscale_ml_dir}, embedded in the exe")
endif()

# audio: SFX + BGM (#103) on plain SDL3 core audio + vendored dr_wav/dr_mp3 (single-header,
# public-domain decoders shipped in audio/). No SDL_mixer dependency: SDL3 (already required for
# the full build) is the only link. ON by default (S.: "делай чтобы собиралось со звуком"). With
# the option OFF the module compiles as a silent stub, so the client always builds either way.
option(CLIENT_WITH_AUDIO "Build with audio (SFX + BGM, SDL3 + dr_wav/dr_mp3)" ON)
add_library(client_audio STATIC audio/Audio.cpp)
target_include_directories(client_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_audio PUBLIC uaro::core uaro::resource uaro::formats)
if(CLIENT_WITH_AUDIO AND NOT CLIENT_XBOX AND NOT CLIENT_CONSOLE_NATIVE)  # Xbox/console: SDL audio absent -> silent stub for the first bring-up (vendor audio wired later)
  target_link_libraries(client_audio PRIVATE SDL3::SDL3)
  target_compile_definitions(client_audio PRIVATE CLIENT_WITH_AUDIO=1)
elseif(CLIENT_WITH_AUDIO AND CLIENT_XBOX)
  # Xbox / UWP: SDL3 dropped its WinRT backend, so there is no SDL audio device here. Drive the
  # in-box XAudio2 (xaudio2_9) instead -- same vendored dr_wav/dr_mp3/dr_flac decode, but XAudio2
  # source voices do the per-clip resample + mix + volume that SDL_AudioStream did on desktop. This
  # is what turns the "test package without sound" into a full one (S. 2026-07-29). No extra
  # capability is needed for playback; the BGM/wav packs already ship baked in the appx.
  target_compile_definitions(client_audio PRIVATE CLIENT_AUDIO_XAUDIO2=1)
  target_link_libraries(client_audio PRIVATE xaudio2)
endif()
add_library(uaro::audio ALIAS client_audio)

# ui: embedded bitmap font + immediate-mode widgets + original login skin loader
# (UiSkin pulls UI bitmaps through the VFS and decodes them with the BMP parser).
add_library(client_ui STATIC
  ui/Font.cpp
  ui/EmbeddedFont.cpp
  ui/EmbeddedFontSans.cpp
  ui/EmbeddedFonts.cpp
  ui/EmbeddedFontTc.cpp
  # CJKFULL begin (tools/gen_embedded_font_cjk_full.py)
  ui/EmbeddedFontCjkFull.cpp
  ui/EmbeddedFontCjkFull00.cpp
  ui/EmbeddedFontCjkFull01.cpp
  ui/EmbeddedFontCjkFull02.cpp
  ui/EmbeddedFontCjkFull03.cpp
  ui/EmbeddedFontCjkFull04.cpp
  ui/EmbeddedFontCjkFull05.cpp
  ui/EmbeddedFontCjkFull06.cpp
  ui/EmbeddedFontCjkFull07.cpp
  ui/EmbeddedFontCjkFull08.cpp
  # CJKFULL end
  ui/Widgets.cpp
  ui/UiSkin.cpp
  ui/UiStyle.cpp
)
target_include_directories(client_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(client_ui PUBLIC uaro::core uaro::render uaro::resource uaro::formats)
# HarfBuzz: text shaping for complex scripts (Arabic joining, Thai marks, Devanagari conjuncts) + RTL.
# Optional -- without it Font falls back to the naive per-codepoint path (glyphs show but unshaped).
find_package(harfbuzz CONFIG QUIET)
if(NOT TARGET harfbuzz::harfbuzz)   # system HarfBuzz (no CMake config): pkg-config
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(UARO_HB_PC QUIET IMPORTED_TARGET GLOBAL harfbuzz)
    if(UARO_HB_PC_FOUND)
      add_library(harfbuzz::harfbuzz ALIAS PkgConfig::UARO_HB_PC)
    endif()
  endif()
endif()
if(TARGET harfbuzz::harfbuzz)
  target_link_libraries(client_ui PRIVATE harfbuzz::harfbuzz)
  target_compile_definitions(client_ui PRIVATE CLIENT_WITH_HARFBUZZ=1)
  message(STATUS "uaRO ui: HarfBuzz found -> complex-script shaping ENABLED")
else()
  message(STATUS "uaRO ui: HarfBuzz not found -> text shaping disabled (glyphs still render)")
endif()
add_library(uaro::ui ALIAS client_ui)

# The UI translation tables are BAKED into the exe via app/EmbeddedTexts.cpp (generated from
# assets/texts/*.cfg by tools/gen_embedded_texts.py). Regenerate it at build time whenever a .cfg
# changes, so editing a translation and rebuilding is enough — no manual codegen step (S.: "почему
# тексты не изменились" = a stale committed EmbeddedTexts.cpp). Guarded on Python: if the interpreter
# isn't found, fall back to the committed file as-is.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  file(GLOB UARO_TEXT_CFGS "${UARO_CLIENT_ROOT}/assets/texts/*.cfg")
  add_custom_command(
    OUTPUT "${UARO_CLIENT_ROOT}/src/app/EmbeddedTexts.cpp"
    COMMAND ${Python3_EXECUTABLE} "${UARO_CLIENT_ROOT}/tools/gen_embedded_texts.py"
            "${UARO_CLIENT_ROOT}/assets/texts" "${UARO_CLIENT_ROOT}/src/app/EmbeddedTexts.cpp"
    DEPENDS ${UARO_TEXT_CFGS} "${UARO_CLIENT_ROOT}/tools/gen_embedded_texts.py"
    COMMENT "Regenerating embedded UI text tables from assets/texts/*.cfg"
    VERBATIM)
endif()

# app + game: lifecycle, loop, scenes (boot/login/char-select/in-game)
add_library(client_app STATIC
  app/Application.cpp
  app/EmbeddedTexts.cpp
  app/EmbeddedClientInfo.cpp
  app/SceneStack.cpp
  game/MapRenderer.cpp
  game/ModelRenderer.cpp
  game/WaterRenderer.cpp
  game/GrassRenderer.cpp
  game/ShadowRenderer.cpp
  game/LightGlowRenderer.cpp
  game/CharacterActor.cpp
  game/Gr2Models.cpp
  game/StrEffect.cpp
  game/AsyncUiImages.cpp
  game/UpscaleTex.cpp
  game/ReliefUp.cpp   # the relief of the lazy x2 pictures (S. 25.12)
  game/PrimitiveEffect.cpp
  game/OrigTextures.cpp
  game/ClientFx.cpp
  game/ActorSprites.cpp
  game/AccessorySprites.cpp
  game/LoginScene.cpp
  game/LoginView.cpp
  game/CharSelectScene.cpp
  game/CharSelectView.cpp
  game/BasicInfoView.cpp
  game/GameScene.cpp
  game/GameSceneBProxy.cpp
  game/GameSceneBot.cpp
  game/GameSceneRoute.cpp
  game/GameSceneCalc.cpp
  game/SkillTreeLayout.cpp
  game/GameSceneStats.cpp
  bot/BotWindow.cpp
  bot/EmbeddedNames.cpp
  bot/BotCore.cpp
  bot/EmbeddedKore.cpp
  bot/EmbeddedSkills.cpp
  game/HomunAi.cpp
  game/SkillConstList.cpp
  game/PatcherScene.cpp
)
target_include_directories(client_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# GameScene.cpp outgrew the 2^16 COFF sections of a normal MSVC object (C1128, S. 2026-12-15): big object format.
if(MSVC)
  target_compile_options(client_app PRIVATE /bigobj)
endif()
target_link_libraries(client_app PUBLIC uaro::core uaro::platform uaro::render uaro::resource uaro::formats uaro::world uaro::net uaro::ui uaro::audio uaro::patcher uaro::upscale
  PRIVATE uaro::lua51)  # game/HomunAi.cpp embeds the Lua 5.1 VM for the homunculus AI (#148); resource links lua51 PRIVATE so its headers don't propagate here
add_library(uaro::app ALIAS client_app)

# The built-in bot (S. 23.12): uOK210 and its Perl, a program of its own that the exe carries and writes out
# (bot/BotCore.cpp; packed by tools/pack_bot_core.py). Only where a packed Perl for the system exists.
target_link_libraries(client_app PRIVATE ZLIB::ZLIB)
set(_bot_system "")
if(CLIENT_XBOX OR CLIENT_CONSOLE_NATIVE OR IOS)
elseif(ANDROID)  # the Perl itself goes into the APK as a library: android/app/build.gradle
  set(_bot_system "android-${ANDROID_ABI}")
elseif(WIN32)
  set(_bot_system win32)  # 32-bit: runs on x64 and under emulation on ARM64
elseif(UNIX AND NOT APPLE)
  string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _bot_arch)
  set(_bot_system "linux-${_bot_arch}")
elseif(APPLE)  # one architecture per build, scripts/build-macos-universal.sh joins the two
  set(_bot_arch "${CMAKE_OSX_ARCHITECTURES}")
  if(NOT _bot_arch)
    set(_bot_arch "${CMAKE_SYSTEM_PROCESSOR}")
  endif()
  set(_bot_system "macos-${_bot_arch}")
endif()
set(_bot_dir "${UARO_CLIENT_ROOT}/assets/kore/core")
if(_bot_system AND EXISTS "${_bot_dir}/${_bot_system}.bin" AND EXISTS "${_bot_dir}/common.bin")
  target_compile_definitions(client_app PRIVATE UARO_BOT_CORE=1)
  if(WIN32)  # ids as blob() in BotCore.cpp
    file(WRITE "${CMAKE_BINARY_DIR}/bot_core.rc"
         "7101 RCDATA \"${_bot_dir}/common.bin\"\n7102 RCDATA \"${_bot_dir}/${_bot_system}.bin\"\n")
    set(_bot_rc "${CMAKE_BINARY_DIR}/bot_core.rc")
  else()
    set(_bot_section ".section .rodata")
    set(_bot_tail ".section .note.GNU-stack,\"\",%progbits\n")
    set(_bot_c "")  # what a C name starts with
    if(APPLE)
      set(_bot_section ".section __TEXT,__const")
      set(_bot_tail "")
      set(_bot_c "_")
    endif()
    set(_bot_asm "${_bot_section}\n")
    foreach(_part common system)
      set(_bot_file "${_bot_dir}/common.bin")
      if(_part STREQUAL "system")
        set(_bot_file "${_bot_dir}/${_bot_system}.bin")
      endif()
      set(_bot_name "${_bot_c}uaro_bot_${_part}")
      string(APPEND _bot_asm ".globl ${_bot_name}\n.globl ${_bot_name}_end\n.balign 16\n${_bot_name}:\n"
             ".incbin \"${_bot_file}\"\n${_bot_name}_end:\n")
    endforeach()
    file(WRITE "${CMAKE_BINARY_DIR}/bot_core.S.new" "${_bot_asm}${_bot_tail}")
    file(COPY_FILE "${CMAKE_BINARY_DIR}/bot_core.S.new" "${CMAKE_BINARY_DIR}/bot_core.S" ONLY_IF_DIFFERENT)
    enable_language(ASM)
    set_source_files_properties("${CMAKE_BINARY_DIR}/bot_core.S" PROPERTIES
      OBJECT_DEPENDS "${_bot_dir}/common.bin;${_bot_dir}/${_bot_system}.bin")
    target_sources(client_app PRIVATE "${CMAKE_BINARY_DIR}/bot_core.S")
  endif()
  message(STATUS "Built-in bot: ${_bot_system}")
else()
  message(STATUS "Built-in bot: none for this system")
endif()

# MSIX/AppX package version, shared by the desktop MSIX and the Xbox UWP manifests (both configure_file
# it in as @_msix_version@). 4-part; the Store requires each new submission to be strictly higher, so
# bump the ONE value below to ship an update (S.: "обновить msix... одним числом").
# Channel scheme (S.): 0.0.x = Alpha, 0.1.x = Beta, 0.2.x = Pre-release, 0.3.x = Release. So 0.0.11 = Alpha 11.
#
# Deliberately a NORMAL variable, NOT a CACHE entry: a CACHE default is applied only on the FIRST
# configure of a build dir, so once win-msvc/CMakeCache.txt had cached 0.0.8.0 an edit here was ignored
# and the package kept building as 0.0.8 (S.: "почему msix создаётся с версией 8?"). A normal variable is
# re-read from this line every configure and shadows any stale cache. `unset(... CACHE)` clears a leftover
# entry from older trees so cmake-gui / an old cache can't resurrect the old number.
unset(CLIENT_MSIX_VERSION CACHE)
set(CLIENT_MSIX_VERSION "${UARO_VERSION}")  # single source of truth: Client/VERSION

# executable (desktop) / shared lib (Android: SDL's Java activity dlopen's libmain.so and calls
# SDL_main). Everything below (shader compile/embed, links) works for either target kind.
if(CLIENT_XBOX)
  # UWP app: the WinRT IFrameworkView entry (uwp/App.cpp) replaces main.cpp; the SDL loop is gone.
  add_executable(UaRO ${UARO_CLIENT_ROOT}/uwp/App.cpp)
  set_target_properties(UaRO PROPERTIES OUTPUT_NAME "BornRok")  # BornRok.exe inside the .msix (matches manifest Executable)
  target_link_libraries(UaRO PRIVATE windowsapp)
  # Package manifest (device families incl. Windows.Xbox). Attaching it makes CMake+VS build the .appx
  # when CMAKE_SYSTEM_NAME=WindowsStore. Logo assets it references live in uwp/Assets/ and must be
  # packaged as deployment content into the appx's Assets/ folder (else APPX0703 "not part of payload").
  # Version + arch come from the build (CLIENT_MSIX_VERSION) via configure_file, same as the desktop MSIX.
  set(_msix_version "${CLIENT_MSIX_VERSION}")
  set(_msix_arch "x64")  # Xbox is x64
  configure_file(${UARO_CLIENT_ROOT}/uwp/Package.appxmanifest.in
                 ${CMAKE_CURRENT_BINARY_DIR}/Package.appxmanifest @ONLY)
  target_sources(UaRO PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/Package.appxmanifest)
  file(GLOB UWP_ASSETS ${UARO_CLIENT_ROOT}/uwp/Assets/*.png)
  target_sources(UaRO PRIVATE ${UWP_ASSETS})
  set_source_files_properties(${UWP_ASSETS} PROPERTIES
    VS_DEPLOYMENT_CONTENT 1
    VS_DEPLOYMENT_LOCATION "Assets")
  # Bake the ENTIRE Client/content/ folder into the appx payload under content/, same as the
  # Steam/desktop-MSIX packages — Xbox has no patcher so the content MUST ship in the package (S.
  # 2026-07-27; "пакет должен собираться с содержимым папки контент" 2026-07-29). The client mounts
  # base_dir()/content at runtime and reads content/data.ini for the pack load order, so we ship
  # every file there (the .zip/.grf packs AND data.ini + any loose data), not just the archives.
  # LIST_DIRECTORIES false so a stray subdir isn't added as a source. content/ is flat (the patcher
  # writes flat filenames), so a single flat VS_DEPLOYMENT_LOCATION "content" reproduces it exactly.
  # GLOB'd at configure time, so (re)configure after refreshing Client/content/.
  file(GLOB UWP_CONTENT LIST_DIRECTORIES false ${UARO_CLIENT_ROOT}/content/*)
  if(UWP_CONTENT)
    target_sources(UaRO PRIVATE ${UWP_CONTENT})
    set_source_files_properties(${UWP_CONTENT} PROPERTIES
      VS_DEPLOYMENT_CONTENT 1
      VS_DEPLOYMENT_LOCATION "content")
  endif()
  set_target_properties(UaRO PROPERTIES
    WIN32_EXECUTABLE TRUE  # /SUBSYSTEM:WINDOWS -> wWinMainCRTStartup calls our wWinMain (not main)
    VS_GLOBAL_DefaultLanguage "en-US"
    VS_GLOBAL_MinimalCoreWin "true"
    # Produce the .msix on a normal build by default (S.: "чтобы msix собирались в дефолте в хбокс -- как
    # x64"), unsigned (the Store / Xbox Dev Mode signs it). Parity with the desktop `msix` ALL target.
    VS_GLOBAL_GenerateAppxPackageOnBuild "true"
    VS_GLOBAL_AppxPackageSigningEnabled "false"
    VS_GLOBAL_AppxBundle "Never")
elseif(CLIENT_CONSOLE_NATIVE)
  # Native console: the vendor entry replaces main.cpp. NX uses nnMain() (in NxMain.cpp); PlayStation
  # uses a standard main() (in PsMain.cpp). The rest of the target (shader embed, links) is shared.
  if(CLIENT_NX)
    add_executable(UaRO ${UARO_CLIENT_ROOT}/console/nx/NxMain.cpp)
  else()  # prospero / orbis
    add_executable(UaRO ${UARO_CLIENT_ROOT}/console/prospero/PsMain.cpp)
  endif()
elseif(ANDROID)
  add_library(UaRO SHARED main.cpp)
  set_target_properties(UaRO PROPERTIES OUTPUT_NAME "main")  # -> libmain.so
else()
  add_executable(UaRO main.cpp)
  # Ship the desktop binary under the brand name (S.: "выходные файлы ехе... с новым названием"):
  # BornRok.exe on Windows, BornRok on Linux/macOS. The CMake TARGET stays `UaRO` (referenced all
  # over this file); only the produced filename changes via OUTPUT_NAME.
  set_target_properties(UaRO PROPERTIES OUTPUT_NAME "BornRok")
  if(WIN32)
    # No black console window on Windows (S.: "убери чёрную консоль, открывалось только окно игры").
    # Build as a GUI app (WINDOWS subsystem) but keep the ordinary int main() entry via mainCRTStartup
    # so no WinMain is needed. The log now goes to output_log.txt (there's no console to print to).
    set_target_properties(UaRO PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
      target_link_options(UaRO PRIVATE "/ENTRY:mainCRTStartup")
    else()  # MinGW
      target_link_options(UaRO PRIVATE "-mwindows")
    endif()
    # The exe's icon (S. 23.12): resource 1, the first one = what Explorer shows and SDL puts on the window.
    # win/BornRok.ico is made from packaging/flatpak/icon.png, 16 - 256 px.
    file(WRITE "${CMAKE_BINARY_DIR}/icon.rc" "1 ICON \"${UARO_CLIENT_ROOT}/win/BornRok.ico\"\n")
    target_sources(UaRO PRIVATE "${CMAKE_BINARY_DIR}/icon.rc")
    if(_bot_rc)
      target_sources(UaRO PRIVATE "${_bot_rc}")
      set_source_files_properties("${_bot_rc}" PROPERTIES OBJECT_DEPENDS "${_bot_dir}/common.bin;${_bot_dir}/win32.bin")
    endif()
    if(NOT CMAKE_RC_COMPILER)
      enable_language(RC)
    endif()
  endif()
endif()
target_link_libraries(UaRO PRIVATE uaro::app)
if(ANDROID)
  # bgfx's GL backend on Android creates its context via EGL (eglGetDisplay, ...); the vcpkg bgfx
  # package doesn't pull libEGL, so link it (and GLESv2) explicitly or libmain.so is undefined. (S.)
  target_link_libraries(UaRO PRIVATE EGL GLESv2)
endif()

if(APPLE)
  # bgfx's Metal backend + SDL3 need these system frameworks. vcpkg's ports usually propagate
  # them, but link the render-critical ones explicitly so a static-SDL or trimmed vcpkg build
  # doesn't fail at link with "Undefined symbols ... _OBJC_CLASS_$_CAMetalLayer" etc.
  if(IOS)
    # iOS/iPadOS: UIKit (not Cocoa); CMake sets IOS=TRUE when CMAKE_SYSTEM_NAME=iOS.
    target_link_libraries(UaRO PRIVATE
      "-framework Metal" "-framework QuartzCore" "-framework UIKit"
      "-framework CoreGraphics" "-framework CoreMotion" "-framework AVFoundation")
    # iOS apps are ALWAYS a signed .app bundle -- always on (no option). Uses the iOS Info.plist
    # (device family / orientations / required Metal capability). Codesign is set at build time
    # via -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<TEAMID> (a Mac + Apple Developer account).
    set_target_properties(UaRO PROPERTIES
      MACOSX_BUNDLE TRUE
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/../ios/Info.plist.in"
      MACOSX_BUNDLE_BUNDLE_NAME "BornRok"
      MACOSX_BUNDLE_GUI_IDENTIFIER "ua.bornrok.client"
      MACOSX_BUNDLE_BUNDLE_VERSION "${UARO_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${UARO_VERSION}"
      XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"  # 1=iPhone, 2=iPad
      XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
      XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic")
    # the icon (tools/gen_icons.py)
    target_sources(UaRO PRIVATE "${UARO_CLIENT_ROOT}/ios/Assets.xcassets")
    set_source_files_properties("${UARO_CLIENT_ROOT}/ios/Assets.xcassets" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  else()
    # macOS desktop: Cocoa/IOKit/CoreVideo.
    target_link_libraries(UaRO PRIVATE
      "-framework Metal" "-framework QuartzCore" "-framework Cocoa"
      "-framework IOKit" "-framework CoreVideo")
    # Optional .app bundle for distribution (Info.plist + later .icns/sign). OFF by default so the
    # normal mac build is a plain executable that finds its assets beside it, exactly like Linux.
    # Assets are also embedded in the binary, so either way the UI starts without loose files.
    option(CLIENT_MACOS_BUNDLE "Build BornRok as a macOS .app bundle" OFF)
    if(CLIENT_MACOS_BUNDLE)
      set_target_properties(UaRO PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/../macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "BornRok"
        MACOSX_BUNDLE_GUI_IDENTIFIER "ua.bornrok.client"
        MACOSX_BUNDLE_BUNDLE_VERSION "${UARO_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${UARO_VERSION}"
        MACOSX_BUNDLE_INFO_STRING "BornRok client")
      target_sources(UaRO PRIVATE "${UARO_CLIENT_ROOT}/macos/BornRok.icns")  # CFBundleIconFile (tools/gen_icons.py)
      set_source_files_properties("${UARO_CLIENT_ROOT}/macos/BornRok.icns" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    endif()
  endif()
endif()

# Ship runtime assets next to the executable. Fonts (NotoSans.ttf) are rasterized
# at startup by ui/Font; copied like the compiled shaders so the client finds them
# under <exe dir>/fonts/. base_dir() (SDL_GetBasePath) resolves to this directory.
add_custom_command(TARGET UaRO POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${UARO_CLIENT_ROOT}/assets/fonts" "$<TARGET_FILE_DIR:UaRO>/fonts"
  COMMENT "Copying fonts next to UaRO"
  VERBATIM)

# The upscale's DirectML runtime (Windows x64 / ARM64): inside the exe as resources (see CLIENT_UPSCALE_DML)
if(_upscale_ml_dir)
  target_sources(UaRO PRIVATE "${CMAKE_BINARY_DIR}/upscale_ml.rc")
endif()

# UI text tables (i18n, #104): texts/<Language>.cfg next to the exe; base_dir() finds them.
add_custom_command(TARGET UaRO POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${UARO_CLIENT_ROOT}/assets/texts" "$<TARGET_FILE_DIR:UaRO>/texts"
  COMMENT "Copying UI text tables next to UaRO"
  VERBATIM)

# Compile bgfx shaders (.sc -> .bin) next to the executable, if shaderc found.
# Disable with -DCLIENT_BUILD_SHADERS=OFF to always build the window (clear-only).
# Android is EXCLUDED: vcpkg's bgfx::shaderc (and even find_program, which picks up vcpkg's tools dir on
# PATH) is the arm64-android binary and can't run on the build host -> shaderc fails. Cross-compiling
# needs a HOST shaderc; until that's wired, the Android build ships without shaders (clear-only) so the
# APK still builds + launches. TODO: host shaderc -> essl(GLES3) shaders + real rendering. (S.)
if(CLIENT_BUILD_SHADERS AND (NOT ANDROID OR CLIENT_HOST_SHADERC))
  include(CompileShaders)
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_sprite.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_sprite.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying.def.sc
  )
  # Bake the sprite shaders into the exe so the patcher UI renders from a bare exe (S.).
  client_embed_sprite_shaders(UaRO)
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_ground.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_ground.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_ground_solid.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_ground.def.sc
  )
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_model.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_model.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_model_solid.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_model_inst.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_shadow_model.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_window.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_model.def.sc
  )
  # Billboard sprite shaders (vs_model + a depth bias; fs_model + a fade alpha so a
  # dying actor's corpse can dissolve instead of freezing).
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_sprite3d.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_sprite3d.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_shadow.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_model.def.sc
  )
  # Ground grass (#grasswind): vs_sprite3d + a wind sway of the blade tips; pairs with fs_grass
  # (identical varyings -> no DX11 link trap). Its own VS so the sway never touches the character
  # billboards that share vs_sprite3d.
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_grass.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_grass_inst.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_grass.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_model.def.sc
  )
  # Water surface (#water): animated texture + optional reflections (Light / SSR / Planar). Its own
  # matched vs/fs pair (identical varyings -> no DX11 link trap). Modes selected by a uniform.
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_water.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_water.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_water.def.sc
  )
  # Lit sprites (S.: normal maps on sprites like models/ground get): fs_spritelit pairs
  # with the SAME vs_sprite3d (identical varyings -- no DX11 link trap); the normal map is
  # generated per frame from the sprite's own luminance, the sun dir arrives as a uniform.
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_spritelit.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_model.def.sc
  )
  # Ground decals: the hovered-cell cursor and the walk-path line (flat colour).
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_overlay.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_overlay.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_overlay.def.sc
  )
  # Dungeon light glows (#117 part B): additive radial billboard per RSW point light.
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_glow.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_glow.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_glow.def.sc
  )
  # HDR tonemap + FSR1 (EASU/RCAS) post-process (#111): all share the fullscreen triangle.
  client_compile_shaders(UaRO
    SHADERS
      ${UARO_CLIENT_ROOT}/assets/shaders/vs_fullscreen.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_tonemap.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_fsr_easu.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_fsr_rcas.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_grade.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_godray.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_vollight.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_bloom_bright.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_bloom_blur.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_bloom_combine.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_ao.sc
      ${UARO_CLIENT_ROOT}/assets/shaders/fs_far.sc
    VARYING ${UARO_CLIENT_ROOT}/assets/shaders/varying_fs.def.sc
  )
  # Bake EVERY shader into the exe (S.: "в ехе зашей все шейдеры") so the client renders fully from a
  # single file with no external shaders/ folder. The sprite pair is already embedded above; add the
  # rest. Must be AFTER all client_compile_shaders() calls (it depends on their compiled .bin).
  client_embed_shaders(UaRO
    vs_ground fs_ground fs_ground_solid vs_model vs_model_inst fs_model fs_model_solid vs_sprite3d fs_sprite3d vs_grass vs_grass_inst
    fs_spritelit vs_overlay fs_overlay vs_glow fs_glow vs_water fs_water
    vs_fullscreen fs_tonemap fs_fsr_easu fs_fsr_rcas fs_grade fs_godray fs_vollight
    fs_bloom_bright fs_bloom_blur fs_bloom_combine fs_ao
    fs_far fs_shadow fs_shadow_model fs_window fs_grass)
endif()

# ---------------------------------------------------------------------------
# No second BornRok-avx2 exe any more (S. 17.12: «совместить х64 и авх2 ехе ... это уберёт 2 разных ехе файла»):
# the heavy CPU kernels are built twice inside the one exe and picked by cpuid at start (core/simd, see client_core).

# ---------------------------------------------------------------------------
# Windows desktop MSIX packaging (S.: "под виндовс тоже собирались msix пакеты").
# Opt-in `msix` target: wraps the static BornRok.exe as a Desktop-Bridge MSIX (full-trust Win32 app).
# NOTE: MSIX always installs to the managed WindowsApps location -- a custom path (C:\games\uaro) is
# NOT possible with MSIX. The produced package is UNSIGNED; sign it with win/sign-msix.ps1 before
# install (see docs/windows-msix-km.md). Desktop only (the Xbox build already makes its own appx).
# ---------------------------------------------------------------------------
if(MSVC AND NOT CLIENT_XBOX)
  # ON by default (S.: "пусть по дефолту сразу собирает с пакетами"): the msix builds as part of the
  # normal build when makeappx is available. Covers x64 AND arm64 (S.: "для АРМ тоже нужно").
  option(CLIENT_WIN_MSIX "Build a desktop MSIX package alongside the exe" ON)
  if(CLIENT_WIN_MSIX AND TARGET UaRO)
    # Manifest ProcessorArchitecture must match the build (x64 / arm64), else the package won't
    # deploy. Configure it from the VS platform.
    if(CMAKE_GENERATOR_PLATFORM MATCHES "ARM64|arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64")
      set(_msix_arch "arm64")
    else()
      set(_msix_arch "x64")
    endif()
    set(_msix_version "${CLIENT_MSIX_VERSION}")
    # Store products are per-arch: S. registered the arm64 desktop build as its OWN Partner Center
    # product "BornRok-ARM", so the manifest Package/Identity Name + Properties/DisplayName MUST match
    # that reservation or the Store rejects the upload ("Недопустимое имя идентификатора пакета",
    # 2026-07-29). Defaults follow S.'s reservations per arch; override for any other listing (e.g. an
    # x64 Store product once reserved) via -DCLIENT_MSIX_IDENTITY_NAME=... -DCLIENT_MSIX_DISPLAY_NAME=...
    # Each arch configures in its own build dir (build/win-arm64 vs build/win-msvc), so the per-arch
    # default lands in the right cache. (Publisher CN is shared -> same package-family hash.)
    if(_msix_arch STREQUAL "arm64")
      # S. 2026-11-23: the arm64 package goes into the same Store product as x64 ("ожидается: PechSoft.UaRO"),
      # shown as "Bornrok" ("BornRok-ARM" is not a reserved name there).
      set(_default_msix_identity "PechSoft.UaRO")
      set(_default_msix_display  "Bornrok")
    else()
      # x64 desktop Store product: Partner Center reservation identity = "PechSoft.UaRO"
      # (family PechSoft.UaRO_nq0prcg8y9840) — подтверждено ошибкой загрузки 2026-10-06
      # ("ожидается: PechSoft.UaRO"). Identity Name ДОЛЖЕН совпадать с резервацией; DisplayName —
      # одно из ЗАРЕЗЕРВИРОВАННЫХ имён продукта (иначе "используется имя, которое вы не зарезервировали").
      # Чтобы показывать "BornRok-HD" — зарезервировать это имя в Partner Center и собрать с
      # -DCLIENT_MSIX_DISPLAY_NAME=BornRok-HD.
      set(_default_msix_identity "PechSoft.UaRO")
      set(_default_msix_display  "UaRO")
    endif()
    set(CLIENT_MSIX_IDENTITY_NAME "${_default_msix_identity}" CACHE STRING
        "MSIX Package/Identity Name (must match the Partner Center reservation for this product)")
    set(CLIENT_MSIX_DISPLAY_NAME "${_default_msix_display}" CACHE STRING
        "MSIX Package/Properties/DisplayName (must match the reserved product name)")
    # Auto-heal a STALE cache: `set(... CACHE ...)` never overwrites an existing entry, so a build dir
    # configured before the reservation keeps the retired `PechSoft.UaRO`/`BornRok` placeholder and the
    # Store keeps rejecting it (S. 2026-09-11, same error after the default change). Force ONLY those exact
    # retired placeholders to the current default; a real -D override (any other value) is left untouched.
    # x64: ранее дефолт ошибочно был "PechSoft.BornRok-HD"; Partner Center ждёт "PechSoft.UaRO".
    # Лечим устаревшие кэши (и прежний placeholder "PechSoft.UaRO" трогать не нужно — он уже верный).
    if(_msix_arch STREQUAL "x64" AND CLIENT_MSIX_IDENTITY_NAME STREQUAL "PechSoft.BornRok-HD")
      set(CLIENT_MSIX_IDENTITY_NAME "${_default_msix_identity}" CACHE STRING "" FORCE)
    endif()
    if(_msix_arch STREQUAL "x64" AND CLIENT_MSIX_DISPLAY_NAME STREQUAL "BornRok-HD")
      set(CLIENT_MSIX_DISPLAY_NAME "${_default_msix_display}" CACHE STRING "" FORCE)
    endif()
    # arm64: the retired separate product "BornRok-ARM" (2026-11-23) -> the shared one
    if(_msix_arch STREQUAL "arm64" AND CLIENT_MSIX_IDENTITY_NAME STREQUAL "PechSoft.BornRok-ARM")
      set(CLIENT_MSIX_IDENTITY_NAME "${_default_msix_identity}" CACHE STRING "" FORCE)
    endif()
    if(_msix_arch STREQUAL "arm64" AND CLIENT_MSIX_DISPLAY_NAME STREQUAL "BornRok-ARM")
      set(CLIENT_MSIX_DISPLAY_NAME "${_default_msix_display}" CACHE STRING "" FORCE)
    endif()
    set(_msix_identity_name "${CLIENT_MSIX_IDENTITY_NAME}")
    set(_msix_display_name "${CLIENT_MSIX_DISPLAY_NAME}")
    configure_file(${UARO_CLIENT_ROOT}/win/Package.appxmanifest.in
                   ${CMAKE_BINARY_DIR}/AppxManifest.xml @ONLY)
    # Locate makeappx.exe. A "Developer Command Prompt for VS" puts it on PATH, but a plain BuildTools
    # shell does NOT (S. hit MSB8066 / exit 9009 = command not found -> msix couldn't run). So also
    # search the Windows 10/11 SDK bin by ABSOLUTE path, newest SDK version first, so the default build
    # works from any terminal. makeappx is a host tool -> look under the host-arch (x64/x86) subfolders.
    # ONLY the x64 (64-bit) makeappx — x32 is never used (S. 2026-07-27 "х32 нам не нужен совсем").
    # The x86 makeappx is a 32-bit process capped at ~4GB address space and OOMs ("0x8007000E Package
    # creation failed") on a multi-GB bundled-content package (a single 2.9GB pack overflows its address
    # space regardless of physical RAM — S. had 8GB free RAM + 200GB disk, still failed). So we glob x64
    # bin dirs exclusively; find_program can never fall back to the 32-bit tool.
    file(GLOB _makeappx_dirs LIST_DIRECTORIES true
      "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/*/x64"
      "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/x64"
      "$ENV{ProgramFiles}/Windows Kits/10/bin/*/x64"
      "$ENV{ProgramW6432}/Windows Kits/10/bin/*/x64")
    list(SORT _makeappx_dirs)      # versioned dirs sort ascending...
    list(REVERSE _makeappx_dirs)   # ...reverse so the newest SDK is searched first
    # find_program CACHES its result in CMakeCache.txt, so a plain reconfigure keeps a previously-resolved
    # (possibly x86) path and this x64-only logic would NOT re-run. Clear it every configure so the path is
    # always freshly resolved from the globs below.
    unset(MAKEAPPX_EXE CACHE)
    # Resolve the x64 SDK bins FIRST (globs above), with NO ENV fallback — a "Developer Command Prompt"
    # sets WindowsSdkVerBinPath to the *x86* bin, and find_program would happily take that 32-bit tool,
    # which then OOMs (0x8007000E) on the multi-GB bundled content (S. 2026-09-10, recurring).
    find_program(MAKEAPPX_EXE NAMES makeappx NAMES_PER_DIR HINTS ${_makeappx_dirs})
    # Only if the x64 globs found nothing, fall back to the dev-prompt ENV paths (last resort).
    if(NOT MAKEAPPX_EXE)
      find_program(MAKEAPPX_EXE NAMES makeappx ENV WindowsSdkVerBinPath ENV WindowsSdkBinPath)
    endif()
    # Hard-reject a 32-bit makeappx no matter how it was resolved: it CANNOT pack multi-GB content.
    if(MAKEAPPX_EXE MATCHES "[/\\]x86[/\\]")
      message(WARNING "CLIENT_WIN_MSIX: ignoring 32-bit makeappx '${MAKEAPPX_EXE}' — it OOMs (0x8007000E) "
                      "on the multi-GB bundled content. Install the x64 Windows SDK build tools.")
      unset(MAKEAPPX_EXE CACHE)
    endif()
    set(_msix_layout "${CMAKE_BINARY_DIR}/msix-layout")
    set(_msix_out "${CMAKE_BINARY_DIR}/BornRok.msix")
    # The exe embeds fonts/texts/shaders/clientinfo, so the layout only needs the exe + logos + the
    # manifest (named AppxManifest.xml at the package root, as makeappx expects).
    set(_msix_cmds
      COMMAND ${CMAKE_COMMAND} -E rm -rf "${_msix_layout}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_msix_layout}"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:UaRO>" "${_msix_layout}/BornRok.exe"
      COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_BINARY_DIR}/AppxManifest.xml" "${_msix_layout}/AppxManifest.xml"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${UARO_CLIENT_ROOT}/uwp/Assets" "${_msix_layout}/Assets"
      # Bake the game-data packs into the MSIX just like the Steam/console packages (S. 2026-07-27:
      # "контент в MSIX собирался вместе с пакетом"). Client/content/*.zip|.grf are copied to
      # <pkg>/content/, and the client mounts every pack there at runtime (Application mountGameData
      # scans base_dir()/content). On a read-only MSIX install that's the baked, no-patcher content;
      # the writable data_dir() still takes patcher downloads/event packs on top. The tracked
      # README.md/.gitkeep are dropped so they don't ship. If Client/content/ holds only those, the
      # package ships no data and the in-client patcher fetches on first run (same as loose desktop).
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${UARO_CLIENT_ROOT}/content" "${_msix_layout}/content"
      COMMAND ${CMAKE_COMMAND} -E rm -f "${_msix_layout}/content/README.md" "${_msix_layout}/content/.gitkeep"
      # /nc = do NOT compress. The content packs are already ZIP-compressed multi-GB files; letting
      # makeappx re-compress them exhausts memory -> "0x8007000E Package creation failed" (S. 2026-07-27).
      # Storing them as-is is both correct (no gain from re-compressing) and avoids the OOM. The MSIX
      # ends up ~= the content size; that's expected for a bundled-data package.
      # Run makeappx through a wrapper that WARNS (not errors) if packing OOMs on the multi-GB content,
      # so a failed MSIX doesn't break the whole `cmake --build` (the exe still builds). (S. 2026-09-11.)
      COMMAND ${CMAKE_COMMAND} -DMAKEAPPX=${MAKEAPPX_EXE} -DLAYOUT=${_msix_layout} -DOUT=${_msix_out}
              -P ${UARO_CLIENT_ROOT}/win/msix_pack.cmake)
    if(MAKEAPPX_EXE)
      message(STATUS "CLIENT_WIN_MSIX: using makeappx: ${MAKEAPPX_EXE} (${_msix_arch})")
      # Part of the default build (ALL) so `cmake --build` produces BornRok.msix automatically -- works from
      # any terminal now that MAKEAPPX_EXE is an absolute SDK path, not a bare PATH lookup.
      add_custom_target(msix ALL ${_msix_cmds} DEPENDS UaRO
        COMMENT "Packaging BornRok.exe -> ${_msix_out} (${_msix_arch}, UNSIGNED; sign with win/sign-msix.ps1)"
        VERBATIM)
    else()
      # makeappx.exe genuinely not present (Windows SDK not installed). Don't break the normal build and
      # don't bake a bogus command into a target -- warn now, and make `msix` fail loudly with guidance.
      message(WARNING "CLIENT_WIN_MSIX: makeappx.exe not found (searched PATH + Windows Kits\\10\\bin). "
                      "Install the Windows 10/11 SDK (component 'MSIX Packaging Tools' / SDK), then "
                      "reconfigure. MSIX will NOT be built until then.")
      add_custom_target(msix
        COMMAND ${CMAKE_COMMAND} -E false
        COMMENT "MSIX not built: makeappx.exe not found. Install the Windows SDK and reconfigure." VERBATIM)
    endif()
  endif()
endif()
