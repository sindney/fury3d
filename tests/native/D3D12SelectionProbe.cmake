include_guard(GLOBAL)

get_filename_component(FURY_SELECTION_REPO "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(NOT DEFINED FURY_SELECTION_OUTPUT_DIR)
	set(FURY_SELECTION_OUTPUT_DIR "${FURY_SELECTION_REPO}/test-artifacts/d3d12-selection/native-bin")
endif()

find_package(Threads REQUIRED)
if(NOT DEFINED FURY_SELECTION_DAWN_GEN_INCLUDE)
	set(FURY_SELECTION_DAWN_GEN_INCLUDE "${FURY_SELECTION_REPO}/build-webgpu/ThirdParty/dawn/gen/include")
endif()

function(fury_add_selection_probe NAME RHI_D3D12 RHI_WEBGPU WITH_ED PLATFORM_UFLAG PLATFORM_DEF)
	set(_target "d3d12_selection_${NAME}")
	set(_srcs
		"${FURY_SELECTION_REPO}/tests/native/D3D12BackendSelectionProbe.cpp"
		"${FURY_SELECTION_REPO}/engine/Fury/RHI/RHIBackend.cpp"
		"${FURY_SELECTION_REPO}/engine/Fury/ConsoleManager.cpp"
		"${FURY_SELECTION_REPO}/engine/Fury/ConfigLayers.cpp"
		"${FURY_SELECTION_REPO}/engine/Fury/ThreadUtil.cpp")
	if(RHI_D3D12 AND NOT "${PLATFORM_DEF}" STREQUAL "__linux__")
		list(APPEND _srcs
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12EnumMap.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12Resources.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12Textures.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12RenderTargets.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12DescriptorArena.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12MipGeneration.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/D3D12UploadArena.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/Color.cpp"
			"${FURY_SELECTION_REPO}/engine/Fury/RHI/D3D12/RHID3D12Device.cpp")
	endif()

	add_executable(${_target} ${_srcs})
	target_include_directories(${_target} SYSTEM PRIVATE "${FURY_SELECTION_DAWN_GEN_INCLUDE}")
	target_include_directories(${_target} PRIVATE
		"${FURY_SELECTION_REPO}/engine"
		"${FURY_SELECTION_REPO}/engine/ThirdParty"
		"${FURY_SELECTION_REPO}/engine/ThirdParty/rapidjson/include"
		"${FURY_SELECTION_REPO}/engine/ThirdParty/dawn/include")
	target_compile_features(${_target} PRIVATE cxx_std_17)
	target_compile_definitions(${_target} PRIVATE
		NDEBUG FURY_STATIC FURY_WITH_TRACY=0 WITH_DBG_OVERLAY=0
		FURY_RHI_D3D12=${RHI_D3D12}
		FURY_RHI_VULKAN=1
		FURY_RHI_METAL=0
		FURY_RHI_WEBGPU=${RHI_WEBGPU}
		WITH_EDITOR=${WITH_ED}
		_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS _CRT_SECURE_NO_WARNINGS)
	if(NOT "${PLATFORM_DEF}" STREQUAL "")
		target_compile_definitions(${_target} PRIVATE "${PLATFORM_DEF}")
	endif()
	if(MSVC)
		if(NOT "${PLATFORM_UFLAG}" STREQUAL "")
			target_compile_options(${_target} PRIVATE "/${PLATFORM_UFLAG}")
		endif()
		target_compile_options(${_target} PRIVATE /W3 /bigobj /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX)
	endif()
	target_link_libraries(${_target} PRIVATE Threads::Threads)
	if(RHI_D3D12 AND NOT "${PLATFORM_DEF}" STREQUAL "__linux__")
		target_link_libraries(${_target} PRIVATE d3d12 dxgi dxguid)
	endif()
	set_target_properties(${_target} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${FURY_SELECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_DEBUG "${FURY_SELECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELEASE "${FURY_SELECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_SELECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${FURY_SELECTION_OUTPUT_DIR}")
endfunction()

fury_add_selection_probe(win_on_runtime 1 0 0 "" "")
fury_add_selection_probe(win_off_runtime 0 0 0 "" "")
fury_add_selection_probe(win_on_editor 1 0 1 "" "")
fury_add_selection_probe(win_off_editor 0 0 1 "" "")
if(EXISTS "${FURY_SELECTION_DAWN_GEN_INCLUDE}/dawn/webgpu.h")
	fury_add_selection_probe(win_on_webgpu_runtime 1 1 0 "" "")
	fury_add_selection_probe(win_on_webgpu_editor 1 1 1 "" "")
endif()
fury_add_selection_probe(linux_forced_on_runtime 1 0 0 U_WIN32 __linux__)
fury_add_selection_probe(linux_forced_on_editor 1 0 1 U_WIN32 __linux__)
fury_add_selection_probe(linux_off_runtime 0 0 0 U_WIN32 __linux__)
