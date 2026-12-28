#ifndef _FURY_RHI_BACKEND_H_
#define _FURY_RHI_BACKEND_H_

#include <vector>

#include "Fury/RHI/RHIDevice.h"

// CMake defines FURY_RHI_VULKAN / FURY_RHI_METAL / FURY_RHI_WEBGPU / FURY_RHI_D3D12; default off when absent.
#ifndef FURY_RHI_VULKAN
	#define FURY_RHI_VULKAN 0
#endif
#ifndef FURY_RHI_METAL
	#define FURY_RHI_METAL 0
#endif
#ifndef FURY_RHI_WEBGPU
	#define FURY_RHI_WEBGPU 0
#endif
#ifndef FURY_RHI_D3D12
	#define FURY_RHI_D3D12 0
#endif

namespace fury
{
	namespace RHI
	{
		FURY_API std::string BackendToString(RHIBackend backend);

		// Case-insensitive; false on unknown name.
		FURY_API bool BackendFromString(const std::string &name, RHIBackend &backend);

		// Built into the binary (CMake options), independent of platform support.
		FURY_API bool IsBackendCompiled(RHIBackend backend);

		// Compiled AND supported on this platform/build.
		FURY_API bool IsBackendSupported(RHIBackend backend);

		FURY_API std::vector<RHIBackend> GetSupportedBackends();

		FURY_API std::vector<std::string> GetSupportedBackendNames();

		// Selection sources. Empty string = unset; resolution order in
		// ResolveBackend. SetCommandLineBackend also forces headless capture
		// tools onto OpenGL (they must ignore every other source).
		FURY_API void SetCommandLineBackend(const std::string &name);

		// r.rhi through the config layers: command line > FURY_RHI env >
		// scene config > luaOption (Engine.run { rhi = ... }) > default
		// files > platform default (opengl). An unknown or unsupported
		// value logs a warning and resolves to opengl.
		FURY_API RHIBackend ResolveBackend(const std::string &luaOption);

		// Basic sanity check after device creation: one texture upload, one
		// trivial pipeline, one cleared+presented frame. Logs the failing step.
		FURY_API bool ProbeActiveDevice(int width, int height);

		FURY_API bool ProbeClusteredCompute();

		// Executes the shared SH9 basis and evaluation golden fixture.
		FURY_API int ProbeSH9Golden();

			FURY_API int ProbeVolumeSamplingGolden();

		// 0 = pass, 77 = required indirect features unavailable, 1 = failure.
		FURY_API int ProbeIndexedIndirectSmoke();

		// 0 = pass, 77 = required backend/features unavailable, 1 = failure.
		FURY_API int ProbeVisibilitySmoke();

		// Shadow-atlas tile gates on the active device. 0 = pass, 1 = failure.
		// Viewport: a depth pattern rendered through SetViewport + SetScissor
		// lands on texel row y + t*h and column x + t*w.
		FURY_API int ProbeShadowTileViewport();
		// Clear: a depth-only full-viewport quad clears one tile and leaves
		// its neighbours untouched.
		FURY_API int ProbeShadowTileClear();
		// Gutter: with the widened projection a 2-texel gutter holds caster
		// depth, so an edge fetch reads the caster and not the cleared default.
		FURY_API int ProbeShadowTileGutter();

		FURY_API void RequestVisibilityProbe();
		FURY_API void RunRequestedVisibilityProbe();
		FURY_API bool VisibilityProbeFailed();

		// Creates the device, runs the init probe, and sets GRHIDevice on
		// success. Returns nullptr (device unusable / not compiled / probe
		// failed) without touching GRHIDevice on failure.
		FURY_API RHIDevice *CreateDevice(RHIBackend backend, const RHIWindowInfo &window);

		FURY_API RHIDevice *AdoptDevice(RHIDevice *device);

		FURY_API void DestroyDevice();
	}
}

#endif // _FURY_RHI_BACKEND_H_
