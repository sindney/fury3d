#ifndef _FURY_EDITOR_H_
#define _FURY_EDITOR_H_

#include <functional>
#include <string>
#include <vector>
#include <typeindex>

#include "Fury/Macros.h"
#include "Fury/Signal.h"

namespace sf { class Window; }

namespace fury
{
	class SceneNode;

	namespace Editor
	{
		// Struct definitions live outside the WITH_EDITOR gate so the
		// stub body in the OFF branch can return references to them.
		// Both are pure data types (no FURY_API members) so linking
		// stays clean in both build modes.
		struct SceneNodeSet
		{
			std::vector<SceneNode*> members; // anchor-first
			SceneNode* anchor = nullptr;
		};

#if WITH_EDITOR
		// ----- lifecycle ---------------------------------------------------
		void FURY_API InitializeLogSink();
		void FURY_API Initialize();

		// Drive one frame of the editor: menu bar, dockspace, registered
		// windows. Must run AFTER Gui::NewFrame and BEFORE Gui::Render.
		void FURY_API Tick();

		// Drive the editor's post-render work: the viewport-picking
		// state machine. Called from Engine.cpp once per frame, AFTER
		// the user pipeline (Pipeline::Active->Execute) has run and
		// BEFORE Gui::Render flushes ImGui draws to the back buffer.
		void FURY_API TickPostRender();

		void FURY_API Shutdown();

		// ----- selection / visibility -------------------------------------
		// Set/GetSelectedSceneNode is the legacy single-node accessor; the
		// underlying state is SceneNodeSet { members, anchor }, where anchor
		// is the selected node. Existing single-node consumers read through
		// the wrapper; multi-select mutations go through SetSelectionSet.
		FURY_API SceneNode* GetSelectedSceneNode();
		void FURY_API SetSelectedSceneNode(SceneNode* node);
		FURY_API const SceneNodeSet& GetSelectionSet();
		void FURY_API SetSelectionSet(const SceneNodeSet& set);
		void FURY_API ClearSelection();

		// ----- tree open/closed state ----------------------------------
		void FURY_API SetNodeOpen(SceneNode* node, bool open);
		bool FURY_API IsNodeOpen(SceneNode* node);

		// Open every collapsed ancestor of the picked node so its row is
		// visible after pick. Selection-only; no camera move.
		void FURY_API RevealInInspector(SceneNode* node);

		// ----- Edit-menu actions on the currently selected node -----
		void FURY_API DeleteSelectedSceneNode();
		void FURY_API DuplicateSelectedSceneNode();
		void FURY_API AddChildToSelectedSceneNode();

		// Emits exactly once per selection change.
		FURY_API std::shared_ptr<Signal<SceneNode*>> OnSelectionChanged();

		// True while the viewport-picking state machine is resolving a
		// pick (RenderRequested or AwaitingReadback). Exposed so the
		// camera-drag script can short-circuit during a pick.
		bool FURY_API IsPickInFlight();

		// True when the Viewport window is the hovered ImGui window (the
		// cursor is over the viewport, not a docked panel). The camera-drag
		// script uses this to arm over the viewport even though the
		// Viewport ImGui window sets WantCaptureMouse.
		bool FURY_API IsViewportHovered();

		// True only when the cursor is inside the Viewport window's content
		// rect -- NOT the title bar or resize borders. Use this for camera-
		// input gating (drag-to-look, WASD-to-move) so dragging the window
		// chrome doesn't also rotate the camera, and so the camera only
		// responds when the user is actually pointing at the scene.
		bool FURY_API IsViewportContentHovered();

		bool FURY_API GetViewportContentOrigin(float& x, float& y);

		bool FURY_API GetViewportContentSize(float& width, float& height);

		// ----- content browser selection --------------------------------
		// Select an asset (Mesh / Material / Texture) in the Content
		// Browser by (type, name) and scroll the grid so the matching
		// tile is visible on the next frame. This is the "jump to asset"
		// mechanism used by the Node Properties inspector's mesh /
		// material / texture rows. No-op if no asset of (type, name)
		// exists in the active scene's EntityManager.
		void FURY_API SelectAssetInBrowser(std::type_index type, const std::string& name);

		// ----- programmatic show/hide of built-in editor windows.
		// "Viewport", "Profiler", "SceneInspector", "Console",
		// "ContentBrowser", "Settings". Unknown names are silently ignored.
		void FURY_API SetWindowVisible(const char* name, bool visible);

		void FURY_API FocusConsoleInput();

		bool FURY_API GetWindowVisible(const char* name);

