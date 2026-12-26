#ifndef _FURY_COOK_PIPELINE_H_
#define _FURY_COOK_PIPELINE_H_

#include <memory>
#include <string>
#include <vector>

#include "Macros.h"

namespace fury
{
	class Scene;

	// Options for CookSceneAssets. Empty strings select the documented
	// defaults in each field's comment.
	struct FURY_API CookOptions
	{
		// "legacy" | "modern" | "web"; "" -> host default (legacy on macOS, modern elsewhere).
		std::string target = "";

		// "" -> DdcStore::ResolveRoot (FURY_DDC env, then <exe dir>/DDC).
		std::string ddcRoot = "";

		// "" -> FURY_KTX_CLI env, then <exe dir>/ktx.
		std::string ktxPath = "";

		// "" -> <scenePath-without-ext>.cookmanifest.json.
		std::string manifestOut = "";

		// "" -> <scenePath-without-ext>.cook.json when that file exists.
		std::string overridesPath = "";

		// Comma-separated opengl,vulkan,metal,webgpu,d3d12 list; "" -> host editor backends.
		std::string rhi = "";

		bool verbose = false;
	};

	struct FURY_API CookResult
	{
		int texturesTotal = 0, texturesCooked = 0, texturesDdcHits = 0;
		int shadersTotal = 0, shadersCooked = 0, shadersDdcHits = 0;
		int clusterMeshesTotal = 0;

		// Referenced paths missing on disk; the caller exits non-zero.
		std::vector<std::string> unresolved;

		// Advanced shader permutations excluded rather than compiled for WebGPU.
		std::vector<std::string> shaderExclusions;

		std::string manifestPath;

		// Non-empty on hard failure (tool missing, ktx failed, ...).
		std::string error;
	};

	// ktx CLI invocations performed by the last CookSceneAssets call
	// (3 per cooked texture); stays 0 on a full DDC hit. Test hook.
	extern FURY_API int g_CookKtxInvocations;

	// Validates --rhi without loading a scene or compiling shaders.
	FURY_API bool ValidateCookRhiOption(const std::string &rhi, std::string &error);

	// Compiles the scene/default pipeline shader matrix without writing assets.
	FURY_API CookResult ValidateSceneShaders(const std::shared_ptr<Scene>& scene, const std::string& rhi);

	// Enumerates the scene's referenced assets, block-compresses its
	// textures through the vendored ktx CLI into the DDC, and writes a
	// cook manifest JSON. Headless: no GL required.
	FURY_API CookResult CookSceneAssets(const std::shared_ptr<Scene>& scene,
		const std::string& scenePath, const CookOptions& opts);
}

#endif // _FURY_COOK_PIPELINE_H_
