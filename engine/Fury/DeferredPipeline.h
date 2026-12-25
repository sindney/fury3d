#ifndef _FURY_DEFERRED_PIPELINE_H_
#define _FURY_DEFERRED_PIPELINE_H_

#include <cstdint>
#include <array>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include <initializer_list>

#include "Fury/Pipeline.h"
#include "Fury/Matrix4.h"
#include "Fury/ClusterGrid.h"
#include "Fury/RHI/RHITypes.h"
#include "Fury/ShadowAtlasPlanner.h"

namespace fury
{
	class Texture;

	class ClusterRenderer;
	struct ClusterLodStats;

	class Shader;

	class Scene;

	class Pass;

	struct RenderUnit;

	struct FramePacket;

	struct PacketUnit;

	struct PacketLight;

	// Depth-only shader variant set for the vegetation pre-z pre-phase:
	// the prez_depth_* entries (shadow variants with LINEAR_DEPTH so the
	// EQUAL reuse matches the gbuffer's linear gl_FragDepth).
	// Missing matching variants disable the pre-phase for that frame.
	struct PreZDepthShaders
	{
		std::shared_ptr<Shader> Plain;
		std::shared_ptr<Shader> Skin;
		std::shared_ptr<Shader> AlphaTest;
		std::shared_ptr<Shader> AlphaTestWind;
		std::shared_ptr<Shader> Wind;
		std::shared_ptr<Shader> Inst;
		std::shared_ptr<Shader> InstAlphaTest;
		std::shared_ptr<Shader> InstAlphaTestWind;
		std::shared_ptr<Shader> InstWind;

		std::shared_ptr<Shader> Pick(bool skinned, bool alphaTest, bool wind) const;

		// Null when no instanced variant exists -- the caller skips the
		// batch then (a non-instanced shader would draw all instances at
		// one transform).
		std::shared_ptr<Shader> PickInstanced(bool alphaTest, bool wind) const;
	};

	// Which materials an instanced draw loop draws. The pre-z pre-phase
	// uses Flagged (with the depth variant set), the main gbuffer phase
	// uses Unflagged, then an EQUAL-reuse pass uses Flagged again with
	// the normal gbuffer shaders.
	enum class PreZFilter
	{
		None,
		Flagged,
		Unflagged
	};

	// Render-thread draw-command cache entry (UE mesh-draw-command lite):
	// everything DrawUnit/DrawInstancedUnits resolves per draw, cached per
	// (unit, pass, LOD). Values that change per frame (world matrix, wind
	// time, LOD debug tint) are patched through cached uniform locations.
	struct DrawCommand
	{
		std::shared_ptr<Shader> shader;

		std::shared_ptr<Material> material;

		std::shared_ptr<Mesh> mesh;

		unsigned int materialVersion = 0;

		int subMesh = -1;

		bool cullOff = false;

		bool wind = false;

		float alphaCutoff = -1.0f;

		int passBoundCount = 0;   // valid pass-texture binds (unit cursor base)

		struct TexBind { int location; std::shared_ptr<Texture> texture; };

		std::vector<TexBind> textureBinds;      // material textures, bind order

		struct UniBind { int location; std::shared_ptr<UniformBase> uniform; };

		std::vector<UniBind> uniformBinds;      // material uniforms

		std::vector<TexBind> passTextureBinds;  // pass input textures

		int worldMatrixLoc = -1;

		int alphaCutoffLoc = -1;

		int timeLoc = -1;

		int windParamsLoc = -1;

		int lodDebugLoc = -1;

		int lightTypeLoc = -1;
	};

	class FURY_API DeferredPipeline : public Pipeline
	{
	public:

		typedef std::shared_ptr<DeferredPipeline> Ptr;

		static Ptr Create(const std::string &name);

		DeferredPipeline(const std::string &name);

		~DeferredPipeline() override;

		void Serialize(Archive& ar) override;

		// Game-thread entry (called from Lua on_update): gathers the frame
		// packet and stages it with the RenderThread. Execution happens at
		// the loop tail -- on the render thread, or inline on the main
		// thread when threading is off (identical code path).
		virtual void Execute(const std::shared_ptr<SceneManager> &sceneManager) override;

		// Game thread: snapshot everything the passes read into the packet.
		void GatherFrame(const std::shared_ptr<SceneManager> &sceneManager, FramePacket &packet);

		// GL thread: execute a gathered packet (all passes + postfx +
		// debug). Reads no scene state.
		virtual void ExecutePacket(FramePacket &packet) override;