		// ----- gizmo controls --------------------------------------------
		// Set the active TRS gizmo mode. Valid name values: "translate",
		// "rotate", "scale". Unknown names are silently ignored. The
		// change applies on the next frame.
		void FURY_API SetGizmoMode(const char* name);

		// Set the gizmo's reference space. Valid name values: "local",
		// "world". Unknown names are silently ignored. SCALE always
		// operates in local space regardless of this setting.
		void FURY_API SetGizmoSpace(const char* name);

		void FURY_API SetSnapEnabled(bool enabled);

		FURY_API const char* GetGizmoMode();

		FURY_API const char* GetGizmoSpace();

		bool FURY_API GetSnapEnabled();

		// ----- import flags -----------------------------------------------
		// Project-supplied import flag (e.g. "auto_default_sun") backing the
		// Settings -> Import section. Editor.lua reads these in import_scene
		// to honor the user's toggle.
		void FURY_API SetImportFlag(const char* name, bool value);

		bool FURY_API GetImportFlag(const char* name, bool default_value = false);

		// ----- logging ----------------------------------------------------
		// Push a line into the Console log view. level is one of "info",
		// "warn", "error", "debug" (anything else is treated as info).
		void FURY_API Log(const char* level, const char* text);

		// ----- Lua extension hooks ----------------------------------------
		struct SceneIO
		{
			std::function<void()> on_new;
			std::function<void(const std::string&)> on_open;
			std::function<void(const std::string&)> on_import;
			std::function<void(const std::string&)> on_save;
			std::function<void(const std::string&)> on_save_as;
			std::function<std::string()> scene_dir;
		};

		void FURY_API SetSceneIO(SceneIO io);

		void FURY_API ClearSceneIO();

		// Returns the resolved scene directory: SceneIO.scene_dir() if set,
		// otherwise the absolute path to "Resource/Scene/".
		std::string FURY_API GetSceneDir();

		// Track which file the user is currently editing so File -> Save can
		// route to in-place save (native .json/.bin) or fall through to Save
		// As (non-native: .gltf/.glb/.fbx, or no path tracked).
		void FURY_API SetCurrentScene(const std::string& path, bool is_native);

		void FURY_API ClearCurrentScene();

		std::string FURY_API GetCurrentScenePath();

		// ----- scene dirty tracking --------------------------------------
		// The Scene Inspector / Node Properties can mutate the active
		// scene (add child, delete, duplicate, rename, reparent, add /
		// remove component). Each of those calls MarkSceneDirty so the
		// editor knows the on-disk scene file is out of sync. The Save
		// menu / Cmd+S handler reads IsSceneDirty to decide between
		// in-place save (native .json/.bin) and Save As (non-native
		// .fbx/.gltf -- we'd otherwise silently overwrite the imported
		// asset). ClearSceneDirty is called by the save path on success.
		void FURY_API MarkSceneDirty();

		bool FURY_API IsSceneDirty();

		void FURY_API ClearSceneDirty();

		struct TreeNode
		{
			std::string name;
			SceneNode* node = nullptr;
			std::vector<TreeNode> children;
		};

		using SceneTreeProvider = std::function<TreeNode()>;
		void FURY_API SetSceneTreeProvider(SceneTreeProvider p);
		void FURY_API ClearSceneTreeProvider();

		using CommandHandler = std::function<void(const std::string&)>;
		void FURY_API SetCommandHandler(CommandHandler h);
		void FURY_API ClearCommandHandler();

		// ----- frame selection -------------------------------------------
		// Registers a single handler invoked by FrameSelection below.
		// Passing a new handler replaces any prior; passing nullptr
		// clears it. The handler runs on the editor's tick thread. It
		// is the handler's responsibility to update whatever state the
		// active camera system reads each frame (e.g. the Lua-owned
		// cam_pos/yaw/pitch upvalues in Editor.lua); the C++ layer
		// SHALL NOT also write to the camera transform.
		void FURY_API SetFrameSelectionHandler(std::function<void(SceneNode*)> handler);

		// Invokes the registered frame-selection handler with `node`.
		// No-op if `node` is null or no handler is registered. Used by
		// the Scene Inspector's leaf-double-click path.
		void FURY_API FrameSelection(SceneNode* node);

		struct CameraControl
		{
			std::string label;
			std::string kind;          // "slider" or "checkbox"
			std::function<float()> get_f;
			std::function<void(float)> set_f;
			std::function<bool()> get_b;
			std::function<void(bool)> set_b;
			float vmin = 0.0f;
			float vmax = 1.0f;
		};

		void FURY_API SetCameraControls(std::vector<CameraControl> controls);
		void FURY_API ClearCameraControls();

