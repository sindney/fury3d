set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FURY_WITH_TRACY "Enable Tracy profiler instrumentation" OFF)
option(FURY_WITH_TRACY_GPU "Enable Tracy GPU zones" OFF)
option(FURY_WITH_KRAUT "Build Kraut host tools" OFF)
option(FURY_WITH_KRAUT_PREVIEW "Build KrautPreview host tools" OFF)
option(FURY_WITH_GFXRECON "Stage gfxrecon host tools" OFF)
option(FURY_WITH_SLANG "Link the host Slang compiler" OFF)
option(FURY_WITH_TINT "Link the host Tint compiler" OFF)
option(FURY_RHI_VULKAN "Build the Vulkan RHI backend" OFF)
option(FURY_RHI_METAL "Build the Metal RHI backend" OFF)
option(FURY_WITH_DBG_OVERLAY "Compile visual debug overlays" OFF)
option(GUI_IMP "Build the ImGui editor interface" OFF)
option(FURY_DOCGEN "Regenerate host documentation" OFF)
option(FURY_WEB_TEXTURE_BC "Declare texture-compression-bc for a BC web package" OFF)
option(FURY_WEB_SAFE_HEAP "Enable Emscripten safe-heap and assertion diagnostics" OFF)
set(FURY_WEB_PAK "" CACHE FILEPATH "Host-produced pak preloaded at /game/game.pak")

foreach(_FURY_WEB_UNSUPPORTED FURY_WITH_TRACY FURY_WITH_TRACY_GPU FURY_WITH_KRAUT FURY_WITH_KRAUT_PREVIEW FURY_WITH_GFXRECON FURY_WITH_SLANG FURY_WITH_TINT FURY_RHI_VULKAN FURY_RHI_METAL GUI_IMP FURY_DOCGEN)
	if(${_FURY_WEB_UNSUPPORTED})
		message(FATAL_ERROR "${_FURY_WEB_UNSUPPORTED}=ON is unsupported by the Emscripten runtime target")
	endif()
endforeach()
option(BUILD_SHARED_LIBS "Build shared libraries" OFF)
if(BUILD_SHARED_LIBS)
	message(FATAL_ERROR "BUILD_SHARED_LIBS=ON is unsupported by the Emscripten runtime target")
endif()

add_compile_definitions(SDL_MAIN_HANDLED)
add_compile_options(-fexceptions)
add_link_options(-fexceptions)

foreach(_FURY_WEB_DEP
	ThirdParty/rapidjson/include/rapidjson/document.h
	ThirdParty/lua/lua.h
	ThirdParty/sol2/include/sol/sol.hpp
	ThirdParty/meshoptimizer/src/meshoptimizer.h
	ThirdParty/JoltPhysics/Jolt/Jolt.h
	ThirdParty/RmlUi/CMakeLists.txt)
	if(NOT EXISTS "${PROJECT_SOURCE_DIR}/${_FURY_WEB_DEP}")
		message(FATAL_ERROR "Missing web dependency: ${PROJECT_SOURCE_DIR}/${_FURY_WEB_DEP}")
	endif()
endforeach()

