#ifndef _FURY_INSTANCED_MESH_STREAMER_H_
#define _FURY_INSTANCED_MESH_STREAMER_H_

#include <cstdint>
#include <memory>
#include <vector>

#include "Fury/Matrix4.h"
#include "Fury/RHI/RHITypes.h"

namespace fury
{
	class Mesh;

	class Shader;

	// Streams per-instance world matrices to the GPU and issues instanced
	// draws. Two paths selected by runtime backend capability:
	//
	//   * SSBO (GL 4.3+, preferred): matrices in a shader storage buffer
	//     read by gl_InstanceID (INSTANCE_SSBO define).
	//   * Divisor VBO (GL 3.3/4.1 fallback): matrices as four vec4
	//     attributes (instance_row0..3) with a per-instance divisor.
	//
	// The divisor attributes are set on the mesh's VAO around the draw
	// and torn down right after, so the shared VAO is never left with
	// divisor state that would corrupt later non-instanced draws.
	//
	// FURY_INSTANCE_SSBO=0/1 overrides the automatic path selection
	// (used to A/B the paths in validation).
	class FURY_API InstancedMeshStreamer
	{
	public:

		static InstancedMeshStreamer &Get();

		// True when the backend supports shader storage buffers.
		bool SSBOAvailable() const;

		// True when draws use the SSBO path (capability && env override).
		bool UseSSBO() const;

		// Tracks frame use and prunes stream buffers that remain unused.
		void BeginFrame(std::uint64_t frameIndex);

		// Upload `matrices` and draw `mesh` (whole mesh when subMesh < 0)
		// instanced. The shader must be an INSTANCED variant (and an
		// INSTANCE_SSBO variant when UseSSBO()). Caller has already bound
		// the shader and per-material state.
		void DrawInstanced(const std::shared_ptr<Shader> &shader,
			const std::shared_ptr<Mesh> &mesh, int subMesh,
			const std::vector<Matrix4> &matrices);

		// Release the stream buffers. Called from Engine::Shutdown while
		// the device is still alive.
		void DeleteBuffers();

	private:

		struct StreamBuffer
		{
			const void *Source = nullptr;
			RHIBufferType Type = RHIBufferType::VERTEX;
			RHIBufferRef Buffer;
			std::vector<Matrix4> Contents;
			std::uint64_t LastUsedFrame = 0;
		};

		void EnsureStreamBuffer(RHIBufferRef &buffer, RHIBufferType type, const char *name);
		RHIBufferRef GetStreamBuffer(RHIBufferType type, const char *name,
			const std::vector<Matrix4> &matrices);

		std::vector<StreamBuffer> m_StreamBuffers;
		std::uint64_t m_FrameIndex = 0;

		// -1 = not yet probed
		mutable int m_SsboAvailable = -1;
	};
}

#endif // _FURY_INSTANCED_MESH_STREAMER_H_
