#ifndef _FURY_RENDER_TARGET_H_
#define _FURY_RENDER_TARGET_H_

#include <atomic>
#include <memory>
#include <mutex>

#include "Fury/Macros.h"
#include "Fury/RHI/RHIResources.h"

namespace fury
{
	class Texture;

	// A simple offscreen render target: one RGBA8 color texture + one
	// DEPTH24 depth texture attached to a dedicated render target set. Used
	// by the editor's dockable Viewport window to capture the 3D scene and
	// present it via ImGui::Image.
	//
	// Lifecycle: lazy-allocated on the first Resize() with a non-zero
	// size; recreated when the size changes. Call Release() to tear
	// down the GPU objects. Not serialized -- owned by the editor at
	// runtime.
	class FURY_API RenderTarget
	{
	public:

		typedef std::shared_ptr<RenderTarget> Ptr;

		static Ptr Create(const std::string &name);

		RenderTarget(const std::string &name);

		~RenderTarget();

		// No copy -- owns GPU resources.
		RenderTarget(const RenderTarget&) = delete;
		RenderTarget& operator=(const RenderTarget&) = delete;

		// Ensure the target set + attachments exist at the given size. Returns
		// true when the target is usable. A no-op (returns true)
		// when the size already matches. Returns false for zero/negative
		// sizes or a failed target set.
		bool Resize(int width, int height);

		// Tear down GPU objects. Safe to call multiple times.
		void Release();

		// The target set is installed on the GL thread and read from the
		// game thread (the frame packet carries the render target), so the
		// accessors are locked.
		RHIRenderTargetSetRef GetTargetSet() const;

		std::shared_ptr<Texture> GetColorTexture() const { return m_Color; }

		std::shared_ptr<Texture> GetDepthTexture() const { return m_Depth; }

		int GetWidth() const { return m_Width; }

		int GetHeight() const { return m_Height; }

		bool IsAllocated() const;

	private:

		// Installs the target set and drops the previous one.
		void SetTargetSet(RHIRenderTargetSetRef set);

		std::string m_Name;

		mutable std::mutex m_TargetSetMutex;

		RHIRenderTargetSetRef m_TargetSet;

		// True while a deferred (game-thread) target build is in flight.
		std::atomic<bool> m_TargetPending{ false };

		std::shared_ptr<Texture> m_Color;

		std::shared_ptr<Texture> m_Depth;

		int m_Width = 0;

		int m_Height = 0;
	};
}

#endif // _FURY_RENDER_TARGET_H_
