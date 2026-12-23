#ifndef _FURY_RENDER_UTIL_H_
#define _FURY_RENDER_UTIL_H_

#include <atomic>
#include <functional>
#include <vector>

#include <chrono>

#include "Fury/ArrayBuffers.h"
#include "Fury/Color.h"
#include "Fury/Singleton.h"
#include "Fury/Signal.h"
#include "Fury/EnumUtil.h"
#include "Fury/FramePacket.h"
#include "Fury/Pass.h"
#include "Fury/Matrix4.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/RHIResources.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	class Mesh;

	class BoxBounds;

	class Frustum;

	class SceneNode;

	class Shader;

	class Texture;

	class FURY_API RenderUtil final : public Singleton <RenderUtil>
	{
	public:

		typedef std::shared_ptr<RenderUtil> Ptr;

	private:

		std::shared_ptr<Pass> m_BlitPass;





		RHIBufferRef m_LineBuffer;

		std::shared_ptr<Mesh> m_DebugSphereMesh;

		void DrawLineBuffer(const RHIBufferRef &buffer, unsigned int vertexCount, Color color, LineMode lineMode);

		// Counters are bumped on the GL thread and read by the editor UI
		// on the game thread (render-threaded mode).
		std::atomic<unsigned int> m_DrawCall{ 0 };

		std::atomic<unsigned int> m_MeshCount{ 0 };

		std::atomic<unsigned int> m_TriangleCount{ 0 };

		std::atomic<unsigned int> m_SkinnedMeshCount{ 0 };

		std::atomic<unsigned int> m_LightCount{ 0 };

		// Snapshot of the last fully-completed frame's counters. Public getters
		// return these so the GUI can read stable values regardless of when in
		// the frame it queries.
		std::atomic<unsigned int> m_LastDrawCall{ 0 };

		std::atomic<unsigned int> m_LastMeshCount{ 0 };

		std::atomic<unsigned int> m_LastTriangleCount{ 0 };

		std::atomic<unsigned int> m_LastSkinnedMeshCount{ 0 };

		std::atomic<unsigned int> m_LastLightCount{ 0 };

		std::chrono::steady_clock::time_point m_FrameClock;

		bool m_DrawingLine = false;

		bool m_DrawingMesh = false;

	public:

		Signal<>::Ptr OnBeginFrame = Signal<>::Create();

		// frame time in ms
		Signal<int>::Ptr OnEndFrame = Signal<int>::Create();

		RenderUtil();

		virtual ~RenderUtil();

		void Blit(const std::shared_ptr<Texture> &src, const std::shared_ptr<Texture> &dest, 
			ClearMode clearMode = ClearMode::COLOR_DEPTH_STENCIL, 
			BlendMode blendMode = BlendMode::REPLACE);

		void Blit(const std::shared_ptr<Texture> &src, const std::shared_ptr<Texture> &dest,
			const std::shared_ptr<Shader> &shader, ClearMode clearMode = ClearMode::COLOR_DEPTH_STENCIL,
			BlendMode blendMode = BlendMode::REPLACE);

		// RHI-native shader blit; bindExtras sets loose uniforms between
		// the module bind and the draw.
		void Blit(const std::shared_ptr<Texture> &src, const std::shared_ptr<Texture> &dest,
			const RHIShaderModuleRef &module, const std::function<void(RHICommandList*)> &bindExtras = {},
			ClearMode clearMode = ClearMode::COLOR_DEPTH_STENCIL,
			BlendMode blendMode = BlendMode::REPLACE);

		// Wraps inline GLSL in a source blob, adding a default #version
		// header when the source has none.
		static RHIShaderBlob MakeSourceBlob(const std::string &source);

		void BeginDrawLines(const std::shared_ptr<SceneNode> &camera);

		// Packet-camera overloads for the render-thread path.
		void BeginDrawLines(const PacketCamera &camera, const RHITextureRef &sceneDepth = nullptr);

		void DrawLines(const float* positions, unsigned int size, Color color, LineMode lineMode = LineMode::LINES);

		void DrawBoxBounds(const BoxBounds &aabb, Color color);

		void DrawFrustum(const Frustum &frustum, Color color);

		// Brick bounds are drawn inside BeginDrawLines/EndDrawLines.
		void DrawProbeBricks(const std::vector<PacketDebug::ProbeOverlay> &overlays);

		void DrawProbeSpheres(const PacketCamera &camera, const std::vector<PacketDebug::ProbeOverlay> &overlays,
			const RHITextureRef &sceneDepth);

		void EndDrawLines();

		void BeginDrawMeshs(const std::shared_ptr<SceneNode> &camera);
		void BeginDrawMeshs(const PacketCamera &camera, const RHITextureRef &sceneDepth = nullptr);

		void DrawMesh(const std::shared_ptr<Mesh> &mesh, const Matrix4 &worldMatrix, Color color);

		void EndDrawMeshes();

		void BeginFrame();

		void EndFrame();

		void IncreaseDrawCall(unsigned int count = 1);

		unsigned int GetDrawCall();

		void IncreaseMeshCount(unsigned int count = 1);

		unsigned int GetMeshCount();

		void IncreaseTriangleCount(unsigned int count = 1);

		unsigned int GetTriangleCount();

		void IncreaseSkinnedMeshCount(unsigned int count = 1);

		unsigned int GetSkinnedMeshCount();

		void IncreaseLightCount(unsigned int count = 1);

		unsigned int GetLightCount();
	};

	// Cached simple-Lambert shader shared by the mesh thumbnail, mesh editor
	// preview, and `fury render-mesh` CLI.
	std::shared_ptr<Shader> GetSimpleLambertShader();

	// Cached particle billboard shader. Samples the bound diffuse texture
	// (Material::DIFFUSE_TEXTURE) and multiplies by per-particle vertex color.
	// shadow=true returns the SHADOW-define variant (shadow-receive
	// block compiled in); ParticleRenderer picks per system.
	std::shared_ptr<Shader> GetParticleShader(bool shadow = false);

	// 1x1 fallback textures for shadow samplers -- core GL kills the draw
	// if a declared sampler's texture target is unbound/mismatched.
	std::shared_ptr<Texture> GetDummyCubeTexture();
	std::shared_ptr<Texture> GetDummyTexture2D();
	std::shared_ptr<Texture> GetDummyNormalTexture();

	// 1x1x4 sampler2DArray dummy (same target-mismatch rule).
	std::shared_ptr<Texture> GetDummyTexture2DArray();

	// 1x1x1 sampler3D dummy (same target-mismatch rule).
	std::shared_ptr<Texture> GetDummyTexture3D();
	void ResetDummyTextures();
	void ReleaseRenderUtilResources();

	// Renders `mesh` into the currently-bound FBO (caller owns FBO + viewport
	// + clear) with the simple-Lambert shader, using a fixed orbit camera
	// framed on the mesh's local AABB. Returns the bounding-sphere radius.
	// palette != nullptr: bind those joint matrices for skinned meshes
	// instead of reading live Joint objects (render-thread path).
	float RenderMeshLambert(const std::shared_ptr<Mesh> &mesh, int w, int h,
		const std::vector<Matrix4> *palette = nullptr);
}

#endif // _FURY_RENDER_UTIL_H_