		void LogClusterDiagnostics(std::uint64_t frameIndex, const FramePacket &packet) const;

		void ReadClusterLodStats(ClusterLodStats &out) const;

		double GetLastProbePassMs() const { return m_LastProbePassMs; }
		std::uint32_t GetLastProbeFallbackVolumes() const { return m_LastProbeFallbackVolumes; }

		// Outcome of the last gather's local-light shadow budget and
		// dominant directional selection.
		struct ShadowBudgetState
		{
			struct LightState
			{
				std::string name;
				int type = 0;
				int tier = -1;
				std::uint64_t age = 0;
				bool refreshed = false;
			};

			int budgetedPoint = 0;

			int budgetedSpot = 0;

			// Shadow-casting local lights that got no budget slot.
			int unbudgeted = 0;

			int tilesRefreshed = 0;

			int tilesDropped = 0;

			bool atlasMode = false;

			std::vector<LightState> lights;

			// Node name of the directional light that casts shadows.
			std::string dominantLight;
		};

		const ShadowBudgetState &GetShadowBudgetState() const { return m_ShadowBudgetState; }

		// What the last camera query and gather produced (game thread).
		struct FrameGatherStats
		{
			int lights = 0;

			int opaqueUnits = 0;

			int transparentUnits = 0;
		};

		const FrameGatherStats &GetFrameGatherStats() const { return m_FrameGatherStats; }

		// Caster count of a light's shadow plan in the last gathered frame;
		// -1 when the light was not gathered.
		int GetLastLightCasterCount(const SceneNode &lightNode) const;

	protected:

		// lightIndex is only used by TRANSPARENT passes: -1 draws the
		// ambient/emissive base, otherwise that packet light's additive
		// contribution. preZShaders switches DrawUnit into the depth-only
		// pre-phase (flagged materials, depth shader variants).
		void DrawUnit(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
			FramePacket &packet, int lightIndex = -1,
			const PreZDepthShaders *preZShaders = nullptr);

		void DrawPointLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex);

