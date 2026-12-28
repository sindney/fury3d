include_guard(GLOBAL)

find_package(Threads REQUIRED)

get_filename_component(FURY_PAK_RUNTIME_REPO "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(NOT FURY_PAK_RUNTIME_OUTPUT_DIR)
	set(FURY_PAK_RUNTIME_OUTPUT_DIR "${FURY_PAK_RUNTIME_REPO}/test-artifacts/d3d12-pak-runtime/runtime"
		CACHE PATH "Runtime output directory for D3D12 packaged consumer tests")
endif()

add_executable(d3d12_pak_runtime_tests
	"${FURY_PAK_RUNTIME_REPO}/tests/native/D3D12PakRuntimeTests.cpp"
	"${FURY_PAK_RUNTIME_REPO}/tests/native/FileUtilLoadStringShim.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/AssetBackend.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/AssetLoader.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/DdcStore.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/EnumUtil.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/FileUtilPath.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/HashUtil.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/Ktx2Loader.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/MeshStreamPayload.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/PakFile.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/ShaderCache.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/TexturePayload.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/ThreadUtil.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/WgslCompiler.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/RHI/D3D12/D3D12IndirectConversion.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/Fury/RHI/D3D12/D3D12ShaderReflection.cpp"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty/LZ4/lz4.c"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty/SHA1/sha1.c")

target_compile_features(d3d12_pak_runtime_tests PRIVATE cxx_std_17)
target_compile_definitions(d3d12_pak_runtime_tests PRIVATE
	FURY_STATIC FURY_WITH_DXC=0 FURY_D3D12_REFLECTION_HOST=0
	_CRT_SECURE_NO_WARNINGS _SILENCE_ALL_CXX17_DEPRECATION_WARNINGS NOMINMAX)
target_include_directories(d3d12_pak_runtime_tests PRIVATE
	"${FURY_PAK_RUNTIME_REPO}/engine"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty/LZ4"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty/rapidjson/include"
	"${FURY_PAK_RUNTIME_REPO}/engine/ThirdParty/STB")
target_link_libraries(d3d12_pak_runtime_tests PRIVATE Threads::Threads d3d12 dxgi dxguid)

set_target_properties(d3d12_pak_runtime_tests PROPERTIES
	RUNTIME_OUTPUT_DIRECTORY "${FURY_PAK_RUNTIME_OUTPUT_DIR}"
	RUNTIME_OUTPUT_DIRECTORY_DEBUG "${FURY_PAK_RUNTIME_OUTPUT_DIR}"
	RUNTIME_OUTPUT_DIRECTORY_RELEASE "${FURY_PAK_RUNTIME_OUTPUT_DIR}"
	RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${FURY_PAK_RUNTIME_OUTPUT_DIR}"
	RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${FURY_PAK_RUNTIME_OUTPUT_DIR}")

add_test(NAME d3d12_pak_runtime_tests COMMAND d3d12_pak_runtime_tests)