file(GLOB LUA_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/lua/*.c)
list(REMOVE_ITEM LUA_SRC
	${PROJECT_SOURCE_DIR}/ThirdParty/lua/lua.c
	${PROJECT_SOURCE_DIR}/ThirdParty/lua/onelua.c)
add_library(lua STATIC ${LUA_SRC})
target_include_directories(lua SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/ThirdParty/lua)
add_library(Lua::Lua INTERFACE IMPORTED)
set_target_properties(Lua::Lua PROPERTIES INTERFACE_LINK_LIBRARIES lua)

file(GLOB MESHO_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer/src/*.cpp)
add_library(meshoptimizer STATIC ${MESHO_SRC})
target_include_directories(meshoptimizer SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/ThirdParty/meshoptimizer/src)

set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12 OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE OFF CACHE BOOL "" FORCE)
set(USE_WASM_SIMD OFF CACHE BOOL "" FORCE)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/JoltPhysics/Build)

set(RMLUI_LUA_BINDINGS ON CACHE BOOL "" FORCE)
set(RMLUI_LUA_BINDINGS_LIBRARY lua CACHE STRING "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_TESTS OFF CACHE BOOL "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/ThirdParty/RmlUi/CMake/Modules/Emscripten)
add_subdirectory(${PROJECT_SOURCE_DIR}/ThirdParty/RmlUi)

include_directories(${PROJECT_SOURCE_DIR})
include_directories(SYSTEM
	${PROJECT_SOURCE_DIR}/ThirdParty
	${PROJECT_SOURCE_DIR}/ThirdParty/STB
	${PROJECT_SOURCE_DIR}/ThirdParty/LZ4
	${PROJECT_SOURCE_DIR}/ThirdParty/SHA1
	${PROJECT_SOURCE_DIR}/ThirdParty/rapidjson/include
	${PROJECT_SOURCE_DIR}/ThirdParty/sol2/include
	${PROJECT_SOURCE_DIR}/ThirdParty/ImGui)

file(GLOB LZ4_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/LZ4/*.c)
file(GLOB SHA1_SRC ${PROJECT_SOURCE_DIR}/ThirdParty/SHA1/*.c)
file(GLOB FURY_WEB_SRC CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Fury/*.cpp)
foreach(_FURY_WEB_HOST_SOURCE
	Cli.cpp
	ClusterLodBuilder.cpp
	ClusterLodImport.cpp
	CookPipeline.cpp
	FbxConverter.cpp
	GltfImporter.cpp
	GLLoader.cpp
	GpuCapture.cpp
	GpuCaptureClient.cpp
	Gui.cpp
	KrautConverter.cpp
	MeshStreamImport.cpp
	ProbeTracer.cpp
	StaticMeshMerger.cpp)
	list(REMOVE_ITEM FURY_WEB_SRC ${PROJECT_SOURCE_DIR}/Fury/${_FURY_WEB_HOST_SOURCE})
endforeach()
list(APPEND FURY_WEB_SRC
	${PROJECT_SOURCE_DIR}/Fury/GLLoaderWebStub.cpp
	${PROJECT_SOURCE_DIR}/Fury/GLWebStub.cpp
	${PROJECT_SOURCE_DIR}/Fury/GuiWebStub.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/NullPlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformTypes.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/PlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/SDLEventTranslation.cpp
	${PROJECT_SOURCE_DIR}/Fury/Platform/SDLPlatformWindow.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIBackend.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIProbeVolumeGolden.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/RHIVisibilityProbe.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WgpuCompat.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUEnumMap.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUResources.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUReadback.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPURenderTargets.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUMips.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUShaderModule.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/WebGPUCommandList.cpp
	${PROJECT_SOURCE_DIR}/Fury/RHI/WebGPU/RHIWebGPUDevice.cpp
	${PROJECT_SOURCE_DIR}/../examples/web_main.cpp
	${PROJECT_SOURCE_DIR}/../examples/WebApplication.cpp)

add_executable(fury ${FURY_WEB_SRC} ${LZ4_SRC} ${SHA1_SRC})
target_compile_definitions(fury PRIVATE
	WITH_EDITOR=0
	WITH_DBG_OVERLAY=0
	FURY_RHI_VULKAN=0
	FURY_RHI_METAL=0
	FURY_RHI_WEBGPU=1
	FURY_WITH_TINT=0
	FURY_WITH_SLANG=0
	FURY_WINDOW_BACKEND_SDL=1
	FURY_WEB_TEXTURE_BC=$<BOOL:${FURY_WEB_TEXTURE_BC}>
	FURY_DAWN_REVISION="emdawnwebgpu-v20261105.214757")
target_compile_options(fury PRIVATE -sUSE_SDL=2 --use-port=emdawnwebgpu)
target_link_libraries(fury PRIVATE lua meshoptimizer Jolt rmlui_core rmlui_debugger rmlui_lua)
target_link_options(fury PRIVATE
	-sUSE_SDL=2
	--use-port=emdawnwebgpu
	-sALLOW_MEMORY_GROWTH=1
	-sSTACK_SIZE=2097152
	-sEXPORTED_RUNTIME_METHODS=['ccall','cwrap','FS','HEAPU8']
	-sEXPORTED_FUNCTIONS=['_main','_malloc','_free','_fury_web_capture_request','_fury_web_buffer_capture_request','_fury_web_capture_status','_fury_web_capture_size','_fury_web_capture_read','_fury_web_physics_selftest','_fury_web_loader_selftest','_fury_web_ui_setup','_fury_web_ui_selftest','_fury_web_grab_mouse','_fury_web_force_device_loss','_fury_web_input_state','_fury_web_time']
	--shell-file=${PROJECT_SOURCE_DIR}/../web/shell.html)
if(FURY_WEB_SAFE_HEAP)
	target_compile_options(fury PRIVATE -sSAFE_HEAP=1 -sASSERTIONS=2)
	target_link_options(fury PRIVATE -sSAFE_HEAP=1 -sASSERTIONS=2)
endif()
if(FURY_WEB_PAK)
	if(NOT EXISTS "${FURY_WEB_PAK}")
		message(FATAL_ERROR "FURY_WEB_PAK does not exist: ${FURY_WEB_PAK}")
	endif()
	target_link_options(fury PRIVATE --preload-file=${FURY_WEB_PAK}@/game/game.pak)
	set_property(TARGET fury APPEND PROPERTY LINK_DEPENDS "${FURY_WEB_PAK}")
endif()
set_target_properties(fury PROPERTIES
	OUTPUT_NAME fury
	SUFFIX .html
	RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/web)
