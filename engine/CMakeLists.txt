cmake_minimum_required(VERSION 3.22)

# Enable OBJC for nfd's nfd_cocoa.m on macOS (gated behind add_subdirectory
# under WITH_EDITOR; the language is harmless on platforms that don't use it
# since CMake no-ops the toolchain when no .m sources are present).
if(APPLE AND NOT EMSCRIPTEN)
	project(FURY3D LANGUAGES C CXX OBJC OBJCXX)
else()
	project(FURY3D LANGUAGES C CXX)
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Windows")
	set(OS_WINDOWS 1)
elseif(${CMAKE_SYSTEM_NAME} MATCHES "Darwin")
	set(OS_MACOSX 1)
elseif(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
	set(OS_EMSCRIPTEN 1)
else()
	message(SEND_ERROR "Only support windows && osx currentlly.")
endif()

if(OS_EMSCRIPTEN)
	include(${PROJECT_SOURCE_DIR}/Web.cmake)
	return()
endif()

include(CTest)

option(GUI_IMP "Use ImGui." ON)
if(GUI_IMP)
	add_definitions(-D_FURY_GUI_IMP_)
endif()

# std::thread-backed test-engine coroutines (furye-ui-tests) need pthread.
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# Regenerate docs/LUA_API.md from LuaBindings.cpp at build time. Off by
# default — most builds don't need to refresh the docs; only enable when
# shipping a release or preparing a docs PR. Pass -DFURY_DOCGEN=ON to
# enable.
option(FURY_DOCGEN "Regenerate docs/LUA_API.md from LuaBindings.cpp at build time." OFF)

# Tracy profiler: ON by default for dev/editor configs (Debug,
# RelWithDebInfo, and multi-config generators where the editor lives),
# OFF by default for shipping configs (Release/MinSizeRel). Explicit
# -DFURY_WITH_TRACY=ON/OFF always wins.
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "MinSizeRel")
	set(_FURY_TRACY_DEFAULT OFF)
else()
	set(_FURY_TRACY_DEFAULT ON)
endif()
option(FURY_WITH_TRACY "Enable Tracy profiler instrumentation (ThirdParty/tracy submodule)." ${_FURY_TRACY_DEFAULT})
option(FURY_WITH_TRACY_GPU "Enable Tracy OpenGL GPU zones (requires FURY_WITH_TRACY; unreliable on Apple/TBDR drivers)." ON)

# Two binaries from one configure:
#   fury   — headless runtime, no editor shell (no ImReflect/ImGuizmo/nfd, no WITH_EDITOR)
#   furye  — editor shell + runtime (ImReflect/ImGuizmo/nfd linked, WITH_EDITOR defined)
# Both targets share the engine core; only the editor sources / defines differ.
# This replaces the old WITH_EDITOR=ON/OFF + two-separate-build-dirs flow.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# -Wno-int-to-void-pointer-cast is a GCC/Clang warning flag — MSVC rejects
# unknown /W options outright (D8021). Only forward it when the active
# toolchain actually understands it.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
	set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-int-to-void-pointer-cast")
endif()

# MSVC's /W options are spelled differently from GCC's -W; -Wall is silently
# accepted as "enable all warnings" only on GCC/Clang. On MSVC, the project's
# /W4 default is already strong enough for our purposes.
#
# Also pass /bigobj: sol2's heavy template instantiations (used in
# LuaBindings.cpp) blow past MSVC's 2^16 section limit (~64K symbols
# in a single .obj) and trigger C1128. /bigobj lifts the cap to 2^32.
# /utf-8 sets the execution character set so literal UTF-8 paths don't
# need a wchar conversion layer on Windows.
#
# _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS hides rapidjson's std::iterator
# deprecation noise (vendored third-party; not our code).
if(MSVC)
	set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /W4 /utf-8 /bigobj /D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS /D_CRT_SECURE_NO_WARNINGS /D_SCL_SECURE_NO_WARNINGS /D_USE_MATH_DEFINES /DWIN32_LEAN_AND_MEAN /DNOMINMAX")
	# /external:W0 silences vendored-header warnings (MSVC 16.10+); /wd4127
	# + /wd4245 demote two warnings that leak from vendored .cpp files
	# compiled directly (ImGuizmo, imgui_impl_opengl3 backends) — neither
	# fires in engine code.
	if(MSVC_VERSION GREATER_EQUAL 1929)
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /external:W0 /wd4127 /wd4245")
	endif()
else()
	set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall")
	set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -Wall -O2 -DNDEBUG")
endif()

# ImReflect (vendored at ThirdParty/ImReflect) uses C++17 template-template
# parameters with defaulted template arguments — accepted by P0522 but
# Clang gates it behind -frelaxed-template-template-args until C++20.
# The flag was removed in newer Clang (Apple Clang 21+), so probe first.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	include(CheckCXXCompilerFlag)
	check_cxx_compiler_flag("-frelaxed-template-template-args" FURY_HAS_RELAXED_TTA)
	if(FURY_HAS_RELAXED_TTA)
		set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -frelaxed-template-template-args")
	endif()
endif()

# Default to building static binaries. Set BUILD_SHARED_LIBS=ON to instead get
# a libfury.{dylib,so,dll} for embedding (editor variant only — the embedder
# picks which feature set to consume; see WITH_EDITOR_API below).
option(BUILD_SHARED_LIBS "Build the engine as a shared library instead of an executable." OFF)

# Shipping strip: -DFURY_SHIPPING=ON defines FURY_BUILD_SHIPPING (alongside
# the per-config FURY_BUILD_DEBUG/PROFILE/RELEASE markers) and forces
# development-only features off. Visual debug overlays (LOD tier tint now;
# bounds/buoyancy overlays move here later) live behind WITH_DBG_OVERLAY so
# they exist in every flavor except Shipping.
option(FURY_SHIPPING "Strip development-only features (defines FURY_BUILD_SHIPPING)" OFF)

# AddressSanitizer for the engine + example targets (dev/debug use).
option(FURY_WITH_ASAN "Build with AddressSanitizer instrumentation" OFF)
if(FURY_WITH_ASAN)
	if(MSVC)
		add_compile_options(/fsanitize=address)
		add_link_options(/INCREMENTAL:NO)
	else()
		add_compile_options(-fsanitize=address -fno-omit-frame-pointer)
		add_link_options(-fsanitize=address)
	endif()
endif()
option(FURY_WITH_DBG_OVERLAY "Compile visual debug overlays (LOD tier tint, ...)" ON)
option(FURY_WINDOW_BACKEND_SDL "Build the SDL2 window backend." ON)
if(FURY_WINDOW_BACKEND_SDL)
	add_compile_definitions(SDL_MAIN_HANDLED)
endif()

# RHI backends. OpenGL is always built (the fallback); the others are optional.
option(FURY_RHI_VULKAN "Build the Vulkan RHI backend." ON)
option(FURY_RHI_WEBGPU "Build the native Dawn WebGPU RHI backend." OFF)
if(OS_WINDOWS)
	option(FURY_RHI_D3D12 "Build the D3D12 RHI backend." ON)
else()
	set(FURY_RHI_D3D12 OFF)
endif()
option(FURY_WITH_TINT "Build host Tint libraries for WGSL shader cooking." OFF)
option(FURY_WITH_DXC "Fetch and stage pinned DXC for host DXIL compilation." OFF)
if(APPLE)
	option(FURY_RHI_METAL "Build the Metal RHI backend." ON)
else()
	set(FURY_RHI_METAL OFF)
endif()
if(FURY_SHIPPING AND FURY_WITH_DBG_OVERLAY)
	message(STATUS "FURY_SHIPPING=ON: forcing FURY_WITH_DBG_OVERLAY=OFF")
	set(FURY_WITH_DBG_OVERLAY OFF)
endif()

if(OS_WINDOWS)
	option(EXPORT_DLL "Define FURY_API_EXPORT" ON)
	if(EXPORT_DLL)
		add_definitions(-DFURY_API_EXPORT)
	endif()
endif()

# Vendored third-party submodules
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/SFML/CMakeLists.txt")
	message(FATAL_ERROR "SFML submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include/rapidjson/document.h")
	message(FATAL_ERROR "rapidjson submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/tinygltf/tiny_gltf.h")
	message(FATAL_ERROR "tinygltf submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/lua/lua.h")
	message(FATAL_ERROR "lua submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/sol2/include/sol/sol.hpp")
	message(FATAL_ERROR "sol2 submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer/src/meshoptimizer.h")
	message(FATAL_ERROR "meshoptimizer missing — vendor src/meshoptimizer.h and the split .cpp files under engine/ThirdParty/meshoptimizer/")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/nfd/CMakeLists.txt")
	message(FATAL_ERROR "nfd submodule missing — run: git submodule update --init --recursive")
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/JoltPhysics/Jolt/Jolt.h")
	message(FATAL_ERROR "JoltPhysics submodule missing - run: git submodule update --init --recursive")