		void DrawDirLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex);

		void DrawSpotLight(const std::shared_ptr<Pass> &pass, FramePacket &packet, int lightIndex);

		void ResolveClusteredLighting(FramePacket &packet);

		bool EnsureClusterResources(const FramePacket &packet);

		void AssignClusters(FramePacket &packet);

		void DrawLocalLightShadows(FramePacket &packet);

		bool EnsureShadowAtlas(int size);

		void DrawShadowAtlas(FramePacket &packet);

		void DrawClusteredLights(const std::shared_ptr<Pass> &pass, FramePacket &packet);

		void DrawClusterDebugView(bool countView, FramePacket &packet);

		void UpdateClusterStats(FramePacket &packet);

		void DrawQuad(const std::shared_ptr<Pass> &pass, const FramePacket &packet);

		void GatherProbeVolumes(FramePacket &packet);
		void DrawProbeVolumes(const std::shared_ptr<Pass> &pass, FramePacket &packet);

		// SKY draw mode: fills far-depth pixels from the scene's enabled
		// SkyAtmosphere (LUTs bound here); no-op when no sky is active.
		void DrawSky(const std::shared_ptr<Pass> &pass, FramePacket &packet);

		// pass_ocean: displaced wave grids, alpha-blended into hdr_composite,
		// writing depth + gbuffer_normal so SSR sees the water surface.
		void DrawOcean(const std::shared_ptr<Pass> &pass, FramePacket &packet);

		// Instanced (ISM/HISM) draw for the OPAQUE pass: one
		// glDrawElementsInstanced per (component, LOD tier, submesh).
		// Batches are built from packet data at the top of ExecutePacket.
		// filter splits the loop for the veg pre-z phases; preZShaders
		// (Flagged only) draws them with the depth variants.
		void DrawInstancedUnits(const std::shared_ptr<Pass> &pass, FramePacket &packet,
			PreZFilter filter = PreZFilter::None,
			const PreZDepthShaders *preZShaders = nullptr);

		// Run the active postprocess chain after the pass loop; the
		// final effect writes to the default FB / editor RenderTarget
		// with sRGB encode.
		void RunPostProcessChain(FramePacket &packet);

		// Buffer debug views (SSAO_VIEW / SSR_VIEW switches): runs
		// the named effect's DEBUG_VIEW shader variant over the
		// current gbuffer + composite and stores the result in the
		// "debug_view" texture (presented by the editor viewport /
		// Profiler instead of the scene). The effect does NOT need to
		// be enabled in the chain -- the view recomputes it standalone.
		void DrawEffectDebugView(const std::string &effectName, FramePacket &packet);

		// Chain/debug-view shared input: the lighting output texture
		// (hdr_composite / ldr_composite with legacy fallbacks).
		std::shared_ptr<Texture> GetLightingOutputTexture(bool hdrMode) const;

		// Gather helpers (game thread): resolve one octree unit into a
		// PacketUnit (LOD + billboard + skin palette), and one light node's
		// shadow plan (caster queries + crop matrices).
		PacketUnit ResolveUnit(const RenderUnit &unit);
		void GatherLightShadowPlan(const std::shared_ptr<SceneManager> &sceneManager,
			const std::shared_ptr<SceneNode> &lightNode, PacketLight &out, FramePacket &packet,
			const std::vector<std::shared_ptr<SceneNode>> *candidates = nullptr);
		void PlanShadowAtlas(const std::shared_ptr<SceneManager> &sceneManager,
			const std::vector<std::shared_ptr<SceneNode>> &lightNodes, FramePacket &packet,
			std::vector<std::vector<std::shared_ptr<SceneNode>>> &casterCandidates);

		// Game thread: budget the shadow-casting local lights and pick the
		// one directional light that casts shadows. Lights that lose are
		// marked non-casting in the packet.
		void ApplyShadowBudget(FramePacket &packet);
		void ApplyDominantDirectionalLight(FramePacket &packet);

		// Draw-command cache (render thread): opaque + transparent-base
		// static draws. Skinned units and per-light additive draws bypass.
		// The pre-z pre-phase caches in its own map (same key shape) so
		// depth-shader entries never collide with the gbuffer entries.
		void DrawUnitCached(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
			FramePacket &packet, const PreZDepthShaders *preZShaders = nullptr);

		// Depth-only pre-phase draw for skinned PreZ units (the cache
		// path covers static meshes only).
		void DrawUnitPreZ(const std::shared_ptr<Pass> &pass, const PacketUnit &unit,
			FramePacket &packet, const PreZDepthShaders &shaders);

		void ReplayDrawCommand(DrawCommand &cmd, const std::shared_ptr<Pass> &pass,
			const Matrix4 *worldMatrix, FramePacket &packet);

		struct ClusterLightUpload
		{
			Vector4 positionRange;
			Vector4 directionCosOuter;
			Vector4 colorIntensity;
			Vector4 params;
			Vector4 shadowRect;
		};

		std::shared_ptr<Shader> m_ClusterAssignShader;

		RHIBufferRef m_ClusterLightBuffer;

		RHIBufferRef m_ClusterCountBuffer;

		RHIBufferRef m_ClusterIndexBuffer;

		RHIBufferRef m_ClusterOverflowBuffer;

		std::vector<ClusterLightUpload> m_ClusterLights;

		std::array<std::shared_ptr<Texture>, ClusterGrid::MAX_POINT_SHADOWS> m_ClusterPointShadows;

		std::array<std::shared_ptr<Texture>, ClusterGrid::MAX_SPOT_SHADOWS> m_ClusterSpotShadows;

		std::array<Matrix4, 16> m_ClusterSpotShadowMatrices;

		bool m_ClusterResourcesValid = false;

		std::unique_ptr<ClusterRenderer> m_GeometryClusters;

		double m_LastClusterAssignMs = 0.0;
		double m_LastProbePassMs = 0.0;
		std::uint32_t m_LastProbeFallbackVolumes = 0;

		// Game thread: node keys that held a budget slot last frame (sticky
		// score), the last gather's budget outcome, and the directional
		// light set the dominance error was last logged for.
		std::unordered_set<std::uint64_t> m_ShadowBudgetedKeys;
		ShadowBudgetState m_ShadowBudgetState;
		std::string m_LastDominantLightState;
		FrameGatherStats m_FrameGatherStats;
		std::unordered_map<std::uint64_t, int> m_LastLightCasters;

		ShadowAtlasPlanner m_ShadowAtlasPlanner;

		bool m_ShadowAtlasGatherMode = false;

		const Scene *m_ShadowAtlasScene = nullptr;

		std::shared_ptr<Texture> m_ShadowAtlas;

		int m_ShadowAtlasSize = 0;

		int m_LastShadowStorageMode = -1;

		std::unordered_map<std::uint64_t, DrawCommand> m_DrawCommandCache;

		std::unordered_map<std::uint64_t, DrawCommand> m_PreZDrawCommandCache;

		unsigned int m_CacheHits = 0;

		unsigned int m_CacheRebuilds = 0;
	};
}

#endif // _FURY_DEFERRED_PIPELINE_H_