		bool FURY_API GetPersistedWindowSize(int &width, int &height,
			int &posX, int &posY);

		// Records the launcher's arguments (argv[1..]) and the index of the
		// first positional argument, the startup scene, or -1.
		void FURY_API SetLaunchArguments(const std::vector<std::string> &arguments, int sceneArgIndex);

		// Saves the scene when dirty, relaunches the editor with `scenePath`
		// as its startup scene, and closes this instance.
		bool FURY_API RestartWithScene(const std::string &scenePath);

		// Editor-only GPU capture switch, persisted in imgui.ini.
		bool FURY_API GetGpuCaptureEnabled();
		void FURY_API SetGpuCaptureEnabled(bool enabled);

		// Opens the prompt that relaunches the editor through the gfxrecon wrapper.
		void FURY_API RequestCaptureRelaunch();
		bool FURY_API RelaunchWithCapture(bool saveScene, std::string &error);

		// Stores an editor setting for a console variable in the editor
		// layer files and applies it as the top editor layer.
		void FURY_API SetEditorCVarValue(const std::string &name, const std::string &value);

		// Redirects the imgui.ini path used by the early manual readers
		// above (and the s_HadIniOnStartup check). Empty resets to the
		// default "imgui.ini". The UI test host uses this to isolate runs.
		void FURY_API SetPersistedIniPath(const std::string &path);
		void FURY_API LoadStartupCVars();

		void FURY_API SetWindowForPersistence(sf::Window *window);

#else
		// Stubs so call sites compile cleanly with WITH_EDITOR=OFF. The
		// linker has nothing to resolve.
		inline void InitializeLogSink() {}
		inline void Initialize() {}
		inline void Tick() {}
		inline void TickPostRender() {}
		inline void Shutdown() {}
		inline SceneNode* GetSelectedSceneNode() { return nullptr; }
		inline void SetSelectedSceneNode(SceneNode*) {}
		inline const SceneNodeSet& GetSelectionSet() { static SceneNodeSet s; return s; }
		inline void SetSelectionSet(const SceneNodeSet&) {}
		inline void ClearSelection() {}
		inline void SetNodeOpen(SceneNode*, bool) {}
		inline bool IsNodeOpen(SceneNode*) { return true; }
		inline void RevealInInspector(SceneNode*) {}
		inline std::shared_ptr<Signal<SceneNode*>> OnSelectionChanged() { return nullptr; }
		inline void DeleteSelectedSceneNode() {}
		inline void DuplicateSelectedSceneNode() {}
		inline void AddChildToSelectedSceneNode() {}
		inline bool IsPickInFlight() { return false; }
		inline bool IsViewportHovered() { return false; }
		inline bool IsViewportContentHovered() { return false; }
		inline bool GetViewportContentOrigin(float&, float&) { return false; }
		inline void SelectAssetInBrowser(std::type_index, const std::string&) {}
		inline void SetWindowVisible(const char*, bool) {}
		inline bool GetWindowVisible(const char*) { return false; }
		inline void SetGizmoMode(const char*) {}
		inline void SetGizmoSpace(const char*) {}
		inline void SetSnapEnabled(bool) {}
		inline const char* GetGizmoMode() { return "translate"; }
		inline const char* GetGizmoSpace() { return "world"; }
		inline bool GetSnapEnabled() { return false; }
		inline void SetImportFlag(const char*, bool) {}
		inline bool GetImportFlag(const char*, bool d = false) { return d; }
		inline void Log(const char*, const char*) {}
		inline void SetCurrentScene(const std::string&, bool) {}
		inline void ClearCurrentScene() {}
		inline std::string GetCurrentScenePath() { return {}; }
		inline void MarkSceneDirty() {}
		inline bool IsSceneDirty() { return false; }
		inline void ClearSceneDirty() {}
		inline void SetFrameSelectionHandler(std::function<void(SceneNode*)>) {}
		inline void FrameSelection(SceneNode*) {}
		inline bool GetPersistedWindowSize(int &, int &, int &, int &) { return false; }
		inline void SetLaunchArguments(const std::vector<std::string> &, int) {}
		inline bool RestartWithScene(const std::string &) { return false; }
		inline bool GetGpuCaptureEnabled() { return false; }
		inline void SetGpuCaptureEnabled(bool) {}
		inline void RequestCaptureRelaunch() {}
		inline bool RelaunchWithCapture(bool, std::string &) { return false; }
		inline void SetEditorCVarValue(const std::string &, const std::string &) {}
		inline void SetPersistedIniPath(const std::string &) {}
		inline void SetWindowForPersistence(sf::Window *) {}
#endif
	}
}

#endif // _FURY_EDITOR_H_