endif()
if(FURY_WITH_TRACY AND NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/tracy/public/TracyClient.cpp")
	message(FATAL_ERROR "tracy submodule missing - run: git submodule update --init --recursive (or configure with -DFURY_WITH_TRACY=OFF)")
endif()
if(FURY_RHI_VULKAN)
	foreach(_VULKAN_DEP Vulkan-Headers/include/vulkan/vulkan.h volk/volk.h VulkanMemoryAllocator/include/vk_mem_alloc.h)
		if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/${_VULKAN_DEP}")
			message(FATAL_ERROR "Vulkan dependency missing: ${_VULKAN_DEP}; run git submodule update --init --recursive")
		endif()
	endforeach()
	include_directories(SYSTEM
		${PROJECT_SOURCE_DIR}/ThirdParty/Vulkan-Headers/include
		${PROJECT_SOURCE_DIR}/ThirdParty/volk
		${PROJECT_SOURCE_DIR}/ThirdParty/VulkanMemoryAllocator/include)
endif()
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/imgui_test_engine/imgui_test_engine/imgui_te_engine.h")
	message(FATAL_ERROR "imgui_test_engine submodule missing - run: git submodule update --init --recursive")
endif()

# Kraut-CLI tree toolchain (add-kraut-vegetation). Vendored submodule built
# via ExternalProject: Kraut's CMake is a standalone superbuild (own Output/
# layout, FetchContent for SDL2/ImGui/glew) that would drag its targets and
# options into our graph via add_subdirectory. Only KrautCLI (+ KrautPreview
# when enabled) are built -- the Qt editor stays off. Binaries are copied
# next to fury/furye POST_BUILD (FBX2glTF pattern) by CopyKrautTools.cmake.
option(FURY_WITH_KRAUT "Build KrautCLI + KrautPreview tools (ThirdParty/Kraut submodule)." ON)
option(FURY_WITH_KRAUT_PREVIEW "Build KrautPreview (fetches SDL2 at configure time; off = KrautCLI only)." ON)

# Slang shader compiler prebuilts (see ThirdParty/slang/README.md): the
# package is staged under <exe dir>/slang/ beside each binary and linked
# in-process by ShaderCompiler.cpp.
#
# The payload is not in git: configure fetches the pinned release when the
# local copy is missing or holds another version (marker file in the payload
# dir). -DFURY_WITH_SLANG=OFF skips it entirely.
option(FURY_WITH_SLANG "Link and stage the in-process Slang compiler (fetched into ThirdParty/slang when missing)." ON)
set(FURY_SLANG_VERSION "v2026.19")
if(OS_MACOSX)
	set(FURY_SLANG_PLATFORM_DIR "macos-arm64")
	set(FURY_SLANG_ARCHIVE_NAME "slang-2026.19-macos-aarch64.tar.gz")
	set(FURY_SLANG_ARCHIVE_TYPE "TAR_GZ")
elseif(OS_WINDOWS)
	set(FURY_SLANG_PLATFORM_DIR "windows-x86_64")
	set(FURY_SLANG_ARCHIVE_NAME "slang-2026.19-windows-x86_64.zip")
	set(FURY_SLANG_ARCHIVE_TYPE "ZIP")
else()
	set(FURY_SLANG_PLATFORM_DIR "linux-x86_64")
	set(FURY_SLANG_ARCHIVE_NAME "slang-2026.19-linux-x86_64-glibc-2.27.tar.gz")
	set(FURY_SLANG_ARCHIVE_TYPE "TAR_GZ")
endif()
set(FURY_SLANG_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/slang/${FURY_SLANG_PLATFORM_DIR}")
if(FURY_WITH_SLANG)
	include("${PROJECT_SOURCE_DIR}/../tools/cmake/FetchPinnedArchive.cmake")
	fetch_pinned_archive(
		DEST_DIR "${FURY_SLANG_DIR}"
		VERSION "${FURY_SLANG_VERSION}"
		URL "https://github.com/shader-slang/slang/releases/download/${FURY_SLANG_VERSION}/${FURY_SLANG_ARCHIVE_NAME}"
		ARCHIVE "${FURY_SLANG_ARCHIVE_TYPE}")
endif()

if(FURY_WITH_DXC)
	if(NOT OS_WINDOWS)
		message(FATAL_ERROR "FURY_WITH_DXC is only supported on Windows")
	endif()
	set(FURY_DXC_VERSION "v1.10.2611")
	set(FURY_DXC_ARCHIVE_NAME "dxc_2026_11_26.zip")
	set(FURY_DXC_HASH "c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113")
	set(FURY_DXC_PLATFORM_DIR "windows-x86_64")
	set(FURY_DXC_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/dxc/${FURY_DXC_PLATFORM_DIR}")
	include("${PROJECT_SOURCE_DIR}/../tools/cmake/FetchPinnedArchive.cmake")
	fetch_pinned_archive(
		DEST_DIR "${FURY_DXC_DIR}"
		VERSION "${FURY_DXC_VERSION}"
		URL "https://github.com/microsoft/DirectXShaderCompiler/releases/download/${FURY_DXC_VERSION}/${FURY_DXC_ARCHIVE_NAME}"
		ARCHIVE ZIP
		HASH "${FURY_DXC_HASH}")
	foreach(_FURY_DXC_FILE
		inc/dxcapi.h
		lib/x64/dxcompiler.lib
		bin/x64/dxcompiler.dll
		bin/x64/dxil.dll)
		if(NOT EXISTS "${FURY_DXC_DIR}/${_FURY_DXC_FILE}")
			message(FATAL_ERROR "Pinned DXC payload missing ${_FURY_DXC_FILE} in ${FURY_DXC_DIR}")
		endif()
	endforeach()
	include_directories(SYSTEM "${FURY_DXC_DIR}/inc")
	add_compile_definitions(FURY_WITH_DXC=1 FURY_DXC_VERSION="${FURY_DXC_VERSION}")
endif()

if(FURY_RHI_WEBGPU OR FURY_WITH_TINT)
	set(FURY_DAWN_REVISION "3c897ef8683353da7a16b53ccf2a5a46a2e3b920")
	if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/dawn/CMakeLists.txt")
		message(FATAL_ERROR "Dawn submodule missing - run: git submodule update --init engine/ThirdParty/dawn")
	endif()
	find_package(Git REQUIRED)
	execute_process(
		COMMAND "${GIT_EXECUTABLE}" -C "${PROJECT_SOURCE_DIR}/ThirdParty/dawn" rev-parse HEAD
		OUTPUT_VARIABLE FURY_DAWN_ACTUAL_REVISION
		OUTPUT_STRIP_TRAILING_WHITESPACE
		COMMAND_ERROR_IS_FATAL ANY)
	if(NOT FURY_DAWN_ACTUAL_REVISION STREQUAL FURY_DAWN_REVISION)
		message(FATAL_ERROR "Dawn revision ${FURY_DAWN_ACTUAL_REVISION} does not match required ${FURY_DAWN_REVISION}")
	endif()

	set(DAWN_FETCH_DEPENDENCIES ON CACHE BOOL "" FORCE)
	set(DAWN_BUILD_SAMPLES OFF CACHE BOOL "" FORCE)
	set(DAWN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
	set(DAWN_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
	set(DAWN_BUILD_PROTOBUF OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
	set(DAWN_USE_GLFW OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_NULL OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_SWIFTSHADER OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_D3D11 OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_DESKTOP_GL OFF CACHE BOOL "" FORCE)
	set(DAWN_ENABLE_OPENGLES OFF CACHE BOOL "" FORCE)
	if(FURY_RHI_WEBGPU)
		set(DAWN_BUILD_MONOLITHIC_LIBRARY "SHARED" CACHE STRING "" FORCE)
		set(DAWN_ENABLE_METAL ${APPLE} CACHE BOOL "" FORCE)
		set(DAWN_ENABLE_D3D12 ${OS_WINDOWS} CACHE BOOL "" FORCE)
	else()
		set(DAWN_BUILD_MONOLITHIC_LIBRARY "OFF" CACHE STRING "" FORCE)
		set(DAWN_ENABLE_METAL OFF CACHE BOOL "" FORCE)
		set(DAWN_ENABLE_D3D12 OFF CACHE BOOL "" FORCE)
	endif()
	set(TINT_BUILD_TESTS OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_CMD_TOOLS OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_IR_BINARY OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_GLSL_WRITER OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_GLSL_VALIDATOR OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_HLSL_WRITER ${OS_WINDOWS} CACHE BOOL "" FORCE)
	set(TINT_BUILD_MSL_WRITER ${APPLE} CACHE BOOL "" FORCE)
	set(TINT_BUILD_SPV_READER ON CACHE BOOL "" FORCE)
	set(TINT_BUILD_SPV_WRITER OFF CACHE BOOL "" FORCE)
	set(TINT_BUILD_WGSL_READER ON CACHE BOOL "" FORCE)
	set(TINT_BUILD_WGSL_WRITER ON CACHE BOOL "" FORCE)
	set(TINT_BUILD_NULL_WRITER OFF CACHE BOOL "" FORCE)

	set(_FURY_SAVED_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
	set(BUILD_SHARED_LIBS OFF)
	add_subdirectory(ThirdParty/dawn)
	set(BUILD_SHARED_LIBS ${_FURY_SAVED_BUILD_SHARED_LIBS})
	add_compile_definitions(FURY_DAWN_REVISION="${FURY_DAWN_REVISION}")
endif()

set(FURY_MOLTENVK_VERSION "v1.4.2")
set(FURY_MOLTENVK_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/MoltenVK/${FURY_MOLTENVK_VERSION}")
if(OS_MACOSX AND FURY_RHI_VULKAN)
	include("${PROJECT_SOURCE_DIR}/../tools/cmake/FetchPinnedArchive.cmake")
	fetch_pinned_archive(
		DEST_DIR "${FURY_MOLTENVK_DIR}"
		VERSION "${FURY_MOLTENVK_VERSION}"
		URL "https://github.com/KhronosGroup/MoltenVK/releases/download/${FURY_MOLTENVK_VERSION}/MoltenVK-macos.tar"
		ARCHIVE "TAR"
		HASH "f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e"
		SUBPATH "MoltenVK/MoltenVK/dynamic/dylib/macOS")
endif()

if(FURY_WITH_KRAUT)
	if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/Kraut/CMakeLists.txt")
		message(FATAL_ERROR "Kraut submodule missing - run: git submodule update --init --recursive (or configure with -DFURY_WITH_KRAUT=OFF)")
	endif()

	include(ExternalProject)
	if(FURY_WITH_KRAUT_PREVIEW)
		set(FURY_KRAUT_PREVIEW_OPT ON)
	else()
		set(FURY_KRAUT_PREVIEW_OPT OFF)
	endif()
	# Forward the macOS arch/target settings only when set (empty values
	# would break the subbuild).
	set(FURY_KRAUT_OSX_ARGS "")
	if(CMAKE_OSX_ARCHITECTURES)
		list(APPEND FURY_KRAUT_OSX_ARGS -DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES})
	endif()
	if(CMAKE_OSX_DEPLOYMENT_TARGET)
		list(APPEND FURY_KRAUT_OSX_ARGS -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
	endif()
	# GLEW 2.2 (fetched by KrautPreview) unconditionally appends -framework
	# AGL on Apple. AGL is gone from the macOS SDK, so the link fails; glew.c
	# references no AGL symbol, so an empty AGL_LIBRARY drops it.
	set(FURY_KRAUT_AGL_OPT "")
	if(OS_MACOSX)
		set(FURY_KRAUT_AGL_OPT -DAGL_LIBRARY:FILEPATH=)
	endif()
	# POLICY_VERSION_MINIMUM: Kraut's vendored FetchContent deps (SDL2 2.30.5)
	# predate CMake 3.5+ policy requirements.
	# BUILD_ALWAYS: the submodule's content changes when the pin moves (git
	# checkout), which stamp-based staleness can't see; the subbuild is
	# incremental, so the re-invocation is cheap when nothing changed.
	ExternalProject_Add(kraut_tools
		SOURCE_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/Kraut"
		BINARY_DIR "${CMAKE_BINARY_DIR}/kraut"
		CMAKE_ARGS
			-DCMAKE_BUILD_TYPE=Release
			${FURY_KRAUT_OSX_ARGS}
			${FURY_KRAUT_AGL_OPT}
			-DKRAUT_BUILD_EDITOR=OFF
			-DKRAUT_BUILD_PREVIEW=${FURY_KRAUT_PREVIEW_OPT}
			-DCMAKE_POLICY_VERSION_MINIMUM=3.5
		BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release
		UPDATE_COMMAND ""
		BUILD_ALWAYS ON
		INSTALL_COMMAND ""
	)
endif()

# SFML 3.1: build only the modules we actually need
set(SFML_BUILD_AUDIO OFF CACHE BOOL "" FORCE)
set(SFML_BUILD_NETWORK OFF CACHE BOOL "" FORCE)
set(SFML_BUILD_GRAPHICS ON CACHE BOOL "" FORCE)
set(SFML_BUILD_WINDOW ON CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/SFML)

if(FURY_WINDOW_BACKEND_SDL)
	if(NOT EXISTS "${PROJECT_SOURCE_DIR}/ThirdParty/SDL/CMakeLists.txt")
		message(FATAL_ERROR "SDL submodule missing - run: git submodule update --init --recursive")
	endif()
	set(SDL_SHARED OFF CACHE BOOL "" FORCE)
	set(SDL_STATIC ON CACHE BOOL "" FORCE)
	set(SDL_TEST OFF CACHE BOOL "" FORCE)
	set(SDL_TESTS OFF CACHE BOOL "" FORCE)
	set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
	set(SDL_HAPTIC OFF CACHE BOOL "" FORCE)
	set(SDL_SENSOR OFF CACHE BOOL "" FORCE)
	set(SDL_JOYSTICK ON CACHE BOOL "" FORCE)
	set(SDL_VIDEO ON CACHE BOOL "" FORCE)
	set(SDL_OPENGLES OFF CACHE BOOL "" FORCE)
	add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/SDL)
endif()
# SFML's patched freetype assumes HarfBuzz, so libfreetype.a has undefined
# hb_* refs. Previously only SFML::Graphics (unlinked by our binaries)
# consumed it; rmlui_core links freetype without harfbuzz and the final link
# fails. Declare the real dependency instead of patching vendored sources.
if(TARGET freetype AND TARGET harfbuzz)
	target_link_libraries(freetype PUBLIC harfbuzz)
endif()

# Lua 5.4: upstream is Makefile-only with sources flat at repo root.
# We compile them into a static library here. Exclude the standalone-interpreter
# main (lua.c) and the alternative single-file build (onelua.c) to avoid
# duplicate-symbol / unwanted-main errors.
file(GLOB LUA_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/lua/*.c)
list(REMOVE_ITEM LUA_SRC
	${PROJECT_SOURCE_DIR}/ThirdParty/lua/lua.c
	${PROJECT_SOURCE_DIR}/ThirdParty/lua/onelua.c)
add_library(lua STATIC ${LUA_SRC})
target_include_directories(lua SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/ThirdParty/lua)
target_compile_definitions(lua PRIVATE
	$<$<PLATFORM_ID:Darwin>:LUA_USE_MACOSX>
	$<$<PLATFORM_ID:Linux>:LUA_USE_LINUX>)
set_property(TARGET lua PROPERTY POSITION_INDEPENDENT_CODE ON)
# Predefined so RmlUi's Dependencies.cmake skips its find_package(Lua)
# (it guards on NOT TARGET Lua::Lua) and binds against our 5.4 build.
# INTERFACE IMPORTED, not ALIAS: upstream then aliases it to
# RmlUi::External::Lua, and CMake forbids aliasing an alias.
add_library(Lua::Lua INTERFACE IMPORTED)
set_target_properties(Lua::Lua PROPERTIES INTERFACE_LINK_LIBRARIES lua)

# sol2 is header-only.
include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/sol2/include)

# meshoptimizer: vendored split-source layout (mirrors the upstream
# "src/" dir; .cpp files are split per algorithm). MIT licensed.
# Built as a static library so the C API gets a proper CMake target
# and the wrapper in engine/Fury/MeshSimplifier.cpp links via
# target_link_libraries.
file(GLOB MESHO_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer/src/*.cpp)
add_library(meshoptimizer STATIC ${MESHO_SRC})
target_include_directories(meshoptimizer SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer/src)
set_property(TARGET meshoptimizer PROPERTY POSITION_INDEPENDENT_CODE ON)

# Tracy profiler client: single-TU build; TRACY_ENABLE/TRACY_ON_DEMAND are
# PUBLIC so linking `tracy` arms the Profiler.h macros in engine sources.
if(FURY_WITH_TRACY)
	add_library(tracy STATIC ${PROJECT_SOURCE_DIR}/ThirdParty/tracy/public/TracyClient.cpp)
	target_include_directories(tracy SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/ThirdParty/tracy/public)
	target_compile_definitions(tracy PUBLIC TRACY_ENABLE TRACY_ON_DEMAND)
	set_property(TARGET tracy PROPERTY POSITION_INDEPENDENT_CODE ON)
endif()

# JoltPhysics: vendored submodule (v5.6.0), built via its own Build/CMakeLists.txt
# (the SFML/nfd add_subdirectory precedent). When embedded like this, Jolt's
# cmake auto-disables its unit tests / samples / viewer targets (guarded by
# CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR) - only the Jolt static
# lib is produced. ENABLE_ALL_WARNINGS OFF keeps Jolt's warnings-as-errors
# away from our toolchain; FLOATING_POINT_EXCEPTIONS OFF because we embed Jolt
# in a process that also runs GL/ImGui code; ENABLE_INSTALL OFF keeps our
# install() surface unchanged. The Jolt target exports its include dir +
# config defines (JPH_*) PUBLIC, so consumers just link `Jolt`.
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
# Jolt defaults its MSVC runtime library to static (/MT) via the
# USE_STATIC_MSVC_RUNTIME_LIBRARY option. The rest of fury3d links against
# the dynamic CRT (/MD); mixing static-CRT Jolt into our MDd objects
# produces LNK2038 /RuntimeLibrary mismatches and LNK2005 duplicate
# symbol errors at link time (MSVCP140D is already linked from the rest
# of the project). Disable Jolt's static CRT so it inherits /MD.
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/JoltPhysics/Build)

# RmlUi 6.3: vendored submodule via add_subdirectory (SFML/Jolt precedent).
# Lua::Lua is predefined above so upstream's find_package(Lua) is skipped.
# FreeType comes from SFML Graphics' FetchContent (VER-2-14-3, built from
# source with all optional deps OFF) - its OVERRIDE_FIND_PACKAGE redirects
# RmlUi's find_package(Freetype) to that same hermetic build, so the whole
# engine shares one freetype. SAMPLES/TESTS OFF skips Backends/ entirely;
# install rules are skipped by upstream under add_subdirectory. RmlUi headers
# are treated as SYSTEM (below) so -Wall stays ours.
set(RMLUI_LUA_BINDINGS ON CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS_LIBRARY lua CACHE STRING "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/RmlUi)

# SPIRV-Cross: vendored submodule via add_subdirectory (SFML/Jolt precedent).
# Static core+glsl+msl (+hlsl with FURY_WITH_DXC) for Slang SPIR-V lowering.
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_CLI OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_GLSL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_HLSL ${FURY_WITH_DXC} CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_MSL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_CPP OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_REFLECT OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_UTIL OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_STATIC ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/SPIRV-Cross)
foreach(_RMLUI_TGT rmlui_core rmlui_debugger rmlui_lua)
	get_target_property(_RMLUI_IFACE ${_RMLUI_TGT} INTERFACE_INCLUDE_DIRECTORIES)
	if(_RMLUI_IFACE)
		set_target_properties(${_RMLUI_TGT} PROPERTIES
			INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_RMLUI_IFACE}")
	endif()
endforeach()
message(STATUS "fury3d: RmlUi 6.3 configured (freetype via SFML FetchContent)")

# The engine's own headers stay a normal -I path: we WANT -Wall to apply to
# them. Every vendored ThirdParty path below is marked SYSTEM (-isystem on
# GCC/Clang) so warnings raised inside vendored headers are suppressed without
# touching the vendored sources or weakening -Wall for engine code. This is
# what silences rapidjson's std::iterator deprecations, stb_image.h's unused
# static, and ImReflect's unused type alias.
include_directories(${PROJECT_SOURCE_DIR})

# Editor icons: embed the Iconoir SVGs listed in
# ThirdParty/iconoir/editor-icons.txt as Fury/Editor/EditorIconData.h.
set(FURY_ICONOIR_DIR ${PROJECT_SOURCE_DIR}/ThirdParty/iconoir)
execute_process(
	COMMAND ${CMAKE_COMMAND}
		"-DICONOIR_DIR=${FURY_ICONOIR_DIR}"
		"-DOUT=${PROJECT_BINARY_DIR}/Fury/Editor/EditorIconData.h"
		-P ${PROJECT_SOURCE_DIR}/Tools/embed_iconoir.cmake
	RESULT_VARIABLE FURY_ICONOIR_RESULT)
if(NOT FURY_ICONOIR_RESULT EQUAL 0)
	message(FATAL_ERROR "Failed to embed the Iconoir icons")
endif()
file(GLOB FURY_ICONOIR_SVG ${FURY_ICONOIR_DIR}/icons/*.svg)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	${FURY_ICONOIR_DIR}/editor-icons.txt ${FURY_ICONOIR_SVG})
include_directories(${PROJECT_BINARY_DIR})

set(FURY_BRANDING_DIR "${PROJECT_SOURCE_DIR}/../tools/branding")
execute_process(
	COMMAND ${CMAKE_COMMAND}
		"-DICON_PNG=${FURY_BRANDING_DIR}/fury3d-mark-icon.png"
		"-DICON16_PNG=${FURY_BRANDING_DIR}/fury3d-mark-icon-16.png"
		"-DICON24_PNG=${FURY_BRANDING_DIR}/fury3d-mark-icon-24.png"
		"-DICON32_PNG=${FURY_BRANDING_DIR}/fury3d-mark-icon-32.png"
		"-DICON48_PNG=${FURY_BRANDING_DIR}/fury3d-mark-icon-48.png"
		"-DLOGO_PNG=${FURY_BRANDING_DIR}/fury3d-logo-splash.png"
		"-DOUT=${PROJECT_BINARY_DIR}/Fury/BrandingData.h"
		-P ${PROJECT_SOURCE_DIR}/Tools/embed_branding.cmake
	RESULT_VARIABLE FURY_BRANDING_RESULT)
if(NOT FURY_BRANDING_RESULT EQUAL 0)
	message(FATAL_ERROR "Failed to embed the brand images")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
	${FURY_BRANDING_DIR}/fury3d-mark-icon.png ${FURY_BRANDING_DIR}/fury3d-mark-icon-16.png
	${FURY_BRANDING_DIR}/fury3d-mark-icon-24.png ${FURY_BRANDING_DIR}/fury3d-mark-icon-32.png
	${FURY_BRANDING_DIR}/fury3d-mark-icon-48.png ${FURY_BRANDING_DIR}/fury3d-logo-splash.png)

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include)

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty)

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/STB)

# Slang compiler API headers; lib/ linking arrives with the IShaderCompiler task.
if(FURY_WITH_SLANG AND EXISTS "${FURY_SLANG_DIR}/include")
	include_directories(SYSTEM ${FURY_SLANG_DIR}/include)
endif()

# apple/metal-cpp: header-only C++ bindings (one impl TU inside RHI/Metal).
# The headers include as <Metal/Metal.hpp> / <QuartzCore/QuartzCore.hpp>.
if(OS_MACOSX AND FURY_RHI_METAL)
	include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/metal-cpp)
endif()

file(GLOB IMGUI_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/*.cpp)
include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui)
list(APPEND IMGUI_SRC
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_opengl3.cpp
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_sfml3.cpp)
if(FURY_WINDOW_BACKEND_SDL)
	list(APPEND IMGUI_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_sdl2.cpp)
endif()
if(FURY_RHI_VULKAN)
	set(IMGUI_VULKAN_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_vulkan.cpp)
	set_source_files_properties(${IMGUI_VULKAN_SRC} PROPERTIES COMPILE_DEFINITIONS "VK_NO_PROTOTYPES")
	list(APPEND IMGUI_SRC ${IMGUI_VULKAN_SRC})
endif()
# Upstream ships the Metal renderer as Objective-C++ (.mm, so the .cpp glob
# misses it) and it reaches the engine's Metal objects through metal-cpp,
# which the Metal backend already includes.
if(OS_MACOSX AND FURY_RHI_METAL)
	set(IMGUI_METAL_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_metal.mm)
	set_source_files_properties(${IMGUI_METAL_SRC} PROPERTIES COMPILE_DEFINITIONS "IMGUI_IMPL_METAL_CPP")
	list(APPEND IMGUI_SRC ${IMGUI_METAL_SRC})
endif()
if(OS_WINDOWS AND FURY_RHI_D3D12)
	list(APPEND IMGUI_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/ImGui/backends/imgui_impl_dx12.cpp)
endif()

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/LZ4)
file(GLOB LZ4_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/LZ4/*.c)

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/SHA1)
file(GLOB SHA1_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/SHA1/*.c)

# KTX-Software vendored CLI (pinned; committed binaries, see
# ThirdParty/KTX-Software/README.md). The pinned version string is part
# of DDC keys, so bumping FURY_KTX_VERSION recooks textures.
set(FURY_KTX_VERSION "4.4.2")
if(OS_MACOSX)
	if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
		set(FURY_KTX_PLATFORM "mac-arm64")
	else()
		set(FURY_KTX_PLATFORM "mac-x64")
	endif()
elseif(OS_WINDOWS)
	set(FURY_KTX_PLATFORM "win-x64")
else()
	set(FURY_KTX_PLATFORM "linux-x64")
endif()
set(FURY_KTX_TOOL_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/KTX-Software/${FURY_KTX_VERSION}/${FURY_KTX_PLATFORM}")

include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/tinygltf)
set(TINYGLTF_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/tinygltf/tiny_gltf.cc)
set_source_files_properties(${TINYGLTF_SRC} PROPERTIES COMPILE_DEFINITIONS "TINYGLTF_NO_STB_IMAGE;TINYGLTF_NO_STB_IMAGE_WRITE")

# Editor-only include paths. Applied globally so the editor sources
# in FURY_EDITOR_SRC resolve their headers, but only furye consumes
# that source list — fury never sees these symbols.
include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/ImReflect)
include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/ThirdParty/ImGuizmo)

if(OS_MACOSX)
	find_library(COREFOUNDATION_LIB CoreFoundation)
	find_package(OpenGL REQUIRED)
	include_directories(SYSTEM ${OPENGL_INCLUDE_DIR})
endif()

# Engine source split: FURY_CORE_SRC builds for both binaries; FURY_EDITOR_SRC
# only feeds furye. The Editor/*.cpp files are themselves wrapped in
# `#if WITH_EDITOR`, so even if they were accidentally compiled into fury
# they would compile to empty TUs — but splitting them out keeps the build
# graph honest and the symbol surface of fury small. Sources are listed
# explicitly (not globbed) so adding/removing a file is a deliberate change.
set(FURY_CORE_SRC
	${PROJECT_SOURCE_DIR}/Fury/AdaptiveProbeVolume.cpp
	${PROJECT_SOURCE_DIR}/Fury/AnimationClip.cpp
	${PROJECT_SOURCE_DIR}/Fury/AnimationPlayer.cpp
	${PROJECT_SOURCE_DIR}/Fury/AnimationState.cpp
	${PROJECT_SOURCE_DIR}/Fury/AnimationUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/Archive.cpp
	${PROJECT_SOURCE_DIR}/Fury/ArrayBuffers.cpp
	${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
	${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
	${PROJECT_SOURCE_DIR}/Fury/AssetStreamingConfig.cpp
	${PROJECT_SOURCE_DIR}/Fury/AssetStreamingManager.cpp
	${PROJECT_SOURCE_DIR}/Fury/AssetStreamingRuntime.cpp
	${PROJECT_SOURCE_DIR}/Fury/BodySetup.cpp
	${PROJECT_SOURCE_DIR}/Fury/BoxBounds.cpp
	${PROJECT_SOURCE_DIR}/Fury/Buffer.cpp
	${PROJECT_SOURCE_DIR}/Fury/BufferManager.cpp
	${PROJECT_SOURCE_DIR}/Fury/Camera.cpp
	${PROJECT_SOURCE_DIR}/Fury/CharacterController.cpp
	${PROJECT_SOURCE_DIR}/Fury/Cli.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodBuilder.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodImport.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodMeshAdapter.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodPayloadStore.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodSelection.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterRenderer.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodSerialization.cpp
	${PROJECT_SOURCE_DIR}/Fury/ClusterLodValidation.cpp
	${PROJECT_SOURCE_DIR}/Fury/Color.cpp
	${PROJECT_SOURCE_DIR}/Fury/Component.cpp
	${PROJECT_SOURCE_DIR}/Fury/ConfigLayers.cpp
	${PROJECT_SOURCE_DIR}/Fury/Console.cpp
	${PROJECT_SOURCE_DIR}/Fury/ConsoleFeatures.cpp
	${PROJECT_SOURCE_DIR}/Fury/ConsoleInput.cpp
	${PROJECT_SOURCE_DIR}/Fury/ConsoleManager.cpp
	${PROJECT_SOURCE_DIR}/Fury/CookPipeline.cpp
	${PROJECT_SOURCE_DIR}/Fury/Engine.cpp
	${PROJECT_SOURCE_DIR}/Fury/Entity.cpp
	${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/FbxConverter.cpp
	${PROJECT_SOURCE_DIR}/Fury/FileUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
	${PROJECT_SOURCE_DIR}/Fury/HashUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
	${PROJECT_SOURCE_DIR}/Fury/FramePacket.cpp
	${PROJECT_SOURCE_DIR}/Fury/Frustum.cpp
	${PROJECT_SOURCE_DIR}/Fury/GLLoader.cpp
	${PROJECT_SOURCE_DIR}/Fury/GltfImporter.cpp
	${PROJECT_SOURCE_DIR}/Fury/GameUI.cpp
	${PROJECT_SOURCE_DIR}/Fury/GameUIRenderer.cpp
	${PROJECT_SOURCE_DIR}/Fury/GpuDump.cpp
	${PROJECT_SOURCE_DIR}/Fury/GpuCapture.cpp
	${PROJECT_SOURCE_DIR}/Fury/GpuCaptureClient.cpp
	${PROJECT_SOURCE_DIR}/Fury/Gui.cpp
	${PROJECT_SOURCE_DIR}/Fury/InputUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/InstancedMeshRender.cpp
	${PROJECT_SOURCE_DIR}/Fury/InstancedMeshStreamer.cpp
	${PROJECT_SOURCE_DIR}/Fury/Joint.cpp
	${PROJECT_SOURCE_DIR}/Fury/JoyInputUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/KrautConverter.cpp
	${PROJECT_SOURCE_DIR}/Fury/Light.cpp
	${PROJECT_SOURCE_DIR}/Fury/LuaBindings.cpp
	${PROJECT_SOURCE_DIR}/Fury/Material.cpp
	${PROJECT_SOURCE_DIR}/Fury/MathUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/Matrix4.cpp
	${PROJECT_SOURCE_DIR}/Fury/Mesh.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshRender.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshSimplifier.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshStreamImport.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayloadStore.cpp
	${PROJECT_SOURCE_DIR}/Fury/MeshUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/DdcStore.cpp
	${PROJECT_SOURCE_DIR}/Fury/OcTree.cpp
	${PROJECT_SOURCE_DIR}/Fury/OcTreeNode.cpp
	${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
	${PROJECT_SOURCE_DIR}/Fury/Pass.cpp
	${PROJECT_SOURCE_DIR}/Fury/ParticleModules.cpp
	${PROJECT_SOURCE_DIR}/Fury/ParticleRenderer.cpp
	${PROJECT_SOURCE_DIR}/Fury/ParticleSystem.cpp
	${PROJECT_SOURCE_DIR}/Fury/PhysicsWorld.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/NullPlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/BrandIcon.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformImGui.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformTypes.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/SFMLPlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Pipeline.cpp
	${PROJECT_SOURCE_DIR}/Fury/Plane.cpp
	${PROJECT_SOURCE_DIR}/Fury/PlayerController.cpp
	${PROJECT_SOURCE_DIR}/Fury/PostProcessEffect.cpp
	${PROJECT_SOURCE_DIR}/Fury/PostProcessRegistry.cpp
	${PROJECT_SOURCE_DIR}/Fury/DeferredPipeline.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeBVH.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeBakeJob.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbePlacement.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeSnapshot.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeTracer.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeVolumeAsset.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeVolumeCodec.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProbeVolumeRHI.cpp
	${PROJECT_SOURCE_DIR}/Fury/ProfilerGpu.cpp
	${PROJECT_SOURCE_DIR}/Fury/Quaternion.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderQuery.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderMetrics.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderSettings.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderTarget.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderThread.cpp
	${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnostics.cpp
	${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnosticsDumps.cpp
	${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnosticsFormat.cpp
	${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnosticsOverlay.cpp
	${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnosticsProviders.cpp
	${PROJECT_SOURCE_DIR}/Fury/RenderUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/SkyAtmosphere.cpp
	${PROJECT_SOURCE_DIR}/Fury/StaticMeshMerger.cpp
	${PROJECT_SOURCE_DIR}/Fury/StreamedRHIResources.cpp
	${PROJECT_SOURCE_DIR}/Fury/StreamedRHIUploadService.cpp
	${PROJECT_SOURCE_DIR}/Fury/Heightmap.cpp
	${PROJECT_SOURCE_DIR}/Fury/OceanComponent.cpp
	${PROJECT_SOURCE_DIR}/Fury/OceanWaves.cpp
	${PROJECT_SOURCE_DIR}/Fury/BuoyancyComponent.cpp
	${PROJECT_SOURCE_DIR}/Fury/Terrain.cpp
	${PROJECT_SOURCE_DIR}/Fury/Scene.cpp
	${PROJECT_SOURCE_DIR}/Fury/SceneCompare.cpp
	${PROJECT_SOURCE_DIR}/Fury/SceneNode.cpp
	${PROJECT_SOURCE_DIR}/Fury/SH9.cpp
	${PROJECT_SOURCE_DIR}/Fury/Shader.cpp
	${PROJECT_SOURCE_DIR}/Fury/ShaderCompiler.cpp
	${PROJECT_SOURCE_DIR}/Fury/ShaderCache.cpp
	${PROJECT_SOURCE_DIR}/Fury/SphereBounds.cpp
	${PROJECT_SOURCE_DIR}/Fury/Texture.cpp
	${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
	${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
	${PROJECT_SOURCE_DIR}/Fury/Transform.cpp
	${PROJECT_SOURCE_DIR}/Fury/Uniform.cpp
	${PROJECT_SOURCE_DIR}/Fury/Vector4.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIBackend.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIProbeVolumeGolden.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIVisibilityProbe.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIShadowTileProbe.cpp
	${PROJECT_SOURCE_DIR}/Fury/ShadowAtlasPlanner.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/GLEnumMap.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/GLCommandList.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/GLInputAssembler.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/GLResources.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/GLShaderModule.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/OpenGL/RHIOpenGLDevice.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/RHIVulkanDevice.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12IndirectConversion.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalCommandList.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalEnumMap.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalIndirectEncoder.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalResources.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalShaderModule.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/RHIMetalDevice.cpp
	${PROJECT_SOURCE_DIR}/Fury/WaveSampler.cpp
	${PROJECT_SOURCE_DIR}/Fury/WgslCompiler.cpp)
if(FURY_WITH_TINT)
	if(MSVC)
		set_source_files_properties(${PROJECT_SOURCE_DIR}/Fury/WgslCompiler.cpp PROPERTIES COMPILE_OPTIONS "/std:c++20")
	else()
		set_source_files_properties(${PROJECT_SOURCE_DIR}/Fury/WgslCompiler.cpp PROPERTIES COMPILE_OPTIONS "-std=c++20")
	endif()
endif()
if(OS_WINDOWS AND FURY_WITH_DXC)
	list(APPEND FURY_CORE_SRC
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Dxc.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ShaderCompiler.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ShaderReflection.cpp)
endif()

if(FURY_WINDOW_BACKEND_SDL)
	list(APPEND FURY_CORE_SRC
		${PROJECT_SOURCE_DIR}/Fury/Platform/SDLEventTranslation.cpp
		${PROJECT_SOURCE_DIR}/Fury/Platform/SDLInputSmoke.cpp
		${PROJECT_SOURCE_DIR}/Fury/Platform/SDLPlatformWindow.cpp)
endif()

if(FURY_RHI_VULKAN)
	set(_FURY_VULKAN_SRC
		${PROJECT_SOURCE_DIR}/ThirdParty/volk/volk.c
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/VulkanMemory.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/VulkanEnumMap.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/VulkanResources.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/VulkanShaderModule.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/VulkanCommandList.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Vulkan/RHIVulkanDevice.cpp)
	list(APPEND FURY_CORE_SRC ${_FURY_VULKAN_SRC})
	set(_FURY_VULKAN_DEFINES VK_NO_PROTOTYPES)
	if(OS_WINDOWS)
		list(APPEND _FURY_VULKAN_DEFINES VK_USE_PLATFORM_WIN32_KHR)
	elseif(OS_MACOSX)
		list(APPEND _FURY_VULKAN_DEFINES VK_USE_PLATFORM_MACOS_MVK)
	endif()
	set_source_files_properties(${_FURY_VULKAN_SRC} PROPERTIES COMPILE_DEFINITIONS "${_FURY_VULKAN_DEFINES}")
endif()

if(OS_WINDOWS AND FURY_RHI_D3D12)
	list(APPEND FURY_CORE_SRC
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12EnumMap.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Resources.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Textures.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12RenderTargets.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12DescriptorArena.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ImGui.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12MipGeneration.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ShaderModules.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Pipelines.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12UploadArena.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12UniformState.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12CommandList.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Indirect.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/RHID3D12Device.cpp)
	set_source_files_properties(${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/RHID3D12Device.cpp
		PROPERTIES COMPILE_DEFINITIONS FURY_D3D12_SHADER_CACHE=1)
	if(NOT FURY_WITH_DXC)
		list(APPEND FURY_CORE_SRC ${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ShaderReflection.cpp)
		set_source_files_properties(${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12ShaderReflection.cpp
			PROPERTIES COMPILE_DEFINITIONS FURY_D3D12_REFLECTION_HOST=0)
	endif()
endif()

if(FURY_RHI_WEBGPU)
	list(APPEND FURY_CORE_SRC
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WgpuCompat.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUSpike.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUEnumMap.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUResources.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUReadback.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPURenderTargets.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUMips.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUShaderModule.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUGraphicsPipeline.h
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUCommandList.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUDrawSmoke.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/RHIWebGPUDevice.cpp)
endif()

# The ImGui Metal backend reaches the engine's Metal objects through
# metal-cpp, so both sides must agree on the binding.
if(OS_MACOSX AND FURY_RHI_METAL)
	set_source_files_properties(
		${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalCommandList.cpp
		${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/RHIMetalDevice.cpp
		PROPERTIES COMPILE_DEFINITIONS "IMGUI_IMPL_METAL_CPP")
endif()

set(FURY_EDITOR_SRC
	${PROJECT_SOURCE_DIR}/Fury/Editor/Editor.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/Editor3DPreview.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorAnimationWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorAssetPicker.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorAssetWindows.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorBodySetupWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorConfirmDialog.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorPackageDialog.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorFolderTree.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorGizmo.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorIcons.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorLog.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorNodeProperties.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorParticleWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorPicking.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorRenderJobs.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorSceneNodePicker.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorSelectionViz.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorSkyWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorTerrainWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorThemes.cpp
	${PROJECT_SOURCE_DIR}/Fury/Editor/EditorWindows.cpp
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGuizmo/ImGuizmo.cpp
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGuizmo/ImSequencer.cpp
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGuizmo/ImCurveEdit.cpp)

# nfd (nativefiledialog-extended) is integrated as a static library
# via add_subdirectory() — the SFML precedent. We force nfd's test /
# install options OFF so the editor build doesn't generate spurious
# targets or install rules. nfd's own CMake handles per-platform
# source selection (nfd_cocoa.m on macOS, nfd_win.cpp on Windows).
# Linux paths (GTK/portal/wayland) are inert here because fury3d
# doesn't build on Linux.
set(NFD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(NFD_BUILD_SDL2_TESTS OFF CACHE BOOL "" FORCE)
set(NFD_BUILD_GLFW3_TESTS OFF CACHE BOOL "" FORCE)
set(NFD_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/nfd)

if(OS_MACOSX)
	list(APPEND FURY_CORE_SRC "${PROJECT_SOURCE_DIR}/Fury/Platform/SFMLPlatformWindowMac.mm")
endif()

# Common path: the engine IS the executable. The launcher source lives in
# examples/main.cpp so demo authors can read it.
set(FURY_LAUNCHER_SRC "${PROJECT_SOURCE_DIR}/../examples/main.cpp")
if(NOT EXISTS "${FURY_LAUNCHER_SRC}")
	message(FATAL_ERROR "Launcher source not found at ${FURY_LAUNCHER_SRC} — examples/main.cpp must exist alongside engine/.")
endif()

set(FURY_COMMON_SRC ${FURY_CORE_SRC} ${IMGUI_SRC} ${LZ4_SRC} ${SHA1_SRC} ${TINYGLTF_SRC})

# macOS-only DPI shim. The file is Objective-C++ and the project's
# project() call already enables the OBJC language on APPLE (see top of
# this file). The shim is the only consumer of <AppKit/AppKit.h> and is
# gated in C++ by #if PLATFORM_MACOS so non-Apple builds that happen to
# pick up the file would be no-ops. See platform-window-dpi spec.
if(OS_MACOSX)
	list(APPEND FURY_COMMON_SRC "${PROJECT_SOURCE_DIR}/Fury/Engine_dpi_mac.mm")
	if(FURY_RHI_METAL OR FURY_RHI_VULKAN OR FURY_RHI_WEBGPU)
		# ObjC++ bridge: attaches a CAMetalLayer to the SFML window's NSView.
		list(APPEND FURY_COMMON_SRC "${PROJECT_SOURCE_DIR}/Fury/RHI/Metal/MetalWindowBridge.mm")
	endif()
endif()

# Windows-only V2 DPI awareness manifest. Linker flag form (`LINK_FLAGS`)
# is portable across MSVC, MinGW, and Clang. The manifest file is in
# engine/Resources/ and is shipped with the source tree. See
# platform-window-dpi spec.
if(OS_WINDOWS)
	set(_FURY_MANIFEST "${PROJECT_SOURCE_DIR}/Resources/fury.exe.manifest")
	set(_FURY_MANIFEST_FLAG "/MANIFESTINPUT:${_FURY_MANIFEST}")
endif()

if(OS_WINDOWS)
	# ws2_32 (FileUtil ntohl/htonl), comctl32 (SetWindowSubclass).
	set(FURY_PLATFORM_LIBS SFML::Window SFML::System opengl32 ws2_32 comctl32 lua meshoptimizer Jolt rmlui_core rmlui_debugger rmlui_lua)
elseif(OS_MACOSX)
	set(FURY_PLATFORM_LIBS SFML::Window SFML::System ${OPENGL_LIBRARIES} ${COREFOUNDATION_LIB} lua meshoptimizer Jolt rmlui_core rmlui_debugger rmlui_lua)
	if(FURY_RHI_METAL OR FURY_RHI_VULKAN OR FURY_RHI_WEBGPU)
		# Metal RHI backend: system frameworks + header-only metal-cpp include.
		list(APPEND FURY_PLATFORM_LIBS "-framework Metal" "-framework Foundation" "-framework QuartzCore" "-framework AppKit")
	endif()
endif()
if(FURY_WINDOW_BACKEND_SDL)
	list(APPEND FURY_PLATFORM_LIBS SDL2::SDL2-static)
endif()
if(FURY_RHI_WEBGPU)
	list(APPEND FURY_PLATFORM_LIBS dawn::webgpu_dawn)
endif()

# Shader cross-compile toolchain (Fury/ShaderCompiler.cpp): in-process Slang
# front-end + SPIRV-Cross static libs (MSL codegen derives from GLSL).
if(FURY_WITH_SLANG)
	if(OS_WINDOWS)
		set(FURY_SLANG_LINK_LIBRARY "${FURY_SLANG_DIR}/lib/slang.lib")
	elseif(OS_MACOSX)
		set(FURY_SLANG_LINK_LIBRARY "${FURY_SLANG_DIR}/lib/libslang.dylib")
	else()
		set(FURY_SLANG_LINK_LIBRARY "${FURY_SLANG_DIR}/lib/libslang.so")
	endif()
	list(APPEND FURY_PLATFORM_LIBS "${FURY_SLANG_LINK_LIBRARY}" spirv-cross-msl spirv-cross-glsl spirv-cross-core)
	if(FURY_WITH_DXC)
		list(APPEND FURY_PLATFORM_LIBS spirv-cross-hlsl "${FURY_DXC_DIR}/lib/x64/dxcompiler.lib" ole32)
	endif()
endif()
if(FURY_WITH_TRACY)
	# Tracy needs winsock2 (ws2_32) and dial-up box (dbghelp) on Windows.
	if(OS_WINDOWS)
		list(APPEND FURY_PLATFORM_LIBS tracy dbghelp)
	else()
		list(APPEND FURY_PLATFORM_LIBS tracy pthread dl)
	endif()
endif()

# Path to the host-platform FBX2glTF binary copied next to each executable.
if(OS_MACOSX)
	set(FBX2GLTF_BINARY "FBX2glTF-darwin-x64")
elseif(OS_WINDOWS)
	set(FBX2GLTF_BINARY "FBX2glTF-windows-x64.exe")
else()
	set(FBX2GLTF_BINARY "FBX2glTF-linux-x64")
endif()
set(FBX2GLTF_SRC_BINARY "${PROJECT_SOURCE_DIR}/ThirdParty/FBX2glTF/${FBX2GLTF_BINARY}")

# Runtime output next to example content by default; isolated builds can override it.
set(FURY_RUNTIME_OUTPUT_DIR "${PROJECT_SOURCE_DIR}/../examples" CACHE PATH "Runtime output directory for fury executables")

option(FURY_WITH_GFXRECON "Stage pinned gfxrecon-gui capture tools" ON)
set(FURY_GFXRECON_HOME "" CACHE PATH "Explicit gfxrecon-gui home override")
set(FURY_GFXRECON_CLI "" CACHE FILEPATH "Explicit gfxrecon-cli path override")
set(FURY_GFXRECON_GUI "" CACHE PATH "Explicit gfxrecon-gui path override")
set(FURY_GFXRECON_VERSION "v0.1.3")
set(FURY_GFXRECON_STAGE OFF)
if(FURY_WITH_GFXRECON AND ((OS_MACOSX AND CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64") OR (OS_WINDOWS AND CMAKE_SIZEOF_VOID_P EQUAL 8)))
	if(NOT FURY_GFXRECON_HOME)
		if(OS_MACOSX)
			set(FURY_GFXRECON_PLATFORM "macos-arm64")
			set(FURY_GFXRECON_HASH "9cc2974e769740656220c0bb12f889c459932aa4d8cc6cf58425f4bfb7945366")
		else()
			set(FURY_GFXRECON_PLATFORM "windows-x64")
			set(FURY_GFXRECON_HASH "53150bfef74c9948b2a8ca1d6d6fa1186a58ff4d680bf097dd5bbbbab8ea2155")
		endif()
		set(FURY_GFXRECON_HOME "${PROJECT_SOURCE_DIR}/ThirdParty/gfxrecon-gui/${FURY_GFXRECON_VERSION}/${FURY_GFXRECON_PLATFORM}")
		include("${PROJECT_SOURCE_DIR}/../tools/cmake/FetchPinnedArchive.cmake")
		fetch_pinned_archive(
			DEST_DIR "${FURY_GFXRECON_HOME}"
			VERSION "${FURY_GFXRECON_VERSION}"
			URL "https://github.com/sindney/gfxrecon-gui/releases/download/${FURY_GFXRECON_VERSION}/gfxrecon-gui-${FURY_GFXRECON_PLATFORM}.zip"
			ARCHIVE ZIP
			HASH "${FURY_GFXRECON_HASH}"
			SUBPATH "gfxrecon-gui")
	endif()
	if(OS_MACOSX)
		set(FURY_GFXRECON_CLI_NAME "gfxrecon-cli")
		set(FURY_GFXRECON_GUI_NAME "gfxrecon-gui.app")
	else()
		set(FURY_GFXRECON_CLI_NAME "gfxrecon-cli.exe")
		set(FURY_GFXRECON_GUI_NAME "gfxrecon-gui.exe")
	endif()
	if(NOT FURY_GFXRECON_CLI)
		set(FURY_GFXRECON_CLI "${FURY_GFXRECON_HOME}/${FURY_GFXRECON_CLI_NAME}")
	endif()
	if(NOT FURY_GFXRECON_GUI)
		set(FURY_GFXRECON_GUI "${FURY_GFXRECON_HOME}/${FURY_GFXRECON_GUI_NAME}")
	endif()
	if(EXISTS "${FURY_GFXRECON_CLI}" AND EXISTS "${FURY_GFXRECON_GUI}")
		set(FURY_GFXRECON_STAGE ON)
	endif()
endif()

# Staging the vendored tool payloads (ktx CLI, slang compiler) into the
# shared runtime output dir. One target, one pass: a per-target copy step
# would have three concurrent copies writing the same directory and the
# parallel build would fail.
#   - KTX-Software CLI (see ThirdParty/KTX-Software/README.md) so the cook
#     command finds ktx beside furye-cli. A missing platform dir is fine:
#     cook then resolves via FURY_KTX_CLI or fails with an actionable error.
#   - Slang compiler + modules (see ThirdParty/slang/README.md): the vendored
#     package layout is staged under <exe dir>/slang/ so libslang and its GLSL
#     modules resolve at runtime.
if(EXISTS "${FURY_KTX_TOOL_DIR}/ktx${CMAKE_EXECUTABLE_SUFFIX}" OR (FURY_WITH_SLANG AND EXISTS "${FURY_SLANG_DIR}/bin") OR (OS_MACOSX AND FURY_RHI_VULKAN) OR FURY_RHI_WEBGPU OR FURY_GFXRECON_STAGE OR (OS_WINDOWS AND FURY_WITH_DXC))
	add_custom_target(fury_stage_tools
		COMMENT "Staging ktx, slang, MoltenVK, Dawn, gfxrecon, and DXC next to the engine binaries")
	if(EXISTS "${FURY_KTX_TOOL_DIR}/ktx${CMAKE_EXECUTABLE_SUFFIX}")
		add_custom_command(TARGET fury_stage_tools POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_directory
				"${FURY_KTX_TOOL_DIR}"
				"${FURY_RUNTIME_OUTPUT_DIR}"
			VERBATIM)
	endif()
	if(FURY_WITH_SLANG AND EXISTS "${FURY_SLANG_DIR}/bin")
		add_custom_command(TARGET fury_stage_tools POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_directory
				"${FURY_SLANG_DIR}"
				"${FURY_RUNTIME_OUTPUT_DIR}/slang"
			VERBATIM)
		if(OS_WINDOWS)
			add_custom_command(TARGET fury_stage_tools POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_directory
					"${FURY_SLANG_DIR}/bin"
					"${FURY_RUNTIME_OUTPUT_DIR}"
				VERBATIM)
		endif()
	endif()
	if(OS_MACOSX AND FURY_RHI_VULKAN)
		add_custom_command(TARGET fury_stage_tools POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_directory
				"${FURY_MOLTENVK_DIR}"
				"${FURY_RUNTIME_OUTPUT_DIR}"
			VERBATIM)
	endif()
	if(FURY_RHI_WEBGPU)
		add_dependencies(fury_stage_tools webgpu_dawn)
		add_custom_command(TARGET fury_stage_tools POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				"$<TARGET_FILE:webgpu_dawn>"
				"${FURY_RUNTIME_OUTPUT_DIR}/$<TARGET_FILE_NAME:webgpu_dawn>"
			VERBATIM)
		if(OS_WINDOWS)
			find_file(FURY_D3DCOMPILER_47_DLL
				NAMES d3dcompiler_47.dll
				PATHS
					"$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Redist/D3D/x64"
					"$ENV{WINDIR}/System32"
				NO_DEFAULT_PATH
				REQUIRED)
			add_custom_command(TARGET fury_stage_tools POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${FURY_D3DCOMPILER_47_DLL}"
					"${FURY_RUNTIME_OUTPUT_DIR}/d3dcompiler_47.dll"
				VERBATIM)
		endif()
	endif()
	if(FURY_GFXRECON_STAGE)
		add_custom_command(TARGET fury_stage_tools POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_directory
				"${FURY_GFXRECON_HOME}"
				"${FURY_RUNTIME_OUTPUT_DIR}/gfxrecon-gui"
			VERBATIM)
	endif()
	if(OS_WINDOWS AND FURY_WITH_DXC)
		foreach(_FURY_DXC_DLL dxcompiler.dll dxil.dll)
			add_custom_command(TARGET fury_stage_tools POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E copy_if_different
					"${FURY_DXC_DIR}/bin/x64/${_FURY_DXC_DLL}"
					"${FURY_RUNTIME_OUTPUT_DIR}/${_FURY_DXC_DLL}"
				VERBATIM)
		endforeach()
	endif()
endif()

# Helper: configure a fury* target with the standard post-build steps
# (output into examples/, copy FBX2glTF, regenerate docs/LUA_API.md).
# Avoids repeating the output / FBX2glTF copy stanza for each variant.
function(fury_add_target NAME)
	add_executable(${NAME} ${ARGN} ${FURY_LAUNCHER_SRC})
	target_link_libraries(${NAME} PRIVATE ${FURY_PLATFORM_LIBS})
	# Build-config marker for gating debug-only code (pipeline traces,
	# verification probes): FURY_BUILD_DEBUG / FURY_BUILD_PROFILE /
	# FURY_BUILD_RELEASE — exactly one per config.
	target_compile_definitions(${NAME} PRIVATE
		$<$<CONFIG:Debug>:FURY_BUILD_DEBUG>
		$<$<CONFIG:RelWithDebInfo>:FURY_BUILD_PROFILE>
		$<$<CONFIG:Release>:FURY_BUILD_RELEASE>)
	# Shipping strip + debug-overlay gate (see the options above).
	target_compile_definitions(${NAME} PRIVATE
		$<$<BOOL:${FURY_SHIPPING}>:FURY_BUILD_SHIPPING>
		WITH_DBG_OVERLAY=$<BOOL:${FURY_WITH_DBG_OVERLAY}>
		FURY_RHI_VULKAN=$<BOOL:${FURY_RHI_VULKAN}>
		FURY_RHI_METAL=$<BOOL:${FURY_RHI_METAL}>
		FURY_RHI_WEBGPU=$<BOOL:${FURY_RHI_WEBGPU}>
		FURY_RHI_WEBGPU=$<BOOL:${FURY_RHI_WEBGPU}>
		FURY_RHI_D3D12=$<BOOL:${FURY_RHI_D3D12}>
		FURY_WITH_TINT=$<BOOL:${FURY_WITH_TINT}>
		FURY_WITH_SLANG=$<BOOL:${FURY_WITH_SLANG}>
		FURY_WINDOW_BACKEND_SDL=$<BOOL:${FURY_WINDOW_BACKEND_SDL}>)
	if(FURY_WITH_TRACY AND FURY_WITH_TRACY_GPU)
		target_compile_definitions(${NAME} PRIVATE FURY_TRACY_GPU)
	endif()
	set_target_properties(${NAME} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${FURY_RUNTIME_OUTPUT_DIR}"
		# Keep every configuration in the selected output directory.
		RUNTIME_OUTPUT_DIRECTORY_DEBUG          "${FURY_RUNTIME_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELEASE        "${FURY_RUNTIME_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_RUNTIME_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${FURY_RUNTIME_OUTPUT_DIR}")
	if(FURY_WITH_SLANG)
		if(OS_MACOSX)
			set_property(TARGET ${NAME} APPEND PROPERTY BUILD_RPATH "@executable_path/slang/lib")
			set_property(TARGET ${NAME} APPEND PROPERTY INSTALL_RPATH "@executable_path/slang/lib")
		elseif(NOT OS_WINDOWS)
			set_property(TARGET ${NAME} APPEND PROPERTY BUILD_RPATH "$ORIGIN/slang/lib")
			set_property(TARGET ${NAME} APPEND PROPERTY INSTALL_RPATH "$ORIGIN/slang/lib")
		endif()
	endif()
	if(OS_MACOSX AND FURY_RHI_VULKAN)
		set_property(TARGET ${NAME} APPEND PROPERTY BUILD_RPATH "@executable_path")
		set_property(TARGET ${NAME} APPEND PROPERTY INSTALL_RPATH "@executable_path")
	endif()
	if(OS_MACOSX AND FURY_RHI_WEBGPU)
		set_property(TARGET ${NAME} APPEND PROPERTY BUILD_RPATH "@executable_path")
		set_property(TARGET ${NAME} APPEND PROPERTY INSTALL_RPATH "@executable_path")
	endif()
	# Windows-only V2 DPI awareness manifest (see platform-window-dpi
	# spec). The manifest linker flag is defined at the top of the
	# static-binary section (gated by if(OS_WINDOWS)). We also disable
	# the default GenerateManifest via VS_GLOBAL_GenerateManifest
	# because the MSVC linker would otherwise generate a stock manifest
	# with no <dpiAwareness> and win over our /MANIFESTINPUT.
	# <dpiAwareness> element and win over our /MANIFESTINPUT. See
	# platform-window-dpi spec.
	if(OS_WINDOWS)
		set_property(TARGET ${NAME} APPEND_STRING PROPERTY
			LINK_FLAGS " ${_FURY_MANIFEST_FLAG}")
		set_target_properties(${NAME} PROPERTIES
			VS_GLOBAL_GenerateManifest "false")
		target_sources(${NAME} PRIVATE "${PROJECT_SOURCE_DIR}/../tools/branding/fury3d.ico")
		file(TO_CMAKE_PATH "${PROJECT_SOURCE_DIR}/../tools/branding/fury3d.ico" _FURY_ICON_ICO)
		set(_FURY_ICON_RC "${PROJECT_BINARY_DIR}/Fury/fury3d_brand.rc")
		file(WRITE "${_FURY_ICON_RC}" "1 ICON \"${_FURY_ICON_ICO}\"\n")
		target_sources(${NAME} PRIVATE "${_FURY_ICON_RC}")
	endif()
	if(EXISTS "${FBX2GLTF_SRC_BINARY}")
		add_custom_command(TARGET ${NAME} POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				"${FBX2GLTF_SRC_BINARY}"
				"$<TARGET_FILE_DIR:${NAME}>/${FBX2GLTF_BINARY}"
			COMMENT "Copying FBX2glTF binary next to ${NAME}"
			VERBATIM)
		if(NOT OS_WINDOWS)
			add_custom_command(TARGET ${NAME} POST_BUILD
				COMMAND chmod +x "$<TARGET_FILE_DIR:${NAME}>/${FBX2GLTF_BINARY}"
				VERBATIM)
		endif()
	endif()
	# Kraut tree tools: the ExternalProject builds them on its own
	# schedule; the POST_BUILD copy picks whatever is newest under the
	# submodule's Output/Bin at link time (warns, not errors, when the
	# tools haven't been built yet -- `make kraut_tools` builds them).
	if(FURY_WITH_KRAUT)
		add_dependencies(${NAME} kraut_tools)
		add_custom_command(TARGET ${NAME} POST_BUILD
			COMMAND ${CMAKE_COMMAND}
				-DKRAUT_OUTPUT_DIR=${PROJECT_SOURCE_DIR}/ThirdParty/Kraut/Output/Bin
				-DDEST_DIR=$<TARGET_FILE_DIR:${NAME}>
				-DWITH_PREVIEW=${FURY_WITH_KRAUT_PREVIEW}
				-P "${PROJECT_SOURCE_DIR}/../tools/cmake/CopyKrautTools.cmake"
			COMMENT "Copying KrautCLI/KrautPreview next to ${NAME}"
			VERBATIM)
	endif()
	# The vendored ktx and slang payloads are staged into the shared runtime
	# output dir by the fury_stage_tools target, which every engine binary
	# depends on. Staging them per-target would run several concurrent
	# copies into the same directory and the parallel build would fail.
	if(TARGET fury_stage_tools)
		add_dependencies(${NAME} fury_stage_tools)
	endif()
	# Regenerate docs/LUA_API.md from LuaBindings.cpp. Off by default;
	# pass -DFURY_DOCGEN=ON to enable. When on, the post-build step
	# invokes engine/Tools/lua_api_docgen.py (deterministic, byte-identical
	# output for unchanged input) and rewrites docs/LUA_API.md. The step
	# is skipped with a status message when no Python interpreter is on
	# PATH, so the build still succeeds.
	if(FURY_DOCGEN)
		if(NAME STREQUAL "fury")
			add_custom_command(TARGET ${NAME} POST_BUILD
				COMMAND $<TARGET_FILE:${NAME}> --console-doc "${PROJECT_SOURCE_DIR}/../docs/CONSOLE_API.md"
				COMMENT "Regenerating docs/CONSOLE_API.md from the console registry"
				VERBATIM)
		endif()
		if(NOT COMMAND find_package OR 1)
			find_package(Python3 COMPONENTS Interpreter QUIET)
		endif()
		if(Python3_Interpreter_FOUND)
			set(_FURY_DOCGEN_PYTHON "${Python3_EXECUTABLE}")
		else()
			find_program(_FURY_DOCGEN_PYTHON
				NAMES python3 python py
				PATHS ENV PATH
				DOC "Python interpreter used by the docs/LUA_API.md docgen"
				NO_DEFAULT_PATH)
		endif()
		if(_FURY_DOCGEN_PYTHON)
			add_custom_command(TARGET ${NAME} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E env
					"${_FURY_DOCGEN_PYTHON}" "${PROJECT_SOURCE_DIR}/Tools/lua_api_docgen.py"
						--src "${PROJECT_SOURCE_DIR}/Fury/LuaBindings.cpp"
						--out "${PROJECT_SOURCE_DIR}/../docs/LUA_API.md"
				COMMENT "Regenerating docs/LUA_API.md from LuaBindings.cpp"
				VERBATIM)
		else()
			add_custom_command(TARGET ${NAME} POST_BUILD
				COMMAND ${CMAKE_COMMAND} -E echo
					"docs/LUA_API.md not regenerated: no python3 interpreter on PATH"
				COMMENT "Skipping docs/LUA_API.md regeneration (no python3 on PATH)"
				VERBATIM)
		endif()
	endif()
endfunction()

# Output the fury / furye binaries directly into examples/ so launching is
# just `cd examples && ./fury` (or `./furye`). Resource/ lives at
# examples/Resource/, alongside Editor.lua and the host-platform FBX2glTF
# binary copied below; nothing has to be moved into a sub-bin/ directory at
# run time.

if(BUILD_SHARED_LIBS)
	# Embedder path: produce a shared libfury (no main). The embedder picks
	# the feature set via WITH_EDITOR_API; the static-binary path below
	# always builds both fury and furye.
	if(WITH_EDITOR_API)
		add_library(furye SHARED ${FURY_CORE_SRC} ${FURY_EDITOR_SRC} ${IMGUI_SRC} ${LZ4_SRC} ${TINYGLTF_SRC})
		target_compile_definitions(furye PRIVATE WITH_EDITOR=1
			$<$<BOOL:${FURY_SHIPPING}>:FURY_BUILD_SHIPPING>
			WITH_DBG_OVERLAY=$<BOOL:${FURY_WITH_DBG_OVERLAY}>
			FURY_RHI_VULKAN=$<BOOL:${FURY_RHI_VULKAN}>
			FURY_RHI_METAL=$<BOOL:${FURY_RHI_METAL}>
		FURY_RHI_WEBGPU=$<BOOL:${FURY_RHI_WEBGPU}>
		FURY_RHI_D3D12=$<BOOL:${FURY_RHI_D3D12}>
			FURY_WITH_TINT=$<BOOL:${FURY_WITH_TINT}>
		FURY_WITH_SLANG=$<BOOL:${FURY_WITH_SLANG}>
		FURY_WINDOW_BACKEND_SDL=$<BOOL:${FURY_WINDOW_BACKEND_SDL}>)
		target_link_libraries(furye PUBLIC ${FURY_PLATFORM_LIBS} nfd::nfd)
		if(FURY_WITH_TRACY AND FURY_WITH_TRACY_GPU)
			target_compile_definitions(furye PRIVATE FURY_TRACY_GPU)
		endif()
		set_target_properties(furye PROPERTIES
			BUILD_WITH_INSTALL_RPATH 1 INSTALL_NAME_DIR "@executable_path")
		install(TARGETS furye DESTINATION lib)
	else()
		add_library(fury SHARED ${FURY_CORE_SRC} ${IMGUI_SRC} ${LZ4_SRC} ${TINYGLTF_SRC})
		target_compile_definitions(fury PRIVATE WITH_EDITOR=0
			$<$<BOOL:${FURY_SHIPPING}>:FURY_BUILD_SHIPPING>
			WITH_DBG_OVERLAY=$<BOOL:${FURY_WITH_DBG_OVERLAY}>
			FURY_RHI_VULKAN=$<BOOL:${FURY_RHI_VULKAN}>
			FURY_RHI_METAL=$<BOOL:${FURY_RHI_METAL}>
		FURY_RHI_WEBGPU=$<BOOL:${FURY_RHI_WEBGPU}>
		FURY_RHI_D3D12=$<BOOL:${FURY_RHI_D3D12}>
			FURY_WITH_TINT=$<BOOL:${FURY_WITH_TINT}>
		FURY_WITH_SLANG=$<BOOL:${FURY_WITH_SLANG}>
		FURY_WINDOW_BACKEND_SDL=$<BOOL:${FURY_WINDOW_BACKEND_SDL}>)
		target_link_libraries(fury PUBLIC ${FURY_PLATFORM_LIBS})
		if(FURY_WITH_TRACY AND FURY_WITH_TRACY_GPU)
			target_compile_definitions(fury PRIVATE FURY_TRACY_GPU)
		endif()
		set_target_properties(fury PROPERTIES
			BUILD_WITH_INSTALL_RPATH 1 INSTALL_NAME_DIR "@executable_path")
		install(TARGETS fury DESTINATION lib)
	endif()
else()
	fury_add_target(fury ${FURY_COMMON_SRC})
	target_compile_definitions(fury PRIVATE WITH_EDITOR=0)
	install(TARGETS fury DESTINATION bin)

	fury_add_target(furye ${FURY_COMMON_SRC} ${FURY_EDITOR_SRC})
	target_compile_definitions(furye PRIVATE WITH_EDITOR=1)
	target_link_libraries(furye PRIVATE nfd::nfd)
	install(TARGETS furye DESTINATION bin)

	# Headless editor-side CLI: editor sources + bindings, but main() routes
	# everything through Cli::Run (cook/package/exec-script; no Lua launcher).
	fury_add_target(furye-cli ${FURY_COMMON_SRC} ${FURY_EDITOR_SRC})
	target_compile_definitions(furye-cli PRIVATE WITH_EDITOR=1 FURY_HEADLESS_CLI=1)
	target_link_libraries(furye-cli PRIVATE nfd::nfd)
	if(FURY_WITH_TINT)
		target_link_libraries(furye-cli PRIVATE libtint dawn_internal_config)
	endif()
	install(TARGETS furye-cli DESTINATION bin)

	# Editor UI test host: furye + the pinned Dear ImGui Test Engine
	# (ThirdParty/imgui_test_engine submodule, upstream v1.92.8). Only this
	# target defines FURY_UI_TEST_HOST / IMGUI_ENABLE_TEST_ENGINE, so the
	# production fury / furye / furye-cli targets compile zero test-engine
	# code. ImGui sources are compiled per-target, so scoping the defines to
	# this target keeps ImGui and the test engine consistent by construction.
	set(FURY_UI_TEST_ENGINE_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/imgui_test_engine/imgui_test_engine")
	file(GLOB FURY_UI_TEST_ENGINE_SRC ${FURY_UI_TEST_ENGINE_DIR}/*.cpp)
	fury_add_target(furye-ui-tests ${FURY_COMMON_SRC} ${FURY_EDITOR_SRC}
		${FURY_UI_TEST_ENGINE_SRC}
		${PROJECT_SOURCE_DIR}/Fury/Editor/UiTestHost.cpp)
	target_compile_definitions(furye-ui-tests PRIVATE WITH_EDITOR=1
		FURY_UI_TEST_HOST=1
		IMGUI_ENABLE_TEST_ENGINE
		IMGUI_TEST_ENGINE_ENABLE_CAPTURE=1
		IMGUI_DISABLE_STB_IMAGE_WRITE_IMPLEMENTATION
		IMGUI_TEST_ENGINE_ENABLE_COROUTINE_STDTHREAD_IMPL=1)
	target_include_directories(furye-ui-tests SYSTEM PRIVATE
		${FURY_UI_TEST_ENGINE_DIR})
	target_link_libraries(furye-ui-tests PRIVATE nfd::nfd Threads::Threads)
	install(TARGETS furye-ui-tests DESTINATION bin)
endif()

# Header-inline Jolt math requires matching precise FP code in its consumers.
if(MSVC)
	target_compile_options(Jolt PRIVATE /fp:precise)
	foreach(FURY_TARGET fury furye furye-cli furye-ui-tests)
		if(TARGET ${FURY_TARGET})
			target_compile_options(${FURY_TARGET} PRIVATE /fp:precise)
		endif()
	endforeach()
endif()

if(BUILD_TESTING)
	add_executable(platform_window_tests
		${PROJECT_SOURCE_DIR}/../tests/native/PlatformWindowTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformTypes.cpp
		${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformWindow.cpp
		${PROJECT_SOURCE_DIR}/Fury/Platform/NullPlatformWindow.cpp
		${PROJECT_SOURCE_DIR}/Fury/InputUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/JoyInputUtil.cpp)
	target_include_directories(platform_window_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(platform_window_tests PRIVATE Threads::Threads)
	if(OS_MACOSX)
		target_sources(platform_window_tests PRIVATE ${PROJECT_SOURCE_DIR}/Fury/Engine_dpi_mac.mm)
		target_link_libraries(platform_window_tests PRIVATE "-framework AppKit")
	endif()
	if(MSVC)
		target_compile_definitions(platform_window_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME platform_window COMMAND platform_window_tests)

	if(FURY_WINDOW_BACKEND_SDL)
		add_executable(sdl_event_translation_tests
			${PROJECT_SOURCE_DIR}/../tests/native/SDLEventTranslationTests.cpp
			${PROJECT_SOURCE_DIR}/Fury/Platform/SDLEventTranslation.cpp
			${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformTypes.cpp)
		target_include_directories(sdl_event_translation_tests PRIVATE ${PROJECT_SOURCE_DIR})
		target_link_libraries(sdl_event_translation_tests PRIVATE SDL2::SDL2-static Threads::Threads)
		if(MSVC)
			target_compile_definitions(sdl_event_translation_tests PRIVATE FURY_API_EXPORT)
		endif()
		add_test(NAME sdl_event_translation COMMAND sdl_event_translation_tests)
		add_test(NAME sdl_input_smoke COMMAND fury sdl-input-smoke)
		set_tests_properties(sdl_input_smoke PROPERTIES TIMEOUT 30)
	endif()

	add_executable(console_manager_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ConsoleManagerTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ConsoleManager.cpp)
	target_include_directories(console_manager_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(console_manager_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME console_manager COMMAND console_manager_tests)

	add_executable(config_layers_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ConfigLayersTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ConfigLayers.cpp
		${PROJECT_SOURCE_DIR}/Fury/ConsoleManager.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
		${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
		${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(config_layers_tests PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include)
	target_link_libraries(config_layers_tests PRIVATE Threads::Threads)
	if(FURY_WITH_TRACY)
		target_link_libraries(config_layers_tests PRIVATE tracy)
	endif()
	if(MSVC)
		target_compile_definitions(config_layers_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME config_layers COMMAND config_layers_tests)

	add_executable(thread_util_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ThreadUtilTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp)
	target_include_directories(thread_util_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(thread_util_tests PRIVATE Threads::Threads)
	if(MSVC)
		target_compile_definitions(thread_util_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME thread_util COMMAND thread_util_tests)

	add_executable(log_fanout_tests
		${PROJECT_SOURCE_DIR}/../tests/native/LogFanoutTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/Editor/EditorLog.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp)
	target_include_directories(log_fanout_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(log_fanout_tests PRIVATE Threads::Threads)
	if(MSVC)
		target_compile_definitions(log_fanout_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME log_fanout COMMAND log_fanout_tests)

	add_executable(runtime_diagnostics_tests
		${PROJECT_SOURCE_DIR}/../tests/native/RuntimeDiagnosticsTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/RenderMetrics.cpp
		${PROJECT_SOURCE_DIR}/Fury/RuntimeDiagnosticsFormat.cpp
		${PROJECT_SOURCE_DIR}/Fury/ConsoleManager.cpp)
	target_include_directories(runtime_diagnostics_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(runtime_diagnostics_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME runtime_diagnostics COMMAND runtime_diagnostics_tests)

	add_executable(gpu_capture_client_tests
		${PROJECT_SOURCE_DIR}/../tests/native/GpuCaptureClientTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/GpuCaptureClient.cpp)
	target_include_directories(gpu_capture_client_tests PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include)
	if(MSVC)
		target_compile_definitions(gpu_capture_client_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME gpu_capture_client COMMAND gpu_capture_client_tests)

	add_executable(vegetation_math_tests ${PROJECT_SOURCE_DIR}/../tests/native/VegetationMathTests.cpp)
	target_include_directories(vegetation_math_tests PRIVATE ${PROJECT_SOURCE_DIR})
	add_test(NAME vegetation_math COMMAND vegetation_math_tests)

	add_executable(probe_volume_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ProbeVolumeTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ProbeBVH.cpp
		${PROJECT_SOURCE_DIR}/Fury/ProbePlacement.cpp
		${PROJECT_SOURCE_DIR}/Fury/ProbeTracer.cpp
		${PROJECT_SOURCE_DIR}/Fury/ProbeVolumeCodec.cpp
		${PROJECT_SOURCE_DIR}/Fury/Color.cpp
		${PROJECT_SOURCE_DIR}/Fury/SH9.cpp
		${PROJECT_SOURCE_DIR}/Fury/HashUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/Vector4.cpp
		${SHA1_SRC})
	target_include_directories(probe_volume_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(probe_volume_tests PRIVATE FURY_STATIC)
	endif()
	add_test(NAME probe_volume COMMAND probe_volume_tests)

	add_executable(asset_loader_tests
		${PROJECT_SOURCE_DIR}/../tests/native/AssetLoaderTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
		${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
		${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(asset_loader_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(asset_loader_tests PRIVATE Threads::Threads)
	if(FURY_WITH_TRACY)
		target_link_libraries(asset_loader_tests PRIVATE tracy)
	endif()
	if(MSVC)
		target_compile_definitions(asset_loader_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME asset_loader COMMAND asset_loader_tests)

	add_executable(asset_backend_tests
		${PROJECT_SOURCE_DIR}/../tests/native/AssetBackendTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
		${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
		${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(asset_backend_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(asset_backend_tests PRIVATE Threads::Threads)
	if(FURY_WITH_TRACY)
		target_link_libraries(asset_backend_tests PRIVATE tracy)
	endif()
	if(MSVC)
		target_compile_definitions(asset_backend_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME asset_backend COMMAND asset_backend_tests)

	add_executable(asset_streaming_config_tests
		${PROJECT_SOURCE_DIR}/../tests/native/AssetStreamingConfigTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetStreamingConfig.cpp)
	target_include_directories(asset_streaming_config_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(asset_streaming_config_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME asset_streaming_config COMMAND asset_streaming_config_tests)

	add_executable(asset_streaming_manager_tests
		${PROJECT_SOURCE_DIR}/../tests/native/AssetStreamingManagerTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetStreamingManager.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetStreamingConfig.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
		${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
		${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(asset_streaming_manager_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(asset_streaming_manager_tests PRIVATE Threads::Threads)
	if(FURY_WITH_TRACY)
		target_link_libraries(asset_streaming_manager_tests PRIVATE tracy)
	endif()
	if(MSVC)
		target_compile_definitions(asset_streaming_manager_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME asset_streaming_manager COMMAND asset_streaming_manager_tests)

	add_executable(streamed_rhi_resource_tests
		${PROJECT_SOURCE_DIR}/../tests/native/StreamedRHIResourceTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/StreamedRHIResources.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetStreamingManager.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetStreamingConfig.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
		${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
		${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
		${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
		${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(streamed_rhi_resource_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(streamed_rhi_resource_tests PRIVATE Threads::Threads)
	if(FURY_WITH_TRACY)
		target_link_libraries(streamed_rhi_resource_tests PRIVATE tracy)
	endif()
	if(MSVC)
		target_compile_definitions(streamed_rhi_resource_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME streamed_rhi_resources COMMAND streamed_rhi_resource_tests)

	add_executable(texture_payload_tests
		${PROJECT_SOURCE_DIR}/../tests/native/TexturePayloadTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
		${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
		${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp)
	target_include_directories(texture_payload_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(texture_payload_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME texture_payload COMMAND texture_payload_tests)

	add_executable(mesh_stream_payload_tests
		${PROJECT_SOURCE_DIR}/../tests/native/MeshStreamPayloadTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
		${LZ4_SRC} ${SHA1_SRC})
	target_include_directories(mesh_stream_payload_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(mesh_stream_payload_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME mesh_stream_payload COMMAND mesh_stream_payload_tests)

	add_executable(cluster_lod_asset_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ClusterLodAssetTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp)
	target_include_directories(cluster_lod_asset_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(cluster_lod_asset_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME cluster_lod_asset COMMAND cluster_lod_asset_tests)

	add_executable(cluster_lod_builder_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ClusterLodBuilderTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodBuilder.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodSelection.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodValidation.cpp)
	target_include_directories(cluster_lod_builder_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(cluster_lod_builder_tests PRIVATE meshoptimizer)
	if(MSVC)
		target_compile_definitions(cluster_lod_builder_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME cluster_lod_builder COMMAND cluster_lod_builder_tests)

	add_executable(cluster_lod_fixture_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ClusterLodFixturesTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodBuilder.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodSelection.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodValidation.cpp)
	target_include_directories(cluster_lod_fixture_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(cluster_lod_fixture_tests PRIVATE meshoptimizer)
	if(MSVC)
		target_compile_definitions(cluster_lod_fixture_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME cluster_lod_fixtures COMMAND cluster_lod_fixture_tests)

	add_executable(cluster_lod_selection_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ClusterLodSelectionTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodSelection.cpp)
	target_include_directories(cluster_lod_selection_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(cluster_lod_selection_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME cluster_lod_selection COMMAND cluster_lod_selection_tests)

	add_executable(cluster_lod_serialization_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ClusterLodSerializationTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodAsset.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodBuilder.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodSelection.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodSerialization.cpp
		${PROJECT_SOURCE_DIR}/Fury/ClusterLodValidation.cpp)
	target_include_directories(cluster_lod_serialization_tests PRIVATE ${PROJECT_SOURCE_DIR})
	target_link_libraries(cluster_lod_serialization_tests PRIVATE meshoptimizer)
	if(MSVC)
		target_compile_definitions(cluster_lod_serialization_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME cluster_lod_serialization COMMAND cluster_lod_serialization_tests)

	add_executable(rhi_indirect_tests
		${PROJECT_SOURCE_DIR}/../tests/native/RHIIndirectTests.cpp)
	target_include_directories(rhi_indirect_tests PRIVATE ${PROJECT_SOURCE_DIR})
	add_test(NAME rhi_indirect_api COMMAND rhi_indirect_tests)
	add_executable(rhi_visibility_tests
		${PROJECT_SOURCE_DIR}/../tests/native/RHIVisibilityTests.cpp)
	target_include_directories(rhi_visibility_tests PRIVATE ${PROJECT_SOURCE_DIR})
	add_test(NAME rhi_visibility_api COMMAND rhi_visibility_tests)
	add_executable(visibility_raster_tests
		${PROJECT_SOURCE_DIR}/../tests/native/VisibilityRasterTests.cpp)
	target_include_directories(visibility_raster_tests PRIVATE ${PROJECT_SOURCE_DIR})
	add_test(NAME visibility_raster_api COMMAND visibility_raster_tests)
	add_executable(shadow_atlas_planner_tests
		${PROJECT_SOURCE_DIR}/../tests/native/ShadowAtlasPlannerTests.cpp
		${PROJECT_SOURCE_DIR}/Fury/ShadowAtlasPlanner.cpp)
	target_include_directories(shadow_atlas_planner_tests PRIVATE ${PROJECT_SOURCE_DIR})
	if(MSVC)
		target_compile_definitions(shadow_atlas_planner_tests PRIVATE FURY_API_EXPORT)
	endif()
	add_test(NAME shadow_atlas_planner COMMAND shadow_atlas_planner_tests)
	add_test(NAME opengl_sh9_smoke COMMAND fury sh9-smoke opengl)
	set_tests_properties(opengl_sh9_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	add_test(NAME vulkan_sh9_smoke COMMAND fury sh9-smoke vulkan)
	set_tests_properties(vulkan_sh9_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	if(OS_MACOSX AND FURY_RHI_METAL)
		add_test(NAME metal_sh9_smoke COMMAND fury sh9-smoke metal)
		set_tests_properties(metal_sh9_smoke PROPERTIES
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	endif()
	add_test(NAME opengl_probe_volume_smoke COMMAND fury probe-volume-smoke opengl)
	set_tests_properties(opengl_probe_volume_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	add_test(NAME opengl_shadow_tile_smoke COMMAND fury shadow-tile-smoke opengl)
	set_tests_properties(opengl_shadow_tile_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	add_test(NAME vulkan_shadow_tile_smoke COMMAND fury shadow-tile-smoke vulkan)
	set_tests_properties(vulkan_shadow_tile_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	if(OS_MACOSX AND FURY_RHI_METAL)
		add_test(NAME metal_shadow_tile_smoke COMMAND fury shadow-tile-smoke metal)
		set_tests_properties(metal_shadow_tile_smoke PROPERTIES
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	endif()
	if(FURY_RHI_WEBGPU)
		add_test(NAME webgpu_shadow_tile_smoke COMMAND fury shadow-tile-smoke webgpu)
		set_tests_properties(webgpu_shadow_tile_smoke PROPERTIES
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	endif()
	add_test(NAME vulkan_probe_volume_smoke COMMAND fury probe-volume-smoke vulkan)
	set_tests_properties(vulkan_probe_volume_smoke PROPERTIES
		WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
	add_test(NAME vulkan_visibility_smoke COMMAND fury vulkan-visibility-smoke)
	set_tests_properties(vulkan_visibility_smoke PROPERTIES SKIP_RETURN_CODE 77)
	add_test(NAME vulkan_indirect_smoke COMMAND fury vulkan-indirect-smoke)
	set_tests_properties(vulkan_indirect_smoke PROPERTIES SKIP_RETURN_CODE 77)
	add_test(NAME vulkan_indirect_split_smoke COMMAND fury vulkan-indirect-smoke)
	set_tests_properties(vulkan_indirect_split_smoke PROPERTIES SKIP_RETURN_CODE 77
		ENVIRONMENT "FURY_INDIRECT_SMOKE_CAPACITY=16385")
	if(OS_WINDOWS AND FURY_RHI_D3D12)
		add_test(NAME d3d12_indirect_smoke COMMAND fury d3d12-indirect-smoke)
		set_tests_properties(d3d12_indirect_smoke PROPERTIES SKIP_RETURN_CODE 77
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
		add_test(NAME d3d12_indirect_split_smoke COMMAND fury d3d12-indirect-smoke)
		set_tests_properties(d3d12_indirect_split_smoke PROPERTIES SKIP_RETURN_CODE 77
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples
			ENVIRONMENT "FURY_INDIRECT_SMOKE_CAPACITY=16385")
	endif()
	if(OS_MACOSX AND FURY_RHI_METAL)
		add_test(NAME metal_probe_volume_smoke COMMAND fury probe-volume-smoke metal)
		set_tests_properties(metal_probe_volume_smoke PROPERTIES
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples)
		add_test(NAME metal_visibility_smoke COMMAND fury metal-visibility-smoke)
		set_tests_properties(metal_visibility_smoke PROPERTIES SKIP_RETURN_CODE 77)
		add_test(NAME metal_indirect_smoke COMMAND fury metal-indirect-smoke)
		set_tests_properties(metal_indirect_smoke PROPERTIES SKIP_RETURN_CODE 77)
		add_test(NAME metal_indirect_split_smoke COMMAND fury metal-indirect-smoke)
		set_tests_properties(metal_indirect_split_smoke PROPERTIES SKIP_RETURN_CODE 77
			ENVIRONMENT "FURY_INDIRECT_SMOKE_CAPACITY=16385")
	endif()

	if(OS_WINDOWS AND FURY_WITH_DXC)
		add_executable(dxc_host_probe
			${PROJECT_SOURCE_DIR}/../tests/native/DxcHostProbe.cpp)
		target_include_directories(dxc_host_probe SYSTEM PRIVATE
			"${FURY_DXC_DIR}/inc")
		target_link_libraries(dxc_host_probe PRIVATE
			"${FURY_DXC_DIR}/lib/x64/dxcompiler.lib" ole32)
		set_target_properties(dxc_host_probe PROPERTIES
			RUNTIME_OUTPUT_DIRECTORY "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_DEBUG "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_RELEASE "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${FURY_RUNTIME_OUTPUT_DIR}")
		if(TARGET fury_stage_tools)
			add_dependencies(dxc_host_probe fury_stage_tools)
		endif()
		add_test(NAME dxc_host_probe COMMAND dxc_host_probe)
	endif()

	if(OS_WINDOWS AND FURY_WITH_DXC)
		add_executable(shader_cache_d3d12_tests
			${PROJECT_SOURCE_DIR}/../tests/native/ShaderCacheD3D12Tests.cpp
			${PROJECT_SOURCE_DIR}/../tests/native/FileUtilLoadStringShim.cpp
			${PROJECT_SOURCE_DIR}/Fury/ShaderCache.cpp
			${PROJECT_SOURCE_DIR}/Fury/DdcStore.cpp
			${PROJECT_SOURCE_DIR}/Fury/HashUtil.cpp
			${PROJECT_SOURCE_DIR}/Fury/WgslCompiler.cpp
			${PROJECT_SOURCE_DIR}/Fury/AssetBackend.cpp
			${PROJECT_SOURCE_DIR}/Fury/AssetLoader.cpp
			${PROJECT_SOURCE_DIR}/Fury/FileUtilPath.cpp
			${PROJECT_SOURCE_DIR}/Fury/PakFile.cpp
			${PROJECT_SOURCE_DIR}/Fury/MeshStreamPayload.cpp
			${PROJECT_SOURCE_DIR}/Fury/TexturePayload.cpp
			${PROJECT_SOURCE_DIR}/Fury/Ktx2Loader.cpp
			${PROJECT_SOURCE_DIR}/Fury/EnumUtil.cpp
			${PROJECT_SOURCE_DIR}/Fury/ThreadUtil.cpp
			${LZ4_SRC} ${SHA1_SRC})
		target_include_directories(shader_cache_d3d12_tests PRIVATE
			${PROJECT_SOURCE_DIR}
			${PROJECT_SOURCE_DIR}/ThirdParty
			${PROJECT_SOURCE_DIR}/ThirdParty/STB
			${PROJECT_SOURCE_DIR}/ThirdParty/LZ4
			${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include)
		target_compile_features(shader_cache_d3d12_tests PRIVATE cxx_std_20)
		target_compile_definitions(shader_cache_d3d12_tests PRIVATE FURY_STATIC)
		target_link_libraries(shader_cache_d3d12_tests PRIVATE Threads::Threads)
		add_test(NAME shader_cache_d3d12_tests COMMAND shader_cache_d3d12_tests)

		add_executable(d3d12_dxc_tests
			${PROJECT_SOURCE_DIR}/../tests/native/D3D12DxcTests.cpp
			${PROJECT_SOURCE_DIR}/Fury/RHI/D3D12/D3D12Dxc.cpp)
		target_include_directories(d3d12_dxc_tests PRIVATE ${PROJECT_SOURCE_DIR})
		target_link_libraries(d3d12_dxc_tests PRIVATE
			"${FURY_DXC_DIR}/lib/x64/dxcompiler.lib" ole32 d3d12 dxgi dxguid)
		set_target_properties(d3d12_dxc_tests PROPERTIES
			RUNTIME_OUTPUT_DIRECTORY "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_DEBUG "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_RELEASE "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_RUNTIME_OUTPUT_DIR}"
			RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${FURY_RUNTIME_OUTPUT_DIR}")
		if(TARGET fury_stage_tools)
			add_dependencies(d3d12_dxc_tests fury_stage_tools)
		endif()
		add_test(NAME d3d12_dxc_tests COMMAND d3d12_dxc_tests)

		include("${PROJECT_SOURCE_DIR}/../tests/native/d3d12_shader_reflection_tests.cmake")
	endif()

	if(OS_WINDOWS AND FURY_RHI_D3D12)
		# Use fury_add_target with full engine sources but without examples/main.cpp's main().
		set(_FURY_D3D12_CS_LAUNCHER ${FURY_LAUNCHER_SRC})
		set(FURY_LAUNCHER_SRC "")
		fury_add_target(d3d12_command_state_tests ${FURY_COMMON_SRC}
			${PROJECT_SOURCE_DIR}/../tests/native/D3D12CommandStateTests.cpp)
		set(FURY_LAUNCHER_SRC "${_FURY_D3D12_CS_LAUNCHER}")
		unset(_FURY_D3D12_CS_LAUNCHER)
		target_compile_definitions(d3d12_command_state_tests PRIVATE WITH_EDITOR=0
			FURY_D3D12_COMMAND_EXAMPLES="${PROJECT_SOURCE_DIR}/../examples")
		if(MSVC)
			target_compile_options(d3d12_command_state_tests PRIVATE /fp:precise)
		endif()
		target_link_libraries(d3d12_command_state_tests PRIVATE d3d12 dxgi dxguid)
		add_test(NAME d3d12_command_state_tests COMMAND d3d12_command_state_tests)
		set_tests_properties(d3d12_command_state_tests PROPERTIES
			WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/../examples
			TIMEOUT 300)
	endif()
endif()

# Tracy tools (tracy-profiler GUI + tracy-capture CLI) land next to fury/furye
# in examples/ when Tracy is on. Built via ExternalProject (Release) so tracy's
# C++20 + CPM-fetched deps stay isolated from our C++17 engine build. Tools are
# a standalone ALL target: a full build includes them, but building just the
# fury/furye targets skips them.
if(FURY_WITH_TRACY AND NOT BUILD_SHARED_LIBS)
	include(ExternalProject)
	set(_TRACY_TOOLS_DIR ${CMAKE_BINARY_DIR}/tracy-tools)
	if(OS_WINDOWS)
		set(_TRACY_TOOL_SUFFIX ".exe")
	endif()
	# Tracy's sources carry UTF-8 string literals but don't set /utf-8; without
	# it MSVC parses them in the system ANSI codepage (e.g. GBK) and breaks.
	if(MSVC)
		set(_TRACY_TOOL_UTF8 "-DCMAKE_CXX_FLAGS=/utf-8")
	endif()
	# Multi-config generators put Release outputs in a Release/ subdir.
	if(CMAKE_CONFIGURATION_TYPES)
		set(_TRACY_TOOL_SUBDIR "Release/")
	endif()
	ExternalProject_Add(tracy_capture_ext
		PREFIX ${_TRACY_TOOLS_DIR}/capture
		SOURCE_DIR ${PROJECT_SOURCE_DIR}/ThirdParty/tracy/capture
		CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release ${_TRACY_TOOL_UTF8}
		BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release
		INSTALL_COMMAND "")
	ExternalProject_Add(tracy_profiler_ext
		PREFIX ${_TRACY_TOOLS_DIR}/profiler
		SOURCE_DIR ${PROJECT_SOURCE_DIR}/ThirdParty/tracy/profiler
		CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release ${_TRACY_TOOL_UTF8}
		BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release
		INSTALL_COMMAND "")
	add_custom_target(tracy_tools ALL
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			${_TRACY_TOOLS_DIR}/capture/src/tracy_capture_ext-build/${_TRACY_TOOL_SUBDIR}tracy-capture${_TRACY_TOOL_SUFFIX}
			${PROJECT_SOURCE_DIR}/../examples/tracy-capture${_TRACY_TOOL_SUFFIX}
		COMMAND ${CMAKE_COMMAND} -E copy_if_different
			${_TRACY_TOOLS_DIR}/profiler/src/tracy_profiler_ext-build/${_TRACY_TOOL_SUBDIR}tracy-profiler${_TRACY_TOOL_SUFFIX}
			${PROJECT_SOURCE_DIR}/../examples/tracy-profiler${_TRACY_TOOL_SUFFIX}
		DEPENDS tracy_capture_ext tracy_profiler_ext
		COMMENT "Copying tracy-profiler / tracy-capture next to fury/furye"
		VERBATIM)
endif()
