include_guard(GLOBAL)

get_filename_component(FURY_D3D12_REFLECTION_REPO "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(TARGET d3d12_shader_reflection_tests)
	return()
endif()

if(NOT FURY_DXC_DIR)
	set(FURY_DXC_DIR "${FURY_D3D12_REFLECTION_REPO}/engine/ThirdParty/dxc/windows-x86_64")
endif()

set(FURY_D3D12_REFLECTION_OUTPUT_DIR "${FURY_D3D12_REFLECTION_REPO}/test-artifacts/d3d12-reflection-tests/runtime"
	CACHE PATH "Runtime output directory for D3D12 sidecar reflection tests")
set(FURY_D3D12_REFLECTION_ARTIFACT_DIR "${FURY_D3D12_REFLECTION_REPO}/test-artifacts/d3d12-reflection-tests/artifacts"
	CACHE PATH "Artifact output directory for D3D12 sidecar reflection tests")

set(FURY_D3D12_REFLECTION_MODULE_SRC
	"${FURY_D3D12_REFLECTION_REPO}/engine/Fury/RHI/D3D12/D3D12ShaderReflection.cpp")
set(FURY_D3D12_REFLECTION_TEST_SRC
	"${FURY_D3D12_REFLECTION_REPO}/tests/native/D3D12ShaderReflectionTests.cpp")

add_executable(d3d12_shader_reflection_tests
	"${FURY_D3D12_REFLECTION_MODULE_SRC}"
	"${FURY_D3D12_REFLECTION_TEST_SRC}")
target_compile_features(d3d12_shader_reflection_tests PRIVATE cxx_std_17)
target_compile_definitions(d3d12_shader_reflection_tests PRIVATE
	FURY_WITH_DXC=1 FURY_D3D12_REFLECTION_HOST=1 FURY_API_EXPORT _SILENCE_CXX17_ITERATOR_BASE_CLASS_DEPRECATION_WARNING)
target_include_directories(d3d12_shader_reflection_tests PRIVATE
	"${FURY_D3D12_REFLECTION_REPO}/engine"
	"${FURY_DXC_DIR}/inc"
	"${FURY_D3D12_REFLECTION_REPO}/engine/ThirdParty/rapidjson/include")
target_link_libraries(d3d12_shader_reflection_tests PRIVATE
	"${FURY_DXC_DIR}/lib/x64/dxcompiler.lib" ole32 d3d12)

# Packaged-runtime half: no dxcompiler.lib link and FURY_WITH_DXC=0.
add_executable(d3d12_shader_reflection_runtime_tests
	"${FURY_D3D12_REFLECTION_MODULE_SRC}"
	"${FURY_D3D12_REFLECTION_TEST_SRC}")
target_compile_features(d3d12_shader_reflection_runtime_tests PRIVATE cxx_std_17)
target_compile_definitions(d3d12_shader_reflection_runtime_tests PRIVATE
	FURY_WITH_DXC=0 FURY_D3D12_REFLECTION_HOST=0 FURY_API_EXPORT _SILENCE_CXX17_ITERATOR_BASE_CLASS_DEPRECATION_WARNING)
target_include_directories(d3d12_shader_reflection_runtime_tests PRIVATE
	"${FURY_D3D12_REFLECTION_REPO}/engine"
	"${FURY_DXC_DIR}/inc"
	"${FURY_D3D12_REFLECTION_REPO}/engine/ThirdParty/rapidjson/include")
target_link_libraries(d3d12_shader_reflection_runtime_tests PRIVATE d3d12)

foreach(_tgt d3d12_shader_reflection_tests d3d12_shader_reflection_runtime_tests)
	set_target_properties(${_tgt} PROPERTIES
		RUNTIME_OUTPUT_DIRECTORY "${FURY_D3D12_REFLECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_DEBUG "${FURY_D3D12_REFLECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELEASE "${FURY_D3D12_REFLECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_D3D12_REFLECTION_OUTPUT_DIR}"
		RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${FURY_D3D12_REFLECTION_OUTPUT_DIR}")
endforeach()

add_custom_command(TARGET d3d12_shader_reflection_tests POST_BUILD
	COMMAND ${CMAKE_COMMAND} -E copy_if_different
		"${FURY_DXC_DIR}/bin/x64/dxcompiler.dll"
		"${FURY_DXC_DIR}/bin/x64/dxil.dll"
		"${FURY_D3D12_REFLECTION_OUTPUT_DIR}/")

add_test(NAME d3d12_shader_reflection_tests
	COMMAND d3d12_shader_reflection_tests --artifact-dir "${FURY_D3D12_REFLECTION_ARTIFACT_DIR}")
set_tests_properties(d3d12_shader_reflection_tests PROPERTIES TIMEOUT 120)

add_test(NAME d3d12_shader_reflection_runtime_tests
	COMMAND d3d12_shader_reflection_runtime_tests
		--refl "${FURY_D3D12_REFLECTION_ARTIFACT_DIR}/gbuffer_merged.refl")
set_tests_properties(d3d12_shader_reflection_runtime_tests PROPERTIES
	DEPENDS d3d12_shader_reflection_tests TIMEOUT 120)
