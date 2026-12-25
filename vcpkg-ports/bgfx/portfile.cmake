if(VCPKG_TARGET_IS_WINDOWS)
  vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
endif()

vcpkg_download_distfile(
  ARCHIVE_FILE
  URLS https://github.com/bkaradzic/bgfx.cmake/releases/download/v${VERSION}/bgfx.cmake.v${VERSION}.tar.gz
  FILENAME bgfx.cmake.v${VERSION}.tar.gz
  SHA512 d8fb711bd7d6b75dfcd7e8058211a5efc5b89c70b907d47919a8cd939d630a7b9e17cb6f9bbeaa3330705853ffcd9a1adc56f2a297a022aabe7fbb55ca77b212
)

vcpkg_extract_source_archive(
  SOURCE_PATH
  ARCHIVE "${ARCHIVE_FILE}"
  PATCHES
    fix-dependencies.patch
    android-addchdir-api34.patch  # bx process.cpp: posix_spawn_file_actions_addchdir_np is bionic API 34+ (we target 28)
    android-mediacodec-api31.patch  # bgfx video_mediacodec.cpp: AHardwareBuffer_getId is API 31+, loaded by hand (we target 28)
    vk-shading-rate-query.patch  # bgfx master 480b3045 (#4236): no FSR properties in the chain without the extension (Android emulator / strict drivers abort)
    vk-memory-slab-ahead.patch  # ours: the next 64 MiB slabs of video memory are allocated ahead on a thread, textures up to 32 MiB live in them, and given back on it (45-110 ms on the render thread, S. 25.12)
)
# The PC builds time bgfx's own steps (texture creation, vkAllocateMemory, vkQueuePresent...): the hitch line of the
# log names what held the render thread (render/BgfxSteps.hpp). A few hundred clock reads a frame.
if((VCPKG_TARGET_IS_WINDOWS AND NOT VCPKG_TARGET_IS_UWP) OR VCPKG_TARGET_IS_LINUX OR VCPKG_TARGET_IS_OSX)
  vcpkg_replace_string("${SOURCE_PATH}/bgfx/src/config.h" "define BGFX_CONFIG_PROFILER 0" "define BGFX_CONFIG_PROFILER 1")
endif()

# bimg's dependencies come from vcpkg through vcpkg-bgfx-deps.cmake. The shader toolchain
# (glslang, spirv-*, tint) stays vendored: tint builds against SPIRV-Tools internals.
# cgltf, dear-imgui, meshoptimizer and bgfx's stb only serve the viewers and examples, which are not built.
file(REMOVE_RECURSE
  "${SOURCE_PATH}/bgfx/3rdparty/cgltf"
  "${SOURCE_PATH}/bgfx/3rdparty/dear-imgui"
  "${SOURCE_PATH}/bgfx/3rdparty/meshoptimizer"
  "${SOURCE_PATH}/bgfx/3rdparty/stb"
  "${SOURCE_PATH}/bimg/3rdparty/libsquish"
  "${SOURCE_PATH}/bimg/3rdparty/lodepng"
  "${SOURCE_PATH}/bimg/3rdparty/stb"
  "${SOURCE_PATH}/bimg/3rdparty/tinyexr"
)

vcpkg_check_features(
  OUT_FEATURE_OPTIONS FEATURE_OPTIONS
  FEATURES
    tools         BGFX_BUILD_TOOLS
    multithreaded BGFX_CONFIG_MULTITHREADED
)

if(VCPKG_LIBRARY_LINKAGE STREQUAL dynamic)
  set(BGFX_LIBRARY_TYPE "SHARED")
else ()
  set(BGFX_LIBRARY_TYPE "STATIC")
endif ()

vcpkg_cmake_configure(
  SOURCE_PATH "${SOURCE_PATH}"
  OPTIONS
    -DBGFX_LIBRARY_TYPE=${BGFX_LIBRARY_TYPE}
    -DBGFX_AMALGAMATED=ON
    -DBGFX_BUILD_EXAMPLES=OFF
    # Also drop texturev and geometryv, which need bgfx's modified dear-imgui
    -DBGFX_BUILD_TOOLS_GEOMETRY=OFF
    -DBGFX_BUILD_TOOLS_TEXTURE=OFF
    -DBGFX_OPENGLES_VERSION=30
    # 16384 textures, not 4096: maps held beside ours (seamless neighbours) reach 3500+ with 18 of them (S. 17.12)
    -DBGFX_CONFIG_MAX_TEXTURES=16384
    "-DBGFX_ADDITIONAL_TOOL_PATHS=${CURRENT_INSTALLED_DIR}/../${HOST_TRIPLET}/tools/bgfx"
    "-DBGFX_CMAKE_USER_SCRIPT=${CMAKE_CURRENT_LIST_DIR}/vcpkg-bgfx-deps.cmake"
    ${FEATURE_OPTIONS}
  OPTIONS_DEBUG
    -DBGFX_BUILD_TOOLS=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH "lib/cmake/${PORT}")
vcpkg_copy_pdbs()

if ("tools" IN_LIST FEATURES)
  # shaderc loads the prebuilt DXIL compiler from its own directory at runtime
  file(MAKE_DIRECTORY "${CURRENT_PACKAGES_DIR}/tools/${PORT}")
  foreach(dxc IN ITEMS libdxcompiler.so dxcompiler.dll)
    if(EXISTS "${CURRENT_PACKAGES_DIR}/bin/${dxc}")
      file(RENAME "${CURRENT_PACKAGES_DIR}/bin/${dxc}" "${CURRENT_PACKAGES_DIR}/tools/${PORT}/${dxc}")
    endif()
  endforeach()
  vcpkg_copy_tools(TOOL_NAMES bin2c shaderc AUTO_CLEAN)
endif ()

vcpkg_install_copyright(
  FILE_LIST "${CURRENT_PACKAGES_DIR}/share/licences/${PORT}/LICENSE"
  COMMENT [[
bgfx includes third-party components which are subject to specific license
terms. Check the sources for details.
]])

file(REMOVE_RECURSE
  "${CURRENT_PACKAGES_DIR}/share/licences"
  "${CURRENT_PACKAGES_DIR}/debug/include"
  "${CURRENT_PACKAGES_DIR}/debug/share"
)
