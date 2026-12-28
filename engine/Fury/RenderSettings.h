#ifndef _FURY_RENDER_SETTINGS_H_
#define _FURY_RENDER_SETTINGS_H_

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Fury/Serializable.h"
#include "Fury/Vector4.h"

namespace fury
{
	class UniformBase;

	// One entry in the per-scene postprocess chain. Each entry
	// references an effect by NAME (resolved against the global
	// PostProcessRegistry at load time) and carries its own enabled
	// flag so individual effects can be toggled without removing
	// the entry from the chain.
	//
	// uniformOverrides: optional per-instance values replacing the
	// effect descriptor's declared defaults for matching names
	// (serialized as "uniforms": [{ "name", "value": [f, ...] }] --
	// the same shape as PostProcessEffect's descriptor defaults).
	struct RenderChainEntry
	{
		std::string effectName;
		bool enabled = true;
		std::unordered_map<std::string, std::shared_ptr<UniformBase>> uniformOverrides;
	};

	// Per-scene render configuration. Owned by Scene; serialized as
	// the `renderSettings` block in scene JSON. Holds:
	//   * pipelinePath - which pipeline JSON to load (the LDR
	//     DeferredLightingLambert.json or the HDR PBR variant).
	//   * hdr          - true -> PBR + float targets + mandatory ACES
	//     tonemap; false -> legacy LDR Lambert.
	//   * cascadedShadowMap - per-scene CSM override (drives the
	//     Pipeline::CASCADED_SHADOW_MAP switch on scene load).
	//   * chain        - ordered list of postprocess entries.
	//
	// The scene owns one of these; legacy scenes without the block
	// get a default (empty pipeline path + LDR + CSM on + empty
	// chain) at load time.
	class FURY_API RenderSettings : public Serializable
	{
	public:

		typedef std::shared_ptr<RenderSettings> Ptr;

		// Defaults match the "no renderSettings block" path: no
		// pipeline, LDR, CSM on, empty chain. So scene loading
		// constructs a fresh RenderSettings for an old scene file that
		// already behaves correctly.
		RenderSettings();

		void Serialize(Archive& ar) override;

		// pipeline path (relative to working dir, same convention as
		// Shader::m_FilePath). Empty = use the active pipeline (the
		// editor / Lua script picks it).
		const std::string &GetPipelinePath() const;
		void SetPipelinePath(const std::string &path);

		bool IsHDR() const;
		void SetHDR(bool value);

		bool IsClusteredLighting() const;
		void SetClusteredLighting(bool value);

		bool IsClusterLodEnabled() const { return m_ClusterLodEnabled; }
		void SetClusterLodEnabled(bool value) { m_ClusterLodEnabled = value; }

		float GetClusterLodScreenError() const { return m_ClusterLodScreenError; }
		void SetClusterLodScreenError(float value);

		bool IsVisibilityBufferEnabled() const { return m_VisibilityBufferEnabled; }
		void SetVisibilityBufferEnabled(bool value) { m_VisibilityBufferEnabled = value; }

		float GetVisibilitySoftwareThreshold() const { return m_VisibilitySoftwareThreshold; }
		void SetVisibilitySoftwareThreshold(float value);

		bool IsCascadedShadowMap() const;
		void SetCascadedShadowMap(bool value);

		int GetCsmSplitCount() const { return m_CsmSplitCount; }
		void SetCsmSplitCount(int value) { m_CsmSplitCount = value < 1 ? 1 : (value > 4 ? 4 : value); }

		// Vegetation pre-z pre-phase in the gbuffer pass (default on).
		bool IsVegetationPreZ() const;
		void SetVegetationPreZ(bool value);

		// CSM depth map resolution per cascade (default 1024).
		int GetCsmMapSize() const;
		void SetCsmMapSize(int size);

		// Cascade range in cm; 0 = cover the camera's full far plane.
		float GetShadowFar() const;
		void SetShadowFar(float far);

		// Split blend: 0 = linear, 1 = logarithmic, in-between blends.
		float GetCsmSplitBlend() const;
		void SetCsmSplitBlend(float blend);

		// Local-light shadow budget and atlas tuning (r.shadow.*).
		int GetShadowMaxPoint() const { return m_ShadowMaxPoint; }
		void SetShadowMaxPoint(int value) { m_ShadowMaxPoint = value < 0 ? 0 : (value > 16 ? 16 : value); }

		int GetShadowMaxSpot() const { return m_ShadowMaxSpot; }
		void SetShadowMaxSpot(int value) { m_ShadowMaxSpot = value < 0 ? 0 : (value > 16 ? 16 : value); }

		// Node name of the one directional light that casts shadows; empty
		// selects the highest-intensity shadow-casting directional light.
		const std::string &GetShadowDominantLight() const { return m_ShadowDominantLight; }
		void SetShadowDominantLight(const std::string &name) { m_ShadowDominantLight = name; }

		bool IsShadowMega() const { return m_ShadowMega; }
		void SetShadowMega(bool value) { m_ShadowMega = value; }

		// Atlas edge in texels: 1024, 2048, or 4096.
		int GetShadowAtlasSize() const;
		void SetShadowAtlasSize(int size);

		// Frames between scheduled tile refreshes; 0 refreshes every frame.
		int GetShadowUpdateInterval() const { return m_ShadowUpdateInterval; }
		void SetShadowUpdateInterval(int value) { m_ShadowUpdateInterval = value < 0 ? 0 : (value > 64 ? 64 : value); }

		// The 4 cascade far distances (cm view depth) for a camera with
		// this near/far. THE split source: the shadow-map render and the
		// light shader's cascade picker must both use these.
		void ComputeCsmSplits(float nearPlane, float cameraFar, float *outSplits4) const;

		// Chain accessors. The chain is owned by RenderSettings; UI
		// code mutates it in place via these methods. Resolution
		// against the registry happens on scene load.
		const std::vector<RenderChainEntry> &GetChain() const;
		std::vector<RenderChainEntry> &GetChainMutable();

		void ClearChain();

		void AddEffect(const std::string &effectName, bool enabled = true);

		// Replace the chain with a deep copy of `other`'s (preserves
		// per-entry uniform overrides; used by the editor's File ->
		// Open path, which previously dropped them via AddEffect).
		void CopyChainFrom(const RenderSettings &other);

		// Remove by name; first match wins.
		void RemoveEffect(const std::string &effectName);

		// Move an existing chain entry from srcIndex to dstIndex. No-op
		// when either index is out of range.
		void MoveEffect(unsigned int srcIndex, unsigned int dstIndex);

		// Wind sway parameters (dirX, dirZ, strength, frequency) for the
		// WIND shader variant; bound as u_wind_params.
		Vector4 GetWindParams() const { return m_WindParams; }
		void SetWindParams(const Vector4 &params) { m_WindParams = params; }

		void SetEffectEnabled(unsigned int index, bool enabled);

	private:

		std::string m_PipelinePath;
		bool m_HDR = false;
		bool m_ClusteredLighting = false;
		bool m_ClusterLodEnabled = false;
		float m_ClusterLodScreenError = 1.0f;
		bool m_VisibilityBufferEnabled = false;
		float m_VisibilitySoftwareThreshold = 64.0f;
		bool m_CascadedShadowMap = true;
		int m_CsmSplitCount = 4;
		bool m_VegetationPreZ = true;
		int m_CsmMapSize = 2048;
		float m_ShadowFar = 20000.0f;    // cm; 0 = camera far
		float m_CsmSplitBlend = 0.7f;    // 0 = linear, 1 = logarithmic
		int m_ShadowMaxPoint = 4;
		int m_ShadowMaxSpot = 4;
		std::string m_ShadowDominantLight;
		bool m_ShadowMega = true;
		int m_ShadowAtlasSize = 4096;
		int m_ShadowUpdateInterval = 8;
		// Wind for WIND shader variants. Packed into u_wind_params as
		// (dirX, dirZ, strength, frequency); strength is in cm at weight 1.
		Vector4 m_WindParams = Vector4(1.0f, 0.0f, 1.0f, 1.0f);
		std::vector<RenderChainEntry> m_Chain;
	};
}

#endif // _FURY_RENDER_SETTINGS_H_