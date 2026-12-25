#include <sol/sol.hpp>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

#include <RmlUi/Lua/Lua.h>

#include "Fury/LuaBindings.h"

#include "Fury/AnimationClip.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/AnimationPlayer.h"
#include "Fury/AnimationState.h"
#include "Fury/AnimationUtil.h"
#include "Fury/Archive.h"
#include "Fury/AssetBackend.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/Camera.h"
#include "Fury/Color.h"
#include "Fury/Component.h"
#include "Fury/Console.h"
#include "Fury/ConfigLayers.h"
#include "Fury/Editor/Editor.h"
#if defined(FURY_UI_TEST_HOST)
#include "Fury/Editor/UiTestHost.h"
#endif
#include "Fury/Editor/EditorAssetWindows.h"
#include "Fury/Editor/EditorBodySetupWindow.h"
#include "Fury/Editor/EditorSkyWindow.h"
#include "Fury/Editor/EditorTerrainWindow.h"
#include "Fury/Editor/EditorConfirmDialog.h"
#include "Fury/Editor/EditorParticleWindow.h"
#include "Fury/Engine.h"
#include "Fury/Entity.h"
#include "Fury/EntityManager.h"
#include "Fury/EnumUtil.h"
#include "Fury/FbxConverter.h"
#include "Fury/FileUtil.h"
#include "Fury/GltfImporter.h"
#include "Fury/GameUI.h"
#include "Fury/PostProcessEffect.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/ProbeBakeJob.h"
#include "Fury/RenderSettings.h"

#include "Fury/Gui.h"
#include "Fury/Heightmap.h"
#include "Fury/InputUtil.h"
#include "Fury/JoyInputUtil.h"
#include "Fury/Joint.h"
#include "Fury/BodySetup.h"
#include "Fury/CharacterController.h"
#include "Fury/ClusterLodBuilder.h"
#include "Fury/ClusterLodImport.h"
#include "Fury/ClusterLodPayloadStore.h"
#include "Fury/ClusterLodSelection.h"
#include "Fury/ClusterLodValidation.h"
#include "Fury/Light.h"
#include "Fury/Log.h"
#include "Fury/MathUtil.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/ParticleRenderer.h"
#include "Fury/ParticleSystem.h"
#include "Fury/SkyAtmosphere.h"
#include "Fury/Terrain.h"
#include "Fury/MeshSimplifier.h"
#include "Fury/MeshUtil.h"
#include "Fury/OcTree.h"
#include "Fury/OceanComponent.h"
#include "Fury/BuoyancyComponent.h"
#include "Fury/OceanWaves.h"
#include "Fury/PhysicsWorld.h"
#include "Fury/Pipeline.h"
#include "Fury/PlayerController.h"
#include "Fury/DeferredPipeline.h"
#include "Fury/DdcStore.h"
#include "Fury/Quaternion.h"
#include "Fury/RenderUtil.h"
#include "Fury/RenderThread.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/Scene.h"
#include "Fury/SceneCompare.h"
#include "Fury/SceneManager.h"
#include "Fury/SceneNode.h"
#include "Fury/Serializable.h"
#include "Fury/Texture.h"
#include "Fury/Uniform.h"
#include "Fury/Transform.h"
#include "Fury/TypeComparable.h"
#include "Fury/Vector4.h"
#include "Fury/WaveSampler.h"

#if WITH_EDITOR
// nativefiledialog-extended backs the Editor.OpenDialog / Editor.SaveDialog
// Lua bindings. Lives under engine/ThirdParty/nfd as a git submodule; its
// CMake target nfd::nfd is linked into `fury` only on WITH_EDITOR=ON.
#include "nfd.h"
// ClearInputKeys after each dialog call (see the bindings below).
#include "ImGui/imgui.h"
#endif

#include <algorithm>
#include <filesystem>
#include <set>
#include <sstream>
#include <vector>

namespace fury
{
	namespace LuaBindings
	{
		// Launcher options -- populated by main.cpp before the script runs.
		// Engine.run reads these (and writes back the exit code).
		static LauncherEngineOptions *s_launcher_options = nullptr;

		void SetLauncherOptions(LauncherEngineOptions *options)
		{
			s_launcher_options = options;
		}

		// Convert a sol::function to a std::function<void()> that protects against
		// Lua errors and logs them via FURYE. Returns an empty std::function if the
		// sol::function is invalid.
		static std::function<void()> WrapVoid(sol::object obj)
		{
			if (!obj.valid() || obj.get_type() != sol::type::function)
				return {};
			sol::protected_function pf = obj.as<sol::protected_function>();
			return [pf]() {
				sol::protected_function_result r = pf();
				if (!r.valid())
				{
					sol::error err = r;
					FURYE << "Lua callback error: " << err.what();
				}
			};
		}

		static std::function<void(float)> WrapFloat(sol::object obj)
		{
			if (!obj.valid() || obj.get_type() != sol::type::function)
				return {};
			sol::protected_function pf = obj.as<sol::protected_function>();
			return [pf](float dt) {
				sol::protected_function_result r = pf(dt);
				if (!r.valid())
				{
					sol::error err = r;
					FURYE << "Lua callback error: " << err.what();
				}
			};
		}

		// Convert a document diff into the Lua array shape the round-trip
		// harness reports: one table per differing field.
		static sol::table DiffToTable(sol::state_view lua, const SceneDiff &diff)
		{
			sol::table out = lua.create_table();
			int i = 1;
			for (const auto &e : diff.entries)
			{
				out[i] = lua.create_table_with(
					"path", e.path,
					"first", e.first,
					"second", e.second,
					"firstRaw", e.firstRaw,
					"secondRaw", e.secondRaw);
				++i;
			}
			return out;
		}

		void Register(sol::state_view lua)
		{
			// RmlUi Lua plugin: registers the `rmlui` global into this state
			// so RML inline handlers, event listeners, and Lua data models
			// share it with the sol2 bindings below. Requires RmlUi core
			// (plugin registration), hence EnsureInitialized first.
			GameUI::EnsureInitialized();
			Rml::Lua::Initialise(lua.lua_state());

			// --- Vector4 -------------------------------------------------------
			// We expose .x/.y/.z/.w via property getters/setters (sol2 has
			// trouble with raw member pointers in some compiler setups; the
			// property route works on every compiler we care about).
			lua.new_usertype<Vector4>("Vector4",
				sol::call_constructor,
				sol::constructors<
					Vector4(),
					Vector4(float),
					Vector4(float, float, float),
					Vector4(float, float, float, float)>(),
				"x", sol::property([](const Vector4& v) { return v.x; }, [](Vector4& v, float f) { v.x = f; }),
				"y", sol::property([](const Vector4& v) { return v.y; }, [](Vector4& v, float f) { v.y = f; }),
				"z", sol::property([](const Vector4& v) { return v.z; }, [](Vector4& v, float f) { v.z = f; }),
				"w", sol::property([](const Vector4& v) { return v.w; }, [](Vector4& v, float f) { v.w = f; }),
				"Length", &Vector4::Length,
				"SquareLength", &Vector4::SquareLength,
				"Normalize", &Vector4::Normalize,
				"Normalized", &Vector4::Normalized,
				sol::meta_function::addition,
					[](const Vector4 &a, const Vector4 &b) { return a + b; },
				sol::meta_function::subtraction,
					[](const Vector4 &a, const Vector4 &b) { return a - b; },
				sol::meta_function::multiplication,
					[](const Vector4 &a, float s) { return a * s; },
				sol::meta_function::unary_minus,
					[](const Vector4 &a) { return -a; });
			lua["Vector4"]["XAxis"] = Vector4::XAxis;
			lua["Vector4"]["YAxis"] = Vector4::YAxis;
			lua["Vector4"]["ZAxis"] = Vector4::ZAxis;

			// --- Quaternion ----------------------------------------------------
			lua.new_usertype<Quaternion>("Quaternion",
				sol::call_constructor,
				sol::constructors<
					Quaternion(),
					Quaternion(float, float, float, float)>(),
				"x", sol::property([](const Quaternion& q) { return q.x; }, [](Quaternion& q, float f) { q.x = f; }),
				"y", sol::property([](const Quaternion& q) { return q.y; }, [](Quaternion& q, float f) { q.y = f; }),
				"z", sol::property([](const Quaternion& q) { return q.z; }, [](Quaternion& q, float f) { q.z = f; }),
				"w", sol::property([](const Quaternion& q) { return q.w; }, [](Quaternion& q, float f) { q.w = f; }),
				"Identity", &Quaternion::Identity);

			// --- MathUtil ------------------------------------------------------
			sol::table math_tbl = lua.create_named_table("MathUtil");
			math_tbl["PI"] = MathUtil::PI;
			math_tbl["HalfPI"] = MathUtil::HalfPI;
			math_tbl["DegToRad"] = MathUtil::DegToRad;
			math_tbl["RadToDeg"] = MathUtil::RadToDeg;
			math_tbl["DegreeToRadian"] = &MathUtil::DegreeToRadian;
			math_tbl["RadianToDegree"] = &MathUtil::RadianToDegree;
			math_tbl["EulerRadToQuat"] = sol::overload(
				static_cast<Quaternion(*)(Vector4)>(&MathUtil::EulerRadToQuat),
				static_cast<Quaternion(*)(float, float, float)>(&MathUtil::EulerRadToQuat));
			math_tbl["QuatToEulerRad"] = static_cast<Vector4(*)(Quaternion)>(&MathUtil::QuatToEulerRad);

			// --- LogLevel ------------------------------------------------------
			lua.new_enum<LogLevel>("LogLevel", {
				{ "EROR", LogLevel::EROR },
				{ "WARN", LogLevel::WARN },
				{ "INFO", LogLevel::INFO },
				{ "DBUG", LogLevel::DBUG }});

			// --- Log -----------------------------------------------------------
			// Level + name helpers so scripts (and the editor dropdown) can read
			// the current level and change it without poking at the engine core.
			lua.new_usertype<Log<0>>("Log",
				sol::no_constructor,
				"SetLevel", &Log<0>::SetLevel,
				"GetLevel", []() { return Log<0>::Instance()->GetLevel(); },
				"Name",     []() {
					switch (Log<0>::Instance()->GetLevel())
					{
					case LogLevel::EROR: return std::string("EROR");
					case LogLevel::WARN: return std::string("WARN");
					case LogLevel::INFO: return std::string("INFO");
					case LogLevel::DBUG: return std::string("DBUG");
					}
					return std::string("?");
				},
				// Level, message. Routing follows FURY_LOG level gating:
				// DBUG below default, INFO above. Silently no-ops when
				// the level is below the current threshold so callers
				// don't have to gate themselves.
				"Print", [](int level, const std::string &msg) {
					if (auto log = Log<0>::Instance()) {
						Record r(static_cast<LogLevel>(level),
							FURY_FUNC_NAME, "", 0);
						r << msg;
						*log += r;
					}
				});
			lua["LogInstance"] = []() { return Log<0>::Instance(); };
			lua["LogDBUG"] = [](const std::string &msg) {
				if (auto log = Log<0>::Instance()) {
					Record r(LogLevel::DBUG, FURY_FUNC_NAME, "", 0);
					r << msg;
					*log += r;
				}
			};
			lua["LogINFO"] = [](const std::string &msg) {
				if (auto log = Log<0>::Instance()) {
					Record r(LogLevel::INFO, FURY_FUNC_NAME, "", 0);
					r << msg;
					*log += r;
				}
			};
			lua["LogWARN"] = [](const std::string &msg) {
				if (auto log = Log<0>::Instance()) {
					Record r(LogLevel::WARN, FURY_FUNC_NAME, "", 0);
					r << msg;
					*log += r;
				}
			};
			lua["LogEROR"] = [](const std::string &msg) {
				if (auto log = Log<0>::Instance()) {
					Record r(LogLevel::EROR, FURY_FUNC_NAME, "", 0);
					r << msg;
					*log += r;
				}
			};

			// --- SceneManager (base) ------------------------------------------
			lua.new_usertype<SceneManager>("SceneManager",
				sol::no_constructor,  // abstract; produced via OcTree::Create
				"AddSceneNodeRecursively", &SceneManager::AddSceneNodeRecursively);

			// --- Serializable (base -- needed so FileUtil::Load* can accept Scene/Pipeline) -
			lua.new_usertype<Serializable>("Serializable",
				sol::no_constructor);

			// --- Entity (base for Scene, Pipeline) ----------------------------
			lua.new_usertype<Entity>("Entity",
				sol::no_constructor,
				sol::base_classes, sol::bases<Serializable>());

			// --- OcTree --------------------------------------------------------
			// Static-cast all three overloads to function pointers. With
			// the lambda form, sol2 returns a raw `std::shared_ptr<OcTree>`
			// from the lambda's auto-deduced return type and never registers
			// the upcast registry that lets `sol::bases<SceneManager>` map
			// `shared_ptr<OcTree>` -> `shared_ptr<SceneManager>` -- Scene.Create
			// then rejects the userdata with "unrecognized userdata".
			lua.new_usertype<OcTree>("OcTree",
				sol::no_constructor,
				sol::base_classes, sol::bases<SceneManager>(),
				"Create", sol::overload(
					static_cast<OcTree::Ptr(*)()>(&OcTree::Create),
					static_cast<OcTree::Ptr(*)(unsigned int)>(&OcTree::Create),
					static_cast<OcTree::Ptr(*)(Vector4, Vector4, unsigned int)>(&OcTree::Create)
				));

			// --- Scene ---------------------------------------------------------
			// Wrap `Create` so the third argument is taken as the concrete
			// `OcTree::Ptr` (the only `SceneManager` derivative lua ever
			// holds) and explicitly upcast in C++. Going through
			// `&Scene::Create` directly relies on sol2's
			// `sol::bases<SceneManager>` upcast registry to translate the
			// OcTree userdata into a `shared_ptr<SceneManager>` -- which
			// fails at runtime with "unrecognized userdata" against the
			// vendored sol2 we ship. The explicit upcast restores the
			// `Scene.Create(name, dir, octree)` call shape lua expects.
			lua.new_usertype<Scene>("Scene",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"Create", sol::overload(
					[](const std::string &name, const std::string &dir) {
						return Scene::Create(name, dir);
					},
					[](const std::string &name, const std::string &dir, OcTree::Ptr octree) {
						return Scene::Create(name, dir, std::static_pointer_cast<SceneManager>(octree));
					}),
				"Clear", &Scene::Clear,
				"GetRootNode", &Scene::GetRootNode,
				"GetSceneManager", &Scene::GetSceneManager,
				"GetEntityManager", &Scene::GetEntityManager,
				// Register a script-created Material so it saves with the
				// scene (imports register their own; without this a
				// Material.Create'd material is GC'd and missing on reload).
				"AddMaterial", [](Scene &s, const Material::Ptr &m) {
					if (auto em = s.GetEntityManager()) return em->Add(m);
					return false;
				},
				"AddMesh", [](Scene &s, const Mesh::Ptr &m) {
					if (auto em = s.GetEntityManager()) return em->Add(m);
					return false;
				},
				"AddTexture", [](Scene &s, const Texture::Ptr &t) {
					if (auto em = s.GetEntityManager()) return em->Add(t);
					return false;
				},
				"AddAnimationClip", [](Scene &s, const AnimationClip::Ptr &c) {
					if (auto em = s.GetEntityManager()) return em->Add(c);
					return false;
				},
				// Name lookup for particle system assets -- smoke tests and
				// automation assert against these (there is no generic
				// EntityManager.Get exposed to Lua).
				"GetParticleSystem", [](Scene &s, const std::string &name) -> ParticleSystem::Ptr {
					if (auto em = s.GetEntityManager()) return em->Get<ParticleSystem>(name);
					return nullptr;
				},
				// Name lookup for texture assets - lets setup scripts
				// retarget broken texture paths (e.g. imports merged into a
				// scene with a different working dir) before saving.
				"GetTexture", [](Scene &s, const std::string &name) -> Texture::Ptr {
					if (auto em = s.GetEntityManager()) return em->Get<Texture>(name);
					return nullptr;
				},
				"GetMesh", [](Scene &s, const std::string &name) -> Mesh::Ptr {
					if (auto em = s.GetEntityManager()) return em->Get<Mesh>(name);
					return nullptr;
				},
				// Name lookup for OceanWaves assets - the asset-flow test
				// asserts MergeInto transfers them (editor open-scene path).
				"GetOceanWaves", [](Scene &s, const std::string &name) -> std::shared_ptr<OceanWaves> {
					if (auto em = s.GetEntityManager()) return em->Get<OceanWaves>(name);
					return nullptr;
				},
				"GetProbeVolumeAsset", [](Scene &s, const std::string &name) -> std::shared_ptr<ProbeVolumeAsset> {
					if (auto em = s.GetEntityManager()) return em->Get<ProbeVolumeAsset>(name);
					return nullptr;
				},
				"AddParticleSystem", [](Scene &s, const ParticleSystem::Ptr &p) {
					if (auto em = s.GetEntityManager()) return em->Add(p);
					return false;
				},
				"GetRenderSettings", &Scene::GetRenderSettings,
				// Scene config: the console variable values saved beside
				// the scene document.
				"GetConfig", [](Scene &s, const std::string &name, sol::this_state ts) -> sol::object {
					std::string value;
					if (!s.GetConfig(name, value)) return sol::nil;
					return sol::make_object(sol::state_view(ts), value);
				},
				"SetConfig", [](Scene &s, const std::string &name, const std::string &value) {
					std::string error;
					const bool ok = s.SetConfig(name, value, error);
					return std::make_tuple(ok, error);
				},
				"GetConfigNames", [](Scene &s, sol::this_state ts) {
					sol::state_view sv(ts);
					sol::table out = sv.create_table();
					int index = 1;
					for (const std::string &name : s.GetConfigNames()) out[index++] = name;
					return out;
				},
				"AdoptConfig", [](Scene &s, const Scene::Ptr &other) {
					if (other) s.AdoptConfig(*other);
				},
				"GetWorkingDir", &Scene::GetWorkingDir,
				"SetWorkingDir", &Scene::SetWorkingDir,
				// Per-scene physics block: writing gravity marks the block
				// for serialization and applies it to the live PhysicsWorld.
				"GetPhysicsGravity", &Scene::GetPhysicsGravity,
				"SetPhysicsGravity", &Scene::SetPhysicsGravity,
				"HasPhysicsSettings", &Scene::HasPhysicsSettings,
				// Union of every mesh-bearing node's world AABB -- the
				// editor's import unit-scale detection reads this. Returns
				// `min, max` (Vector4) or nil when the scene has no finite
				// mesh bounds (empty / lights-only).
				"ComputeWorldAABB", [](Scene &self, sol::this_state ts) {
					sol::state_view lua(ts);
					auto none = std::make_tuple(sol::make_object(lua, sol::nil),
												sol::make_object(lua, sol::nil));
					auto root = self.GetRootNode();
					if (!root) return none;
					BoxBounds total(true);
					bool any = false;
					std::function<void(const SceneNode::Ptr &)> walk =
						[&](const SceneNode::Ptr &n) {
							if (!n) return;
							if (n->GetComponent<MeshRender>()) {
								BoxBounds wb = n->GetWorldAABB();
								if (!wb.GetInfinite()) {
									total.Encapsulate(wb);
									any = true;
								}
							}
							for (unsigned int i = 0; i < n->GetChildCount(); ++i)
								walk(n->GetChildAt(i));
						};
					walk(root);
					if (!any) return none;
					return std::make_tuple(sol::make_object(lua, total.GetMin()),
										   sol::make_object(lua, total.GetMax()));
				});
			// Scene::Active static property -- same convention as Pipeline.Active.
			lua["Scene"]["GetActive"] = []() -> Scene::Ptr { return Scene::Active; };
			lua["Scene"]["SetActive"] = [](Scene::Ptr p) {
				Scene::Active = p;
				Scene::ApplyConfigLayers(p);
			};
			// Convenience alias: matches the existing
			// `Scene.SetActive(scene)` style and the FileUtil SaveByExtension
			// Lua entry point that callers use right after mutation.
			lua["Scene"]["SaveActive"] = [](const std::string &path) -> bool {
				return Scene::Active && FileUtil::SaveByExtension(Scene::Active, path);
			};
			// LoadActive replaces the active scene with the contents
			// of `path` (.json / .bin). Returns false on failure.
			lua["Scene"]["LoadActive"] = [](const std::string &path) -> bool {
				if (!Scene::Active) return false;
				if (!FileUtil::LoadByExtension(Scene::Active, path)) return false;
				Scene::ApplyConfigLayers(Scene::Active);
				return true;
			};
			// The variables of a scene's sibling config, without loading
			// the scene; empty when the scene has no config file.
			lua["Scene"]["ReadConfig"] = [lua_state = lua.lua_state()](const std::string &path) {
				sol::state_view sv(lua_state);
				sol::table out = sv.create_table();
				for (const auto &pair : Scene::ReadConfigFile(path)) out[pair.first] = pair.second;
				return out;
			};
			lua["Scene"]["SaveConfig"] = []() {
				if (!Scene::Active) return std::make_tuple(false, std::string("no active scene"));
				std::string error;
				const bool ok = Scene::Active->SaveConfig(error);
				return std::make_tuple(ok, error);
			};

			// Saved-document comparison for the round-trip harness: a
			// structured diff of two documents, and the live scene's
			// structural counts.
			lua["Scene"]["DiffPersistentState"] = [](const std::string &first,
				const std::string &second, sol::this_state ts) -> sol::table {
				sol::state_view lua(ts);
				return DiffToTable(lua, SceneCompare::DiffJson(first, second));
			};
			lua["Scene"]["GetStateCounts"] = [](const Scene::Ptr &s, sol::this_state ts) -> sol::table {
				sol::state_view lua(ts);
				const SceneCounts c = SceneCompare::Counts(s);
				return lua.create_table_with(
					"nodes", c.nodes,
					"meshes_static", c.meshes_static,
					"meshes_skinned", c.meshes_skinned,
					"meshes_total", c.meshes_total,
					"submeshes", c.submeshes,
					"vertices", c.vertices,
					"triangles", c.triangles,
					"materials", c.materials,
					"textures", c.textures,
					"animations", c.animations,
					"joints", c.joints,
					"particle_systems", c.particle_systems,
					"particle_renderers", c.particle_renderers);
			};
			lua["Scene"]["CollectCookReferences"] = [](const Scene::Ptr &s, sol::this_state ts) -> sol::table {
				sol::state_view lua(ts);
				sol::table out = lua.create_table();
				if (!s) return out;
				CookArchive ar;
				ar.SetContext(s, s->GetEntityManager());
				s->Serialize(ar);
				if (!ar.IsValid())
					luaL_error(lua.lua_state(), "cook archive failed at %s: %s",
						ar.GetErrorPath().c_str(), ar.GetError().c_str());
				int i = 1;
				for (const auto &ref : ar.GetReferences())
				{
					out[i++] = lua.create_table_with(
						"type", ref.Type.name(),
						"identity", ref.Identity == ResourceIdentity::Path ? "path" : "name",
						"value", ref.Value);
				}
				return out;
			};

			// Iteration helpers -- wrap the existing EntityManager::ForEach<T>
			// and add a recursive node walk. A non-nil return from the Lua
			// callback short-circuits (matches EntityManager::ForEach's
			// convention). `Scene.ForEachNode` walks pre-order from the root
			// so a parent's name always appears before its children's.
			//
			// Return semantics: the C++ EntityManager::ForEach takes a
			// `std::function<bool(...)>` -- return `false` from the closure
			// to break out of the loop. We map the Lua side as follows:
			//   nil / no return value   -> continue iterating
			//   anything else (true, a  -> short-circuit (stop iterating)
			//     table, etc.)
			// This matches the spec ("A non-nil return from fn SHALL
			// short-circuit the iteration") and the EntityManager convention.
			lua["Scene"]["ForEachMesh"] = sol::overload(
				[](Scene &s, sol::function fn) {
					auto em = s.GetEntityManager();
					if (!em) return;
					em->ForEach<Mesh>([&fn](const Mesh::Ptr &m) -> bool {
						sol::protected_function pf = fn;
						sol::protected_function_result r = pf(m);
						if (!r.valid()) return true;
						// No return value (return_count == 0) or a nil
						// return -> keep iterating. Any other return ->
						// short-circuit (matches the spec's
						// "non-nil return short-circuits" rule).
						if (r.return_count() == 0) return true;
						sol::object obj = r;
						return obj.get_type() == sol::type::lua_nil;
					});
				},
				[](Scene &s, sol::protected_function fn) {
					auto em = s.GetEntityManager();
					if (!em) return;
					em->ForEach<Mesh>([&fn](const Mesh::Ptr &m) -> bool {
						sol::protected_function_result r = fn(m);
						if (!r.valid()) return true;
						if (r.return_count() == 0) return true;
						sol::object obj = r;
						return obj.get_type() == sol::type::lua_nil;
					});
				});
		lua["Scene"]["ForEachMaterial"] = sol::overload(
			[](Scene &s, sol::function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<Material>([&fn](const Material::Ptr &m) -> bool {
					sol::protected_function pf = fn;
					sol::protected_function_result r = pf(m);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			},
			[](Scene &s, sol::protected_function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<Material>([&fn](const Material::Ptr &m) -> bool {
					sol::protected_function_result r = fn(m);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			});
		lua["Scene"]["ForEachTexture"] = sol::overload(
			[](Scene &s, sol::function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<Texture>([&fn](const Texture::Ptr &t) -> bool {
					sol::protected_function pf = fn;
					sol::protected_function_result r = pf(t);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			},
			[](Scene &s, sol::protected_function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<Texture>([&fn](const Texture::Ptr &t) -> bool {
					sol::protected_function_result r = fn(t);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			});
		lua["Scene"]["ForEachAnimationClip"] = sol::overload(
			[](Scene &s, sol::function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<AnimationClip>([&fn](const std::shared_ptr<AnimationClip> &c) -> bool {
					sol::protected_function pf = fn;
					sol::protected_function_result r = pf(c);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			},
			[](Scene &s, sol::protected_function fn) {
				auto em = s.GetEntityManager();
				if (!em) return;
				em->ForEach<AnimationClip>([&fn](const std::shared_ptr<AnimationClip> &c) -> bool {
					sol::protected_function_result r = fn(c);
					if (!r.valid()) return true;
					if (r.return_count() == 0) return true;
					sol::object obj = r;
					return obj.get_type() == sol::type::lua_nil;
				});
			});
			lua["Scene"]["ForEachNode"] = sol::overload(
				[](Scene &s, sol::function fn) {
					std::function<void(const std::shared_ptr<SceneNode>&)> walk =
						[&](const std::shared_ptr<SceneNode> &node) {
							if (!node) return;
							sol::protected_function pf = fn;
							sol::protected_function_result r = pf(node);
							if (r.valid() && r.return_count() > 0) {
								sol::object obj = r;
								// Non-nil return -> short-circuit this subtree.
								if (obj.get_type() != sol::type::lua_nil)
									return;
							}
							for (unsigned int i = 0; i < node->GetChildCount(); ++i)
								walk(node->GetChildAt(i));
						};
					walk(s.GetRootNode());
				},
				[](Scene &s, sol::protected_function fn) {
					std::function<void(const std::shared_ptr<SceneNode>&)> walk =
						[&](const std::shared_ptr<SceneNode> &node) {
							if (!node) return;
							sol::protected_function_result r = fn(node);
							if (r.valid() && r.return_count() > 0) {
								sol::object obj = r;
								// Non-nil return -> short-circuit this subtree.
								if (obj.get_type() != sol::type::lua_nil)
									return;
							}
							for (unsigned int i = 0; i < node->GetChildCount(); ++i)
								walk(node->GetChildAt(i));
						};
					walk(s.GetRootNode());
				});

			// --- Component (base) ---------------------------------------------
			lua.new_usertype<Component>("Component",
				sol::no_constructor,
				sol::base_classes, sol::bases<Serializable>());

			// --- Transform -----------------------------------------------------
			lua.new_usertype<Transform>("Transform",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", sol::overload(
					static_cast<Transform::Ptr(*)()>(&Transform::Create),
					static_cast<Transform::Ptr(*)(Vector4, Quaternion, Vector4)>(&Transform::Create)));

			// --- Camera --------------------------------------------------------
			lua.new_usertype<Camera>("Camera",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &Camera::Create,
				"PerspectiveFov", &Camera::PerspectiveFov,
				"SetFov", &Camera::SetFov,
				"GetFov", &Camera::GetFov,
				"SetAspect", &Camera::SetAspect,
				"GetNear", &Camera::GetNear,
				"GetFar", &Camera::GetFar,
				"GetShadowFar", &Camera::GetShadowFar,
				"SetShadowFar", &Camera::SetShadowFar,
				"GetCsmSplitBlend", &Camera::GetCsmSplitBlend,
				"SetCsmSplitBlend", &Camera::SetCsmSplitBlend,
				"SetShadowBounds", &Camera::SetShadowBounds);

			// --- Color ---------------------------------------------------------
			lua.new_usertype<Color>("Color",
				sol::call_constructor,
				sol::constructors<Color(float, float, float, float)>(),
				"r", sol::property([](const Color& c) { return c.r; }, [](Color& c, float f) { c.r = f; }),
				"g", sol::property([](const Color& c) { return c.g; }, [](Color& c, float f) { c.g = f; }),
				"b", sol::property([](const Color& c) { return c.b; }, [](Color& c, float f) { c.b = f; }),
				"a", sol::property([](const Color& c) { return c.a; }, [](Color& c, float f) { c.a = f; }),
				"Lerp", &Color::Lerp);

			// --- LightType + Light --------------------------------------------
			// LightType enum exposed as a plain Lua table so scripts can write
			// `light:SetType(LightType.DIRECTIONAL)`.
			sol::table light_type_tbl = lua.create_named_table("LightType");
			light_type_tbl["DIRECTIONAL"] = static_cast<int>(LightType::DIRECTIONAL);
			light_type_tbl["POINT"]       = static_cast<int>(LightType::POINT);
			light_type_tbl["SPOT"]        = static_cast<int>(LightType::SPOT);

			lua.new_usertype<Light>("Light",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &Light::Create,
				"GetType",      &Light::GetType,
				"SetType",      [](Light &l, int t) { l.SetType(static_cast<LightType>(t)); },
				"GetColor",     &Light::GetColor,
				"SetColor",     &Light::SetColor,
				"GetIntensity", &Light::GetIntensity,
				"SetIntensity", &Light::SetIntensity,
				"GetRadius",    &Light::GetRadius,
				"SetRadius",    &Light::SetRadius,
				"SetCastShadows", &Light::SetCastShadows,
				"GetCastShadows", &Light::GetCastShadows,
				"GetCullDistance", &Light::GetCullDistance,
				"SetCullDistance", &Light::SetCullDistance,
				"CalculateAABB",  &Light::CalculateAABB);

			// --- SkyAtmosphere ----------------------------------------------
			lua.new_usertype<SkyAtmosphere>("SkyAtmosphere",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &SkyAtmosphere::Create,
				"GetEnabled", &SkyAtmosphere::GetEnabled,
				"SetEnabled", &SkyAtmosphere::SetEnabled,
				"GetTimeHours", &SkyAtmosphere::GetTimeHours,
				"SetTimeHours", &SkyAtmosphere::SetTimeHours,
				"GetDayLengthMinutes", &SkyAtmosphere::GetDayLengthMinutes,
				"SetDayLengthMinutes", &SkyAtmosphere::SetDayLengthMinutes,
				"GetAutoAdvance", &SkyAtmosphere::GetAutoAdvance,
				"SetAutoAdvance", &SkyAtmosphere::SetAutoAdvance,
				"GetSunFromTod", &SkyAtmosphere::GetSunFromTod,
				"SetSunFromTod", &SkyAtmosphere::SetSunFromTod,
				"GetSunLightName", &SkyAtmosphere::GetSunLightName,
				"SetSunLightName", &SkyAtmosphere::SetSunLightName,
				"GetCloudsEnabled", &SkyAtmosphere::GetCloudsEnabled,
				"SetCloudsEnabled", &SkyAtmosphere::SetCloudsEnabled,
				"GetCloudCoverage", &SkyAtmosphere::GetCloudCoverage,
				"SetCloudCoverage", &SkyAtmosphere::SetCloudCoverage,
				"GetCloudAltitudeKm", &SkyAtmosphere::GetCloudAltitudeKm,
				"SetCloudAltitudeKm", &SkyAtmosphere::SetCloudAltitudeKm,
				"GetCloudThicknessKm", &SkyAtmosphere::GetCloudThicknessKm,
				"SetCloudThicknessKm", &SkyAtmosphere::SetCloudThicknessKm,
				"GetCloudScale", &SkyAtmosphere::GetCloudScale,
				"SetCloudScale", &SkyAtmosphere::SetCloudScale,
				"GetCloudWindSpeed", &SkyAtmosphere::GetCloudWindSpeed,
				"SetCloudWindSpeed", &SkyAtmosphere::SetCloudWindSpeed,
				"GetCloudDensity", &SkyAtmosphere::GetCloudDensity,
				"SetCloudDensity", &SkyAtmosphere::SetCloudDensity,
				"GetCloudFadeKm", &SkyAtmosphere::GetCloudFadeKm,
				"SetCloudFadeKm", &SkyAtmosphere::SetCloudFadeKm,
				"GetCloudTypeBias", &SkyAtmosphere::GetCloudTypeBias,
				"SetCloudTypeBias", &SkyAtmosphere::SetCloudTypeBias,
				"GetCloudDetailScale", &SkyAtmosphere::GetCloudDetailScale,
				"SetCloudDetailScale", &SkyAtmosphere::SetCloudDetailScale,
				"GetCloudErosion", &SkyAtmosphere::GetCloudErosion,
				"SetCloudErosion", &SkyAtmosphere::SetCloudErosion,
				"GetCloudPowder", &SkyAtmosphere::GetCloudPowder,
				"SetCloudPowder", &SkyAtmosphere::SetCloudPowder,
				"GetCloudHgG", &SkyAtmosphere::GetCloudHgG,
				"SetCloudHgG", &SkyAtmosphere::SetCloudHgG,
				"GetCloudHgGFwd", &SkyAtmosphere::GetCloudHgGFwd,
				"SetCloudHgGFwd", &SkyAtmosphere::SetCloudHgGFwd,
				"GetCloudHgBlend", &SkyAtmosphere::GetCloudHgBlend,
				"SetCloudHgBlend", &SkyAtmosphere::SetCloudHgBlend,
				"GetCloudAmbientScale", &SkyAtmosphere::GetCloudAmbientScale,
				"SetCloudAmbientScale", &SkyAtmosphere::SetCloudAmbientScale,
				"GetCloudQuality", &SkyAtmosphere::GetCloudQuality,
				"SetCloudQuality", &SkyAtmosphere::SetCloudQuality,
				"GetCloudDebugMode", &SkyAtmosphere::GetCloudDebugMode,
				"SetCloudDebugMode", &SkyAtmosphere::SetCloudDebugMode,
				"GetCloudWeatherBias", &SkyAtmosphere::GetCloudWeatherBias,
				"SetCloudWeatherBias", &SkyAtmosphere::SetCloudWeatherBias,
				"GetCloudWeatherTypeContrast", &SkyAtmosphere::GetCloudWeatherTypeContrast,
				"SetCloudWeatherTypeContrast", &SkyAtmosphere::SetCloudWeatherTypeContrast,
				"GetCirrusEnabled", &SkyAtmosphere::GetCirrusEnabled,
				"SetCirrusEnabled", &SkyAtmosphere::SetCirrusEnabled,
				"GetCirrusCoverage", &SkyAtmosphere::GetCirrusCoverage,
				"SetCirrusCoverage", &SkyAtmosphere::SetCirrusCoverage,
				"GetCirrusAltKm", &SkyAtmosphere::GetCirrusAltKm,
				"SetCirrusAltKm", &SkyAtmosphere::SetCirrusAltKm,
				"GetCirrusScale", &SkyAtmosphere::GetCirrusScale,
				"SetCirrusScale", &SkyAtmosphere::SetCirrusScale,
				"GetCirrusDensity", &SkyAtmosphere::GetCirrusDensity,
				"SetCirrusDensity", &SkyAtmosphere::SetCirrusDensity,
				"SetRayleighScattering", &SkyAtmosphere::SetRayleighScattering,
				"SetMieScattering", &SkyAtmosphere::SetMieScattering,
				"SetMieG", &SkyAtmosphere::SetMieG,
				"SetGroundAlbedo", &SkyAtmosphere::SetGroundAlbedo,
				"SetSunIntensity", &SkyAtmosphere::SetSunIntensity,
				"SetMoonTexturePath", &SkyAtmosphere::SetMoonTexturePath,
				"SetCloudNoisePath", &SkyAtmosphere::SetCloudNoisePath,
				"SetSunAngularRadius", &SkyAtmosphere::SetSunAngularRadius,
				"SetSunDiscIntensity", &SkyAtmosphere::SetSunDiscIntensity,
				"SetMoonIntensity", &SkyAtmosphere::SetMoonIntensity,
				"SetMoonAngularRadius", &SkyAtmosphere::SetMoonAngularRadius,
				"GetSunDirection", &SkyAtmosphere::GetSunDirection,
				"GetDaylight", &SkyAtmosphere::GetDaylight,
				"GetAmbientSHGenerationCount", &SkyAtmosphere::GetAmbientSHGenerationCount);

			// --- Terrain ---------------------------------------------------
			lua.new_usertype<Terrain>("Terrain",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &Terrain::Create,
				"GetHeightmapName", &Terrain::GetHeightmapName,
				"SetHeightmapName", &Terrain::SetHeightmapName,
				"GetHeightmapPath", &Terrain::GetHeightmapPath,
				"SetHeightmapPath", &Terrain::SetHeightmapPath,
				"GetSplatmapPath", &Terrain::GetSplatmapPath,
				"SetSplatmapPath", &Terrain::SetSplatmapPath,
				"GetChunkCount", &Terrain::GetChunkCount,
				"SetChunkCount", &Terrain::SetChunkCount,
				"GetLodCount", &Terrain::GetLodCount,
				"SetLodCount", &Terrain::SetLodCount,
				"SetLayer", [](Terrain &t, int index, const std::string &name,
					const std::string &texture, float tiling) {
					Terrain::Layer layer;
					layer.Name = name;
					layer.TexturePath = texture;
					layer.TilingCm = tiling;
					t.SetLayer(index, layer);
				},
				"Rebuild", &Terrain::Rebuild,
				"GetHeight", &Terrain::GetHeight,
				"HasHeights", &Terrain::HasHeights);

			// --- Heightmap (asset) -------------------------------------------
			lua.new_usertype<Heightmap>("Heightmap",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"Create", &Heightmap::Create,
				"GetName", &Heightmap::GetName,
				"GetFilePath", &Heightmap::GetFilePath,
				"SetFilePath", &Heightmap::SetFilePath,
				"LoadHeights", &Heightmap::LoadHeights,
				"HasHeights", &Heightmap::HasHeights,
				"GetResolution", &Heightmap::GetResolution,
				"GetWorldSizeX", &Heightmap::GetWorldSizeX,
				"GetWorldSizeZ", &Heightmap::GetWorldSizeZ,
				"GetHeightScale", &Heightmap::GetHeightScale,
				"GetHeightBase", &Heightmap::GetHeightBase);

			lua.new_usertype<ProbeVolumeAsset>("ProbeVolumeAsset",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"Create", &ProbeVolumeAsset::Create,
				"Resolve", &ProbeVolumeAsset::Resolve,
				"GetPath", &ProbeVolumeAsset::GetPath,
				"Load", &ProbeVolumeAsset::Load,
				"IsValid", &ProbeVolumeAsset::IsValid,
				"GetStatus", &ProbeVolumeAsset::GetStatus,
				"GetContentHash", &ProbeVolumeAsset::GetContentHash,
				"GetBrickCount", [](const ProbeVolumeAsset &asset) { return asset.GetData().Placement.Bricks.size(); },
				"GetProbeCount", [](const ProbeVolumeAsset &asset) { return asset.GetData().Placement.UniqueProbes.size(); },
				"GetInvalidProbeCount", [](const ProbeVolumeAsset &asset) { return asset.GetData().InvalidProbeCount; },
				"GetStaticSHValue", [](const ProbeVolumeAsset &asset, std::size_t probe, std::size_t channel) {
					if (probe >= asset.GetData().StaticSH.size() || channel >= 27)
						return 0.0f;
					const Vector4 &value = asset.GetData().StaticSH[probe].Coefficients[channel / 3];
					return channel % 3 == 0 ? value.x : (channel % 3 == 1 ? value.y : value.z);
				});

			lua.new_usertype<AdaptiveProbeVolume>("AdaptiveProbeVolume",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &AdaptiveProbeVolume::Create,
				"GetEnabled", &AdaptiveProbeVolume::GetEnabled,
				"SetEnabled", &AdaptiveProbeVolume::SetEnabled,
				"SetBounds", [](AdaptiveProbeVolume &volume, const Vector4 &min, const Vector4 &max) {
					volume.SetBounds(BoxBounds(min, max));
				},
				"GetBoundsMin", [](const AdaptiveProbeVolume &volume) { return volume.GetBounds().GetMin(); },
				"GetBoundsMax", [](const AdaptiveProbeVolume &volume) { return volume.GetBounds().GetMax(); },
				"GetOverlapPriority", &AdaptiveProbeVolume::GetOverlapPriority,
				"SetOverlapPriority", &AdaptiveProbeVolume::SetOverlapPriority,
				"GetMinSpacing", &AdaptiveProbeVolume::GetMinSpacing,
				"SetMinSpacing", &AdaptiveProbeVolume::SetMinSpacing,
				"GetMaxSpacing", &AdaptiveProbeVolume::GetMaxSpacing,
				"SetMaxSpacing", &AdaptiveProbeVolume::SetMaxSpacing,
				"GetSamples", &AdaptiveProbeVolume::GetSamples,
				"SetSamples", &AdaptiveProbeVolume::SetSamples,
				"GetBounces", &AdaptiveProbeVolume::GetBounces,
				"SetBounces", &AdaptiveProbeVolume::SetBounces,
				"GetDilationIterations", &AdaptiveProbeVolume::GetDilationIterations,
				"SetDilationIterations", &AdaptiveProbeVolume::SetDilationIterations,
				"GetNormalBias", &AdaptiveProbeVolume::GetNormalBias,
				"SetNormalBias", &AdaptiveProbeVolume::SetNormalBias,
				"GetSkyOcclusion", &AdaptiveProbeVolume::GetSkyOcclusion,
				"SetSkyOcclusion", &AdaptiveProbeVolume::SetSkyOcclusion,
				"GetAssetPath", &AdaptiveProbeVolume::GetAssetPath,
				"SetAssetPath", &AdaptiveProbeVolume::SetAssetPath,
				"GetAsset", &AdaptiveProbeVolume::GetAsset,
				"GetRuntimeStatus", &AdaptiveProbeVolume::GetRuntimeStatus,
				"GetStaleMask", &AdaptiveProbeVolume::GetStaleMask,
				"GetDebugMode", &AdaptiveProbeVolume::GetDebugMode,
				"SetDebugMode", &AdaptiveProbeVolume::SetDebugMode);

#if !PLATFORM_EMSCRIPTEN
			sol::table probeBaker = lua.create_named_table("ProbeBaker");
			auto statisticsTable = [](sol::this_state state, const ProbeBakeStatistics &stats) {
				sol::state_view lua(state);
				sol::table out = lua.create_table();
				out["bricks"] = stats.BrickCount;
				out["probes"] = stats.ProbeCount;
				out["invalid"] = stats.InvalidProbeCount;
				out["atlas_bytes"] = stats.AtlasBytes;
				out["indirection_bytes"] = stats.IndirectionBytes;
				out["elapsed_seconds"] = stats.ElapsedSeconds;
				out["hash"] = stats.ContentHash;
				out["output"] = stats.OutputPath;
				return out;
			};
			lua.new_usertype<ProbeBakeJob>("ProbeBakeJob",
				sol::no_constructor,
				"Cancel", &ProbeBakeJob::Cancel,
				"Wait", &ProbeBakeJob::Wait,
				"Integrate", &ProbeBakeJob::Integrate,
				"GetState", &ProbeBakeJob::GetState,
				"GetProgress", &ProbeBakeJob::GetProgress,
				"GetElapsedSeconds", &ProbeBakeJob::GetElapsedSeconds,
				"GetError", &ProbeBakeJob::GetError,
				"GetStatistics", [statisticsTable](ProbeBakeJob &job, sol::this_state state) {
					return statisticsTable(state, job.GetStatistics());
				});
			probeBaker["Start"] = [](AdaptiveProbeVolume::Ptr volume, int samples, int bounces,
				unsigned int jobs, const std::string &output) -> ProbeBakeJob::Ptr {
				auto job = ProbeBakeJob::Create();
				ProbeBakeOptions options;
				options.Samples = samples;
				options.Bounces = bounces;
				options.Jobs = jobs;
				options.OutputPath = output;
				if (Scene::Active == nullptr || !job->Prepare(Scene::Active, volume, options) || !job->Start())
					return nullptr;
				return job;
			};
			probeBaker["Preview"] = [statisticsTable](AdaptiveProbeVolume::Ptr volume, sol::this_state state) {
				auto job = ProbeBakeJob::Create();
				if (Scene::Active == nullptr || !job->Prepare(Scene::Active, volume))
					return std::make_tuple(false, sol::make_object(state, job->GetError()));
				return std::make_tuple(true, sol::make_object(state, statisticsTable(state, job->GetStatistics())));
			};
			probeBaker["Inspect"] = [](AdaptiveProbeVolume::Ptr volume, sol::this_state state) {
				auto job = ProbeBakeJob::Create();
				if (Scene::Active == nullptr || !job->Prepare(Scene::Active, volume))
					return std::make_tuple(false, sol::make_object(state, job->GetError()));
				const ProbeSnapshot &snapshot = job->GetSnapshot();
				float maxEmissive = 0.0f;
				for (const ProbeMaterialRecord &material : snapshot.Materials)
					maxEmissive = std::max({ maxEmissive, material.Emissive.x, material.Emissive.y, material.Emissive.z });
				sol::state_view lua(state);
				sol::table out = lua.create_table();
				out["triangles"] = snapshot.Triangles.size();
				out["materials"] = snapshot.Materials.size();
				out["lights"] = snapshot.Lights.size();
				out["max_emissive"] = maxEmissive;
				return std::make_tuple(true, sol::make_object(state, out));
			};
			probeBaker["Bake"] = [statisticsTable](AdaptiveProbeVolume::Ptr volume, int samples, int bounces,
				unsigned int jobs, const std::string &output, sol::this_state state) {
				auto job = ProbeBakeJob::Create();
				ProbeBakeOptions options;
				options.Samples = samples;
				options.Bounces = bounces;
				options.Jobs = jobs;
				options.OutputPath = output;
				if (Scene::Active == nullptr || !job->Prepare(Scene::Active, volume, options)
					|| !job->Run() || !job->Integrate())
					return std::make_tuple(false, sol::make_object(state, job->GetError()));
				return std::make_tuple(true, sol::make_object(state, statisticsTable(state, job->GetStatistics())));
			};
#endif

			// --- OceanWaves + WaveSampler --------------------------------
			lua.new_usertype<OceanWaves>("OceanWaves",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"Create", &OceanWaves::Create,
				"Resolve", &OceanWaves::Resolve,
				"GetName", &OceanWaves::GetName,
				"GetFilePath", &OceanWaves::GetFilePath,
				"SetFilePath", &OceanWaves::SetFilePath,
				"LoadWaves", &OceanWaves::LoadWaves,
				"IsValid", &OceanWaves::IsValid,
				"GetFrameCount", &OceanWaves::GetFrameCount,
				"GetLoopSeconds", &OceanWaves::GetLoopSeconds,
				"GetBandCount", &OceanWaves::GetBandCount,
				"GetDispValue", &OceanWaves::GetDispValue);

			sol::table waveSampler = lua.create_table();
			waveSampler.set_function("Height",
				[](OceanWaves::Ptr waves, float x, float z, float t) {
					return waves ? WaveSampler::Height(*waves, x, z, t) : 0.0f;
				});
			waveSampler.set_function("HeightChoppyCorrected",
				[](OceanWaves::Ptr waves, float x, float z, float t, sol::optional<int> iterations) {
					return waves ? WaveSampler::HeightChoppyCorrected(*waves, x, z, t, iterations.value_or(2)) : 0.0f;
				});
			waveSampler.set_function("Displacement",
				[](OceanWaves::Ptr waves, float x, float z, float t) {
					return waves ? WaveSampler::Displacement(*waves, x, z, t) : Vector4(0.0f, 0.0f, 0.0f, 0.0f);
				});
			waveSampler.set_function("Normal",
				[](OceanWaves::Ptr waves, float x, float z, float t) {
					return waves ? WaveSampler::Normal(*waves, x, z, t) : Vector4(0.0f, 1.0f, 0.0f, 0.0f);
				});
			lua["WaveSampler"] = waveSampler;

			// --- OceanComponent ------------------------------------------
			lua.new_usertype<OceanComponent>("OceanComponent",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &OceanComponent::Create,
				"GetName", &OceanComponent::GetName,
				"SetMode", &OceanComponent::SetMode,
				"GetMode", &OceanComponent::GetMode,
				"SetWaveSource", &OceanComponent::SetWaveSource,
				"GetWaveSource", &OceanComponent::GetWaveSource,
				"SetWaveAssetPath", &OceanComponent::SetWaveAssetPath,
				"GetWaveAssetPath", &OceanComponent::GetWaveAssetPath,
				"SetWaterLevel", &OceanComponent::SetWaterLevel,
				"GetWaterLevel", &OceanComponent::GetWaterLevel,
				"SetSeed", &OceanComponent::SetSeed,
				"GetSeed", &OceanComponent::GetSeed,
				"SetWindSpeed", &OceanComponent::SetWindSpeed,
				"GetWindSpeed", &OceanComponent::GetWindSpeed,
				"SetWindDirectionDeg", &OceanComponent::SetWindDirectionDeg,
				"GetWindDirectionDeg", &OceanComponent::GetWindDirectionDeg,
				"SetFetchCm", &OceanComponent::SetFetchCm,
				"GetFetchCm", &OceanComponent::GetFetchCm,
				"SetChoppiness", &OceanComponent::SetChoppiness,
				"GetChoppiness", &OceanComponent::GetChoppiness,
				"SetSwellResolution", &OceanComponent::SetSwellResolution,
				"GetSwellResolution", &OceanComponent::GetSwellResolution,
				"SetRippleResolution", &OceanComponent::SetRippleResolution,
				"GetRippleResolution", &OceanComponent::GetRippleResolution,
				"SetSwellTileCm", &OceanComponent::SetSwellTileCm,
				"GetSwellTileCm", &OceanComponent::GetSwellTileCm,
				"SetRippleTileCm", &OceanComponent::SetRippleTileCm,
				"GetRippleTileCm", &OceanComponent::GetRippleTileCm,
				"SetFrameCount", &OceanComponent::SetFrameCount,
				"GetFrameCount", &OceanComponent::GetFrameCount,
				"SetLoopSeconds", &OceanComponent::SetLoopSeconds,
				"GetLoopSeconds", &OceanComponent::GetLoopSeconds,
				"SetFiniteSizeCm", &OceanComponent::SetFiniteSizeCm,
				"GetFiniteSizeCm", &OceanComponent::GetFiniteSizeCm,
				"SetFiniteResolution", &OceanComponent::SetFiniteResolution,
				"GetFiniteResolution", &OceanComponent::GetFiniteResolution,
				"SetRingCellSizeCm", &OceanComponent::SetRingCellSizeCm,
				"GetRingCellSizeCm", &OceanComponent::GetRingCellSizeCm,
				"SetRingCells", &OceanComponent::SetRingCells,
				"GetRingCells", &OceanComponent::GetRingCells,
				"SetRingCount", &OceanComponent::SetRingCount,
				"GetRingCount", &OceanComponent::GetRingCount,
				"SetSkirtRadiusCm", &OceanComponent::SetSkirtRadiusCm,
				"GetSkirtRadiusCm", &OceanComponent::GetSkirtRadiusCm,
				"SetAbsorbColor", &OceanComponent::SetAbsorbColor,
				"GetAbsorbColor", &OceanComponent::GetAbsorbColor,
				"SetScatterColor", &OceanComponent::SetScatterColor,
				"GetScatterColor", &OceanComponent::GetScatterColor,
				"SetRoughness", &OceanComponent::SetRoughness,
				"GetRoughness", &OceanComponent::GetRoughness,
				"SetNormalStrength", &OceanComponent::SetNormalStrength,
				"GetNormalStrength", &OceanComponent::GetNormalStrength,
				"SetFoamAmount", &OceanComponent::SetFoamAmount,
				"GetFoamAmount", &OceanComponent::GetFoamAmount,
				"SetShoreFoamDepthCm", &OceanComponent::SetShoreFoamDepthCm,
				"GetShoreFoamDepthCm", &OceanComponent::GetShoreFoamDepthCm,
				"SetSsrEnabled", &OceanComponent::SetSsrEnabled,
				"GetSsrEnabled", &OceanComponent::GetSsrEnabled,
				"SetDebugView", &OceanComponent::SetDebugView,
				"GetDebugView", &OceanComponent::GetDebugView,
				"GetResolvedSource", &OceanComponent::GetResolvedSource,
				"GetResolvedReason", &OceanComponent::GetResolvedReason,
				"GetWaveTime", &OceanComponent::GetWaveTime,
				"SetWaveTime", &OceanComponent::SetWaveTime,
				"WaveHeightAtWorld", &OceanComponent::WaveHeightAtWorld,
				"UpdateCameraFollow", &OceanComponent::UpdateCameraFollow,
				"GetOceanVertexCount", &OceanComponent::GetOceanVertexCount,
				"GetWaves", &OceanComponent::GetWaves);

			// --- BuoyancyComponent ------------------------------------------
			// Float points take (x, y, z, radius) raw numbers: the vendored
			// sol2 can't deduce a small struct from a Lua table, so the
			// list is edited point-wise by index.
			lua.new_usertype<BuoyancyComponent>("BuoyancyComponent",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &BuoyancyComponent::Create,
				"GetName", &BuoyancyComponent::GetName,
				"GetFloatPointCount", &BuoyancyComponent::GetFloatPointCount,
				"AddFloatPoint", [](BuoyancyComponent &c, float x, float y, float z, float radius)
				{ c.AddFloatPoint(Vector4(x, y, z, 1.0f), radius); },
				"SetFloatPoint", [](BuoyancyComponent &c, unsigned int index, float x, float y, float z, float radius)
				{ c.SetFloatPoint(index, Vector4(x, y, z, 1.0f), radius); },
				"GetFloatPointOffset", [](const BuoyancyComponent &c, unsigned int index) -> Vector4
				{ return index < c.GetFloatPointCount() ? c.GetFloatPoint(index).Offset : Vector4(0.0f, 0.0f, 0.0f, 1.0f); },
				"GetFloatPointRadius", [](const BuoyancyComponent &c, unsigned int index) -> float
				{ return index < c.GetFloatPointCount() ? c.GetFloatPoint(index).Radius : 0.0f; },
				"RemoveFloatPoint", &BuoyancyComponent::RemoveFloatPoint,
				"ClearFloatPoints", &BuoyancyComponent::ClearFloatPoints,
				"SetWaterDensity", &BuoyancyComponent::SetWaterDensity,
				"GetWaterDensity", &BuoyancyComponent::GetWaterDensity,
				"SetLinearDrag", &BuoyancyComponent::SetLinearDrag,
				"GetLinearDrag", &BuoyancyComponent::GetLinearDrag,
				"SetAngularDrag", &BuoyancyComponent::SetAngularDrag,
				"GetAngularDrag", &BuoyancyComponent::GetAngularDrag,
				"SetRightingStrength", &BuoyancyComponent::SetRightingStrength,
				"GetRightingStrength", &BuoyancyComponent::GetRightingStrength,
				"SetOceanNodeName", &BuoyancyComponent::SetOceanNodeName,
				"GetOceanNodeName", &BuoyancyComponent::GetOceanNodeName,
				"GetLastSubmersion", &BuoyancyComponent::GetLastSubmersion);

			// --- MeshRender ---------------------------------------------------
			// Inspector and editor scripts need to read mesh / material slots
			// off a MeshRender::Ptr; without these accessors the MeshRender
			// surface is opaque from Lua and duplication / material editing
			// can't be verified end-to-end.
			lua.new_usertype<MeshRender>("MeshRender",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create",          &MeshRender::Create,
				"GetMesh",         &MeshRender::GetMesh,
				"SetMesh",         &MeshRender::SetMesh,
				"GetMaterialCount",&MeshRender::GetMaterialCount,
				"GetMaterial",     &MeshRender::GetMaterial,
				"SetMaterial",     &MeshRender::SetMaterial,
				"GetRenderable",   &MeshRender::GetRenderable,
				"GetActiveLod",    &MeshRender::GetActiveLod,
				"GetDesiredLod",   &MeshRender::GetDesiredLod,
				"GetLastCoverage", &MeshRender::GetLastCoverage,
				"GetActiveMesh",   &MeshRender::GetActiveMesh,
				"UpdateActiveLod", &MeshRender::UpdateActiveLod,
				"GetCastShadows",  &MeshRender::GetCastShadows,
				"SetCastShadows",  &MeshRender::SetCastShadows,
				"GetCullDistance", &MeshRender::GetCullDistance,
				"SetCullDistance", &MeshRender::SetCullDistance);

			// --- InstancedMeshRender -------------------------------------------
			// ISM/HISM instanced rendering component (vegetation). Instance
			// transforms are node-local; AddInstance takes a position plus
			// optional yaw (radians) and uniform scale -- the common
			// vegetation scatter case.
			lua.new_usertype<InstancedMeshRender>("InstancedMeshRender",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create",          &InstancedMeshRender::Create,
				"GetMesh",         &InstancedMeshRender::GetMesh,
				"SetMesh",         &InstancedMeshRender::SetMesh,
				"GetMaterialCount",&InstancedMeshRender::GetMaterialCount,
				"GetMaterial",     &InstancedMeshRender::GetMaterial,
				"SetMaterial",     &InstancedMeshRender::SetMaterial,
				"GetRenderable",   &InstancedMeshRender::GetRenderable,
				"GetCastShadows",  &InstancedMeshRender::GetCastShadows,
				"SetCastShadows",  &InstancedMeshRender::SetCastShadows,
				"GetCullDistance", &InstancedMeshRender::GetCullDistance,
				"SetCullDistance", &InstancedMeshRender::SetCullDistance,
				"GetHierarchical", &InstancedMeshRender::GetHierarchical,
				"SetHierarchical", &InstancedMeshRender::SetHierarchical,
				"GetInstanceCount",&InstancedMeshRender::GetInstanceCount,
				"ClearInstances",  &InstancedMeshRender::ClearInstances,
				// Debug/validation readback of the per-frame HISM buckets.
				"GetBatchCount", [](InstancedMeshRender &r) { return (unsigned int)r.GetBatches().size(); },
				"BuildVisibleBatches", [](InstancedMeshRender &r, const std::shared_ptr<SceneNode> &cameraNode) {
					auto camera = cameraNode ? cameraNode->GetComponent<Camera>() : nullptr;
					if (camera) r.BuildVisibleBatches(camera->GetFrustum(), cameraNode);
				},
				"GetBatchInfo", [](InstancedMeshRender &r, unsigned int i) -> sol::optional<std::tuple<unsigned int, bool, unsigned int>> {
					const auto &batches = r.GetBatches();
					if (i >= batches.size()) return sol::nullopt;
					return std::make_tuple(batches[i].LodTier, batches[i].Billboard,
						(unsigned int)batches[i].WorldMatrices.size());
				},
				"AddInstance", [](InstancedMeshRender &r, Vector4 position, float yaw, float scale) {
					InstancedMeshRender::Instance inst;
					inst.Position = position;
					inst.Rotation = MathUtil::AxisRadToQuat(Vector4::YAxis, yaw);
					inst.Scale = Vector4(scale, scale, scale);
					r.AddInstance(inst);
				});

			// --- BoxBounds -----------------------------------------------------
			// Minimal binding so the Editor.lua frame-selection handler can
			// read a SceneNode's world-space AABB (center / min / max /
			// validity) without re-implementing the math in C++. Returned
			// by value from SceneNode:GetWorldAABB.
			lua.new_usertype<BoxBounds>("BoxBounds",
				sol::no_constructor,
				"GetCenter",   &BoxBounds::GetCenter,
				"GetMin",      &BoxBounds::GetMin,
				"GetMax",      &BoxBounds::GetMax,
				"GetExtents",  &BoxBounds::GetExtents,
				"GetSize",     &BoxBounds::GetSize,
				"Valid",       &BoxBounds::Valid,
				"GetInfinite", &BoxBounds::GetInfinite);

			// --- Animation enums ----------------------------------------------
			// Exposed as plain Lua tables so scripts can write
			// `state.wrapMode = WrapMode.Loop`. C++ name is AnimWrapMode to
			// avoid colliding with the texture WrapMode; the Lua table is
			// `WrapMode` since the texture WrapMode is not Lua-exposed.
			sol::table wrap_mode_tbl = lua.create_named_table("WrapMode");
			wrap_mode_tbl["Default"]      = static_cast<int>(AnimWrapMode::Default);
			wrap_mode_tbl["Once"]         = static_cast<int>(AnimWrapMode::Once);
			wrap_mode_tbl["Loop"]         = static_cast<int>(AnimWrapMode::Loop);
			wrap_mode_tbl["ClampForever"] = static_cast<int>(AnimWrapMode::ClampForever);
			wrap_mode_tbl["PingPong"]     = static_cast<int>(AnimWrapMode::PingPong);

			sol::table play_mode_tbl = lua.create_named_table("PlayMode");
			play_mode_tbl["StopSameLayer"] = static_cast<int>(PlayMode::StopSameLayer);
			play_mode_tbl["StopAll"]       = static_cast<int>(PlayMode::StopAll);

			// --- AnimationClip ------------------------------------------------
			lua.new_usertype<AnimationClip>("AnimationClip",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"Create", sol::overload(
					[](const std::string &n) { return AnimationClip::Create(n); },
					[](const std::string &n, int tps) { return AnimationClip::Create(n, tps); }),
				"GetName",           &AnimationClip::GetName,
				"SetName",           [](AnimationClip &c, const std::string &name) { c.SetName(name); },
				"GetDuration",       &AnimationClip::GetDuration,
				"GetTicksPerSecond", &AnimationClip::GetTicksPerSecond,
				"GetSpeed",          &AnimationClip::GetSpeed,
				"SetSpeed",          &AnimationClip::SetSpeed,
				"GetLoop",           &AnimationClip::GetLoop,
				"SetLoop",           &AnimationClip::SetLoop,
				"GetChannelCount",   &AnimationClip::GetChannelCount,
				"AddChannel", sol::overload(
					static_cast<AnimationClip::ChannelPtr(AnimationClip::*)(const std::string&)>(&AnimationClip::AddChannel),
					static_cast<void(AnimationClip::*)(const AnimationClip::ChannelPtr&)>(&AnimationClip::AddChannel)),
				"RemoveChannel",     &AnimationClip::RemoveChannel,
				"GetChannel",        &AnimationClip::GetChannel,
				"GetChannelAt",      &AnimationClip::GetChannelAt,
				"CalculateDuration", &AnimationClip::CalculateDuration);

			// --- AnimationState ------------------------------------------------
			lua.new_usertype<AnimationState>("AnimationState",
				sol::no_constructor,
				"GetName",      &AnimationState::GetName,
				"GetClip",      &AnimationState::GetClip,
				"GetEnabled",   &AnimationState::IsEnabled,
				"SetEnabled",   &AnimationState::SetEnabled,
				"GetWeight",    &AnimationState::GetWeight,
				"SetWeight",    &AnimationState::SetWeight,
				"GetSpeed",     &AnimationState::GetSpeed,
				"SetSpeed",     &AnimationState::SetSpeed,
				"GetLayer",     &AnimationState::GetLayer,
				"SetLayer",     &AnimationState::SetLayer,
				"GetTime",      &AnimationState::GetTime,
				"SetTime",      &AnimationState::SetTime,
				"GetNormalizedTime", &AnimationState::GetNormalizedTime,
				"SetNormalizedTime", &AnimationState::SetNormalizedTime,
				"GetLength",    &AnimationState::GetLength,
				"GetWrapMode",  &AnimationState::GetWrapMode,
				"SetWrapMode",  [](AnimationState &s, int m) { s.SetWrapMode(static_cast<AnimWrapMode>(m)); });

			// --- Joint ---------------------------------------------------------
			lua.new_usertype<Joint>("Joint",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity>(),
				"GetName",          &Joint::GetName,
				"GetParent",        &Joint::GetParent,
				"GetFirstChild",    &Joint::GetFirstChild,
				"GetSibling",       &Joint::GetSibling,
				"GetSceneNode",     &Joint::GetSceneNode,
			"GetLocalMatrix",   &Joint::GetLocalMatrix,
			"GetFinalMatrix",   &Joint::GetFinalMatrix,
			"GetOffsetMatrix",  &Joint::GetOffsetMatrix);

			// --- Animator ------------------------------------------------------
			lua.new_usertype<Animator>("Animator",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", sol::overload(
					[]() { return Animator::Create(); },
					[](const std::string &n) { return Animator::Create(n); }),
				"GetName",         &Animator::GetName,
				"SetName",         &Animator::SetName,
				"Play", sol::overload(
					[](Animator &a, const std::string &n) { return a.Play(n); },
					[](Animator &a, const std::string &n, int m) { return a.Play(n, static_cast<PlayMode>(m)); }),
				"Stop", sol::overload(
					[](Animator &a) { a.Stop(); },
					[](Animator &a, const std::string &n) { a.Stop(n); }),
				"Rewind", sol::overload(
					[](Animator &a) { a.Rewind(); },
					[](Animator &a, const std::string &n) { a.Rewind(n); }),
				"CrossFade", sol::overload(
					[](Animator &a, const std::string &n, float f) { a.CrossFade(n, f); },
					[](Animator &a, const std::string &n, float f, int m) { a.CrossFade(n, f, static_cast<PlayMode>(m)); }),
				"IsPlaying",       &Animator::IsPlaying,
				"GetState",        &Animator::GetState,
				"GetStateCount",   &Animator::GetStateCount,
				"GetStateAt",      &Animator::GetStateAt,
				"SetClip",         &Animator::SetClip,
				"RemoveClip",      &Animator::RemoveClip,
				"GetAnimatePhysics",  &Animator::GetAnimatePhysics,
				"SetAnimatePhysics",  &Animator::SetAnimatePhysics,
				"GetClip",            &Animator::GetClip,
				"GetDefaultWrapMode", &Animator::GetDefaultWrapMode,
				"SetDefaultWrapMode", [](Animator &a, int m) { a.SetDefaultWrapMode(static_cast<AnimWrapMode>(m)); },
				// Manual tick phases -- let headless scripts drive a pose
				// deterministically instead of waiting on the engine loop.
				"AdvanceTime", &Animator::AdvanceTime,
				"Display", &Animator::Display);

			// --- ParticleSystem ----------------------------------------------
			lua.new_usertype<ParticleSystem>("ParticleSystem",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable, TypeComparable>(),
				"Create",          &ParticleSystem::Create,
				"GetName",         &ParticleSystem::GetName,
				"SetName",         &ParticleSystem::SetName,
				"GetAliveCount",   &ParticleSystem::GetAliveCount,
				"GetMaxParticles", &ParticleSystem::GetMaxParticles,
				"SetMaxParticles", &ParticleSystem::SetMaxParticles,
				"GetLifetime",     &ParticleSystem::GetLifetime,
				"SetLifetime",     &ParticleSystem::SetLifetime,
				"GetStartSize",    &ParticleSystem::GetStartSize,
				"SetStartSize",    &ParticleSystem::SetStartSize,
				"Emit",            &ParticleSystem::Emit,
				"IsAlive",         &ParticleSystem::IsAlive,
				"Update",          &ParticleSystem::Update,
				"Reset",           &ParticleSystem::Reset,
				"SetExternallyDriven", &ParticleSystem::SetExternallyDriven,
				"IsExternallyDriven", &ParticleSystem::IsExternallyDriven,
				"SetRandomSeed", &ParticleSystem::SetRandomSeed,
				"GetRandomSeed", &ParticleSystem::GetRandomSeed);

			// --- ParticleRenderer --------------------------------------------
			lua.new_usertype<ParticleRenderer>("ParticleRenderer",
				sol::no_constructor,
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create",          &ParticleRenderer::Create,
				"GetName",         &ParticleRenderer::GetName,
				"SetName",         &ParticleRenderer::SetName,
				// Name-based system reference (resolved lazily against
				// the active scene's EntityManager -- GetSystem triggers
				// the resolve).
				"GetSystemName",   &ParticleRenderer::GetSystemName,
				"SetSystemName",   &ParticleRenderer::SetSystemName,
				"GetSystem",       &ParticleRenderer::GetSystem,
				"GetBlendMode",    &ParticleRenderer::GetBlendMode,
				"SetBlendMode",    &ParticleRenderer::SetBlendMode,
				"GetDynamicMesh",  &ParticleRenderer::GetDynamicMesh);

			// --- AnimationUtil (table namespace) ------------------------------
			sol::table anim_util_tbl = lua.create_named_table("AnimationUtil");
			anim_util_tbl["OptimizeAnimClip"] = [](const std::shared_ptr<AnimationClip> &clip, float quality) {
				AnimationUtil::OptimizeAnimClip(clip, quality);
			};

			// --- BodySetup -------------------------------------------------
			// Shape/motion enums cross as ints: shape 0=mesh 1=box 2=sphere,
			// motion 0=static 1=dynamic.
			lua.new_usertype<BodySetup>("BodySetup",
				sol::base_classes, sol::bases<Component, Serializable>(),
				"Create", &BodySetup::Create,
				"GetShapeType", [](BodySetup &b) { return static_cast<int>(b.GetShapeType()); },
				"SetShapeType", [](BodySetup &b, int t) { b.SetShapeType(static_cast<BodySetup::ShapeType>(t)); },
				"GetMotionType", [](BodySetup &b) { return static_cast<int>(b.GetMotionType()); },
				"SetMotionType", [](BodySetup &b, int t) { b.SetMotionType(static_cast<BodySetup::MotionType>(t)); },
				"GetCollisionMeshName", &BodySetup::GetCollisionMeshName,
				"SetCollisionMeshName", &BodySetup::SetCollisionMeshName,
				"GetHalfExtents", &BodySetup::GetHalfExtents,
				"SetHalfExtents", &BodySetup::SetHalfExtents,
				"GetRadius", &BodySetup::GetRadius,
				"SetRadius", &BodySetup::SetRadius,
				"GetMass", &BodySetup::GetMass,
				"SetMass", &BodySetup::SetMass,
				"GetFriction", &BodySetup::GetFriction,
				"SetFriction", &BodySetup::SetFriction,
				"GetRestitution", &BodySetup::GetRestitution,
				"SetRestitution", &BodySetup::SetRestitution,
				"AutoFitFromMesh", &BodySetup::AutoFitFromMesh,
				"HasBody", &BodySetup::HasBody);

			// --- PlayerController (statics) / FreeFlyController ------------
			lua.new_usertype<PlayerController>("PlayerController",
				sol::base_classes, sol::bases<Component, Serializable>(),
				"FindFirstEnabled", &PlayerController::FindFirstEnabled,
				"ActivateFirst", &PlayerController::ActivateFirst,
				"IsEnabled", &PlayerController::IsEnabled,
				"SetEnabled", &PlayerController::SetEnabled,
				"Activate", &PlayerController::Activate,
				"Deactivate", &PlayerController::Deactivate,
				"GetCameraNodeName", &PlayerController::GetCameraNodeName,
				"SetCameraNodeName", &PlayerController::SetCameraNodeName);

			lua.new_usertype<FreeFlyController>("FreeFlyController",
				sol::base_classes, sol::bases<PlayerController, Component, Serializable>(),
				"Create", &FreeFlyController::Create,
				"IsEnabled", &FreeFlyController::IsEnabled,
				"SetEnabled", &FreeFlyController::SetEnabled,
				"GetCameraNodeName", &FreeFlyController::GetCameraNodeName,
				"SetCameraNodeName", &FreeFlyController::SetCameraNodeName,
				"GetMoveSpeed", &FreeFlyController::GetMoveSpeed,
				"SetMoveSpeed", &FreeFlyController::SetMoveSpeed,
				"GetMouseSensitivity", &FreeFlyController::GetMouseSensitivity,
				"SetMouseSensitivity", &FreeFlyController::SetMouseSensitivity);

			lua.new_usertype<CharacterController>("CharacterController",
				sol::base_classes, sol::bases<PlayerController, Component, Serializable>(),
				"Create", &CharacterController::Create,
				"IsEnabled", &CharacterController::IsEnabled,
				"SetEnabled", &CharacterController::SetEnabled,
				"GetCameraNodeName", &CharacterController::GetCameraNodeName,
				"SetCameraNodeName", &CharacterController::SetCameraNodeName,
				"GetHeight", &CharacterController::GetHeight,
				"SetHeight", &CharacterController::SetHeight,
				"GetRadius", &CharacterController::GetRadius,
				"SetRadius", &CharacterController::SetRadius,
				"GetWalkSpeed", &CharacterController::GetWalkSpeed,
				"SetWalkSpeed", &CharacterController::SetWalkSpeed,
				"GetRunSpeed", &CharacterController::GetRunSpeed,
				"SetRunSpeed", &CharacterController::SetRunSpeed,
				"GetJumpSpeed", &CharacterController::GetJumpSpeed,
				"SetJumpSpeed", &CharacterController::SetJumpSpeed,
				"GetCameraDistance", &CharacterController::GetCameraDistance,
				"SetCameraDistance", &CharacterController::SetCameraDistance,
				"GetCameraHeight", &CharacterController::GetCameraHeight,
				"SetCameraHeight", &CharacterController::SetCameraHeight,
				"GetModelYawOffset", &CharacterController::GetModelYawOffset,
				"SetModelYawOffset", &CharacterController::SetModelYawOffset,
				"GetFirstPerson", &CharacterController::GetFirstPerson,
				"SetFirstPerson", &CharacterController::SetFirstPerson,
				"GetMouseSensitivity", &CharacterController::GetMouseSensitivity,
				"SetMouseSensitivity", &CharacterController::SetMouseSensitivity,
				"SetMoveInput", &CharacterController::SetMoveInput,
				"Teleport", &CharacterController::Teleport,
				"SetSwimming", &CharacterController::SetSwimming,
				"GetSwimming", &CharacterController::GetSwimming,
				"SetSwimFloatHeight", &CharacterController::SetSwimFloatHeight,
				"SetIdleClip", &CharacterController::SetIdleClip,
				"SetWalkClip", &CharacterController::SetWalkClip,
				"SetRunClip", &CharacterController::SetRunClip,
				"SetJumpClip", &CharacterController::SetJumpClip,
				"AutoFitFromNode", &CharacterController::AutoFitFromNode);

			// --- SceneNode -----------------------------------------------------
			// AddComponent is overloaded per-derived-type so sol2 doesn't
			// have to upcast the lua userdata into `shared_ptr<Component>`
			// itself -- it returns "unrecognized userdata" against the
			// vendored sol2 we ship even though `sol::bases<Component>` is
			// declared on each derived. Same workaround pattern as the
			// `Scene.Create(name, dir, octree)` binding above. RemoveComponent
			// uses the same per-type overload set so Lua can drop a specific
			// component without falling back to the (unbound) std::type_index
			// overload on the C++ side.
			lua.new_usertype<SceneNode>("SceneNode",
				sol::no_constructor,
				"Create", &SceneNode::Create,
				"GetName", &SceneNode::GetName,
				// Entity::SetName returns the name hash as size_t; sol2
				// refuses the lossy size_t -> lua number conversion, so the
				// binding discards it.
				"SetName", [](SceneNode &n, const std::string &name) { n.SetName(name); },
				"GetWorldPosition", &SceneNode::GetWorldPosition,
				"GetWorldAABB", &SceneNode::GetWorldAABB,
				"GetLocalPosition", &SceneNode::GetLocalPosition,
				"GetLocalScale",    &SceneNode::GetLocalScale,
				"SetLocalPosition", sol::overload(
					static_cast<void(SceneNode::*)(Vector4)>(&SceneNode::SetLocalPosition),
					static_cast<void(SceneNode::*)(float, float, float)>(&SceneNode::SetLocalPosition)),
				"SetLocalRoattion", sol::overload(
					static_cast<void(SceneNode::*)(Quaternion)>(&SceneNode::SetLocalRoattion),
					static_cast<void(SceneNode::*)(float, float, float)>(&SceneNode::SetLocalRoattion),
					static_cast<void(SceneNode::*)(Vector4, float)>(&SceneNode::SetLocalRoattion)),
				"GetLocalRoattion", &SceneNode::GetLocalRoattion,
				"GetWorldRoattion", &SceneNode::GetWorldRoattion,
				"SetLocalScale", sol::overload(
					static_cast<void(SceneNode::*)(Vector4)>(&SceneNode::SetLocalScale),
					static_cast<void(SceneNode::*)(float)>(&SceneNode::SetLocalScale)),
				"Recompose", &SceneNode::Recompose,
				"AddComponent", sol::overload(
					[](SceneNode &n, Transform::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, Camera::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, Light::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, AdaptiveProbeVolume::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, MeshRender::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, Animator::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, BodySetup::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, FreeFlyController::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, CharacterController::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, SkyAtmosphere::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, Terrain::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, OceanComponent::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, BuoyancyComponent::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					},
					[](SceneNode &n, InstancedMeshRender::Ptr c) {
						return n.AddComponent(std::static_pointer_cast<Component>(c));
					}),
				"RemoveComponent", sol::overload(
					[](SceneNode &n, Transform::Ptr) { return n.RemoveComponent(typeid(Transform)); },
					[](SceneNode &n, Camera::Ptr)    { return n.RemoveComponent(typeid(Camera)); },
					[](SceneNode &n, Light::Ptr)     { return n.RemoveComponent(typeid(Light)); },
					[](SceneNode &n, AdaptiveProbeVolume::Ptr) { return n.RemoveComponent(typeid(AdaptiveProbeVolume)); },
					[](SceneNode &n, MeshRender::Ptr){ return n.RemoveComponent(typeid(MeshRender)); },
					[](SceneNode &n, Animator::Ptr)  { return n.RemoveComponent(typeid(Animator)); },
					[](SceneNode &n, BodySetup::Ptr) { return n.RemoveComponent(typeid(BodySetup)); },
					[](SceneNode &n, FreeFlyController::Ptr) { return n.RemoveComponent(typeid(FreeFlyController)); },
					[](SceneNode &n, CharacterController::Ptr) { return n.RemoveComponent(typeid(CharacterController)); },
					[](SceneNode &n, SkyAtmosphere::Ptr) { return n.RemoveComponent(typeid(SkyAtmosphere)); },
					[](SceneNode &n, Terrain::Ptr) { return n.RemoveComponent(typeid(Terrain)); },
					[](SceneNode &n, OceanComponent::Ptr) { return n.RemoveComponent(typeid(OceanComponent)); },
					[](SceneNode &n, BuoyancyComponent::Ptr) { return n.RemoveComponent(typeid(BuoyancyComponent)); },
					[](SceneNode &n, InstancedMeshRender::Ptr) { return n.RemoveComponent(typeid(InstancedMeshRender)); }),
				"GetComponent", sol::overload(
					// Typed overloads FIRST so a Lua-side
					// `n:GetComponent(ParticleSystem)` resolves to the
					// ParticleSystem::Ptr overload instead of the
					// generic `sol::type` fallback (which returns nil).
					[](SceneNode &n, Transform::Ptr) -> std::shared_ptr<Transform> { return n.GetComponent<Transform>(); },
					[](SceneNode &n, Camera::Ptr)    -> std::shared_ptr<Camera>    { return n.GetComponent<Camera>(); },
					[](SceneNode &n, Light::Ptr)     -> std::shared_ptr<Light>     { return n.GetComponent<Light>(); },
					[](SceneNode &n, AdaptiveProbeVolume::Ptr) -> std::shared_ptr<AdaptiveProbeVolume> { return n.GetComponent<AdaptiveProbeVolume>(); },
					[](SceneNode &n, MeshRender::Ptr)-> std::shared_ptr<MeshRender>{ return n.GetComponent<MeshRender>(); },
					[](SceneNode &n, Animator::Ptr)  -> std::shared_ptr<Animator>  { return n.GetComponent<Animator>(); },
					[](SceneNode &n, ParticleRenderer::Ptr) -> std::shared_ptr<ParticleRenderer> { return n.GetComponent<ParticleRenderer>(); },
					[](SceneNode &n, BodySetup::Ptr) -> std::shared_ptr<BodySetup> { return n.GetComponent<BodySetup>(); },
					[](SceneNode &n, FreeFlyController::Ptr) -> std::shared_ptr<FreeFlyController> { return n.GetComponent<FreeFlyController>(); },
					[](SceneNode &n, CharacterController::Ptr) -> std::shared_ptr<CharacterController> { return n.GetComponent<CharacterController>(); },
					[](SceneNode &n, SkyAtmosphere::Ptr) -> std::shared_ptr<SkyAtmosphere> { return n.GetComponent<SkyAtmosphere>(); },
					[](SceneNode &n, Terrain::Ptr) -> std::shared_ptr<Terrain> { return n.GetComponent<Terrain>(); },
					[](SceneNode &n, OceanComponent::Ptr) -> std::shared_ptr<OceanComponent> { return n.GetComponent<OceanComponent>(); },
				[](SceneNode &n, BuoyancyComponent::Ptr) -> std::shared_ptr<BuoyancyComponent> { return n.GetComponent<BuoyancyComponent>(); },
					[](SceneNode &n, sol::type t) -> sol::object {
						// Forward a Lua-side `GetComponent(SceneNode.Light)`-style
						// call (when registered as a table) by name lookup. This
						// is the simplest path for the inspector's generic
						// component loop: pass the registry key and get back the
						// shared_ptr to the actual derived component, or nil.
						// Return type is sol::object so a nil for "not present"
						// round-trips cleanly.
						(void)n;
						(void)t;
						return sol::nil;
					}),
							"GetTransform", [](SceneNode &n) -> std::shared_ptr<Transform> { return n.GetComponent<Transform>(); },
				"GetCamera",    [](SceneNode &n) -> std::shared_ptr<Camera>    { return n.GetComponent<Camera>(); },
				"GetLight",     [](SceneNode &n) -> std::shared_ptr<Light>     { return n.GetComponent<Light>(); },
				"GetAdaptiveProbeVolume", [](SceneNode &n) -> std::shared_ptr<AdaptiveProbeVolume> { return n.GetComponent<AdaptiveProbeVolume>(); },
				"GetMeshRender",[](SceneNode &n) -> std::shared_ptr<MeshRender>{ return n.GetComponent<MeshRender>(); },
				"GetInstancedMeshRender",[](SceneNode &n) -> std::shared_ptr<InstancedMeshRender>{ return n.GetComponent<InstancedMeshRender>(); },
				"GetAnimator",  [](SceneNode &n) -> std::shared_ptr<Animator>  { return n.GetComponent<Animator>(); },
				"GetParticleRenderer", [](SceneNode &n) -> std::shared_ptr<ParticleRenderer> { return n.GetComponent<ParticleRenderer>(); },
				"GetBodySetup", [](SceneNode &n) -> std::shared_ptr<BodySetup> { return n.GetComponent<BodySetup>(); },
				"GetFreeFlyController", [](SceneNode &n) -> std::shared_ptr<FreeFlyController> { return n.GetComponent<FreeFlyController>(); },
				"GetCharacterController", [](SceneNode &n) -> std::shared_ptr<CharacterController> { return n.GetComponent<CharacterController>(); },
				"GetSkyAtmosphere", [](SceneNode &n) -> std::shared_ptr<SkyAtmosphere> { return n.GetComponent<SkyAtmosphere>(); },
				"GetTerrain", [](SceneNode &n) -> std::shared_ptr<Terrain> { return n.GetComponent<Terrain>(); },
				"GetOceanComponent", [](SceneNode &n) -> std::shared_ptr<OceanComponent> { return n.GetComponent<OceanComponent>(); },
			"GetBuoyancyComponent", [](SceneNode &n) -> std::shared_ptr<BuoyancyComponent> { return n.GetComponent<BuoyancyComponent>(); },
				"AddChild", &SceneNode::AddChild,
				"RemoveChild", &SceneNode::RemoveChild,
				"RemoveFromParent", &SceneNode::RemoveFromParent,
				"FindChildRecursively", static_cast<SceneNode::Ptr(SceneNode::*)(const std::string &) const>(&SceneNode::FindChildRecursively),
				"SetEditorOnly", &SceneNode::SetEditorOnly,
				"IsEditorOnly", &SceneNode::IsEditorOnly,
				"GetChildCount", &SceneNode::GetChildCount,
				"GetChildAt", &SceneNode::GetChildAt,
				"GetParent", &SceneNode::GetParent,
				"Clone", &SceneNode::Clone,
				"CloneTree", &SceneNode::CloneTree,
				// Convenience: pull the Light component (if any) so Lua can
				// inspect / mutate the light without needing template-style
				// GetComponent<T>() bindings. Returns nil when absent.
				"GetLight", [](SceneNode &n) -> std::shared_ptr<Light> {
					return n.GetComponent<Light>();
				});

			// --- Pipeline ------------------------------------------------------
			lua.new_enum<PipelineSwitch>("PipelineSwitch", {
				{ "CLUSTER_LOD_VIEW", PipelineSwitch::CLUSTER_LOD_VIEW },
				{ "CLUSTER_ID_VIEW", PipelineSwitch::CLUSTER_ID_VIEW },
				{ "DEBUG_XRAY", PipelineSwitch::DEBUG_XRAY }});

			// `Execute` takes `shared_ptr<SceneManager>`; lua passes the
			// concrete `OcTree::Ptr`. Wrap to upcast in C++ -- same sol2
			// upcast workaround as Scene.Create / SceneNode:AddComponent /
			// Pipeline.SetActive.
			lua.new_usertype<Pipeline>("Pipeline",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"SetCurrentCamera", &Pipeline::SetCurrentCamera,
				// Switches take the PipelineSwitch ordinal (int) -- e.g.
				// CASCADED_SHADOW_MAP=0 ... EDITOR_GRID=6.
				"SetSwitch", [](Pipeline &p, int sw, bool v) { p.SetSwitch(static_cast<PipelineSwitch>(sw), v); },
				"IsSwitchOn", [](Pipeline &p, int sw) -> bool { return p.IsSwitchOn(static_cast<PipelineSwitch>(sw)); },
				"Execute", sol::overload(
					[](Pipeline &p, std::shared_ptr<SceneManager> sm) { p.Execute(sm); },
					[](Pipeline &p, OcTree::Ptr octree) {
						p.Execute(std::static_pointer_cast<SceneManager>(octree));
					}));
			// Static property -- Lua scripts read/write Pipeline.Active. Use
			// explicit getter/setter functions because sol::property on the
			// usertype's class table doesn't reliably round-trip in sol2 v3.5.
			lua["Pipeline"]["GetActive"] = []() -> Pipeline::Ptr { return Pipeline::Active; };
			// Take the concrete `DeferredPipeline::Ptr` (the only Pipeline
			// derivative lua produces) and upcast in C++ -- sol2 fails to
			// unwrap `shared_ptr<DeferredPipeline>` into `shared_ptr<Pipeline>`
			// even with `sol::bases<Pipeline>` declared. Same workaround as
			// Scene.Create / SceneNode.AddComponent above.
			lua["Pipeline"]["SetActive"] = sol::overload(
				[](Pipeline::Ptr p) { Pipeline::Active = p; },
				[](DeferredPipeline::Ptr p) {
					Pipeline::Active = std::static_pointer_cast<Pipeline>(p);
				});

			// --- DeferredPipeline ---------------------------------------------
			lua.new_usertype<DeferredPipeline>("DeferredPipeline",
				sol::no_constructor,
				sol::base_classes, sol::bases<Pipeline, Entity, Serializable>(),
				"Create", &DeferredPipeline::Create);

			// Pipeline HDR / chain bindings. The editor toggles HDR
			// via Scene::RenderSettings; these Lua hooks let a
			// startup script do the same. ApplyRenderSettings
			// rebuilds the active chain from a RenderSettings
			// (resolving effect names against the registry).
			lua["Pipeline"]["SetHDRMode"] = [](Pipeline::Ptr p, bool value) {
				if (p) p->SetHDRMode(value);
			};
			lua["Pipeline"]["IsHDRMode"] = [](Pipeline::Ptr p) -> bool {
				return p && p->IsHDRMode();
			};
			lua["Pipeline"]["ApplyRenderSettings"] = [](Pipeline::Ptr p, RenderSettings &rs) {
				if (p) p->ApplyRenderSettings(rs);
			};
			lua["Pipeline"]["GetLastProbePassMs"] = [](Pipeline::Ptr p) {
				auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(p);
				return deferred ? deferred->GetLastProbePassMs() : 0.0;
			};
			lua["Pipeline"]["GetLastProbeFallbackVolumes"] = [](Pipeline::Ptr p) {
				auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(p);
				return deferred ? deferred->GetLastProbeFallbackVolumes() : 0u;
			};
			lua["Pipeline"]["IsClusteredLightingEffective"] = [](Pipeline::Ptr p) -> bool {
				return p && p->IsClusteredLightingEffective();
			};
			lua["Pipeline"]["GetClusteredLightingDiagnostic"] = [](Pipeline::Ptr p) -> std::string {
				return p ? p->GetClusteredLightingDiagnostic() : "no active pipeline";
			};
			lua["Pipeline"]["GetClusterMaxLightCount"] = [](Pipeline::Ptr p) -> int {
				return p ? p->GetClusterMaxLightCount() : 0;
			};
			lua["Pipeline"]["GetClusterOverflowCount"] = [](Pipeline::Ptr p) -> int {
				return p ? p->GetClusterOverflowCount() : 0;
			};
			lua["Pipeline"]["GetShadowBudgetState"] = [](Pipeline::Ptr p, sol::this_state ts) -> sol::object {
				auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(p);
				if (!deferred) return sol::nil;
				const auto &state = deferred->GetShadowBudgetState();
				sol::state_view lua(ts);
				sol::table out = lua.create_table();
				out["budgetedPoint"] = state.budgetedPoint;
				out["budgetedSpot"] = state.budgetedSpot;
				out["unbudgeted"] = state.unbudgeted;
				out["tilesRefreshed"] = state.tilesRefreshed;
				out["tilesDropped"] = state.tilesDropped;
				out["atlasMode"] = state.atlasMode;
				out["dominantLight"] = state.dominantLight;
				sol::table lights = lua.create_table();
				for (std::size_t i = 0; i < state.lights.size(); ++i)
				{
					const auto &entry = state.lights[i];
					sol::table item = lua.create_table();
					item["name"] = entry.name;
					item["type"] = entry.type;
					item["tier"] = entry.tier;
					item["age"] = entry.age;
					item["refreshed"] = entry.refreshed;
					lights[i + 1] = item;
				}
				out["lights"] = lights;
				return out;
			};
			lua["Pipeline"]["GetLastShadowTexture"] = [](Pipeline::Ptr p, const SceneNode &node) -> Texture::Ptr {
				return p ? p->GetLastShadowTexture(node) : nullptr;
			};
			lua["Pipeline"]["GetLastShadowTileState"] = [](Pipeline::Ptr p, const SceneNode &node, sol::this_state ts) -> sol::object {
				const ShadowTileState state = p ? p->GetLastShadowTileState(node) : ShadowTileState();
				if (!state.rect.Valid()) return sol::nil;
				sol::state_view lua(ts);
				sol::table out = lua.create_table();
				out["x"] = state.rect.x;
				out["y"] = state.rect.y;
				out["width"] = state.rect.width;
				out["height"] = state.rect.height;
				out["expandedX"] = state.expandedRect.x;
				out["expandedY"] = state.expandedRect.y;
				out["expandedWidth"] = state.expandedRect.width;
				out["expandedHeight"] = state.expandedRect.height;
				out["tier"] = state.tier;
				out["age"] = state.age;
				return out;
			};
			lua["Pipeline"]["GetFrameGatherStats"] = [](Pipeline::Ptr p, sol::this_state ts) -> sol::object {
				auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(p);
				if (!deferred) return sol::nil;
				const auto &stats = deferred->GetFrameGatherStats();
				sol::state_view lua(ts);
				sol::table out = lua.create_table();
				out["lights"] = stats.lights;
				out["opaqueUnits"] = stats.opaqueUnits;
				out["transparentUnits"] = stats.transparentUnits;
				return out;
			};
			lua["Pipeline"]["GetLastLightCasterCount"] = [](Pipeline::Ptr p, const SceneNode &node) -> int {
				auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(p);
				return deferred ? deferred->GetLastLightCasterCount(node) : -1;
			};

			// --- PostProcessEffect (usertype for chain editor / scripts) -----
			lua.new_usertype<PostProcessEffect>("PostProcessEffect",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"GetName", &PostProcessEffect::GetName,
				"GetShaderPath", &PostProcessEffect::GetShaderPath);

			// --- RenderSettings -----------------------------------------------
			// Per-scene render config: pipeline path, HDR / CSM flags,
			// ordered postprocess chain. The editor's Engine settings
			// panel + the postprocess chain editor drive these; the
			// scene's `renderSettings` block serializes them.
			// Scene data only: pipeline path, wind and the postprocess
			// chain. Engine-wide settings are console variables in the
			// scene's config (Scene.SetConfig).
			lua.new_usertype<RenderSettings>("RenderSettings",
				sol::no_constructor,
				"GetPipelinePath", &RenderSettings::GetPipelinePath,
				"SetPipelinePath", &RenderSettings::SetPipelinePath,
				"GetChain", [lua_state = lua.lua_state()](RenderSettings &self) {
					sol::state_view sv(lua_state);
					const auto &c = self.GetChain();
					sol::table out = sv.create_table();
					for (size_t i = 0; i < c.size(); ++i) {
						sol::table e = sv.create_table();
						e["effectName"] = c[i].effectName;
						e["enabled"] = c[i].enabled;
						out[static_cast<int>(i + 1)] = e;
					}
					return out;
				},
				"ClearChain", &RenderSettings::ClearChain,
				"AddEffect", [](RenderSettings &self, const std::string &name, sol::optional<bool> enabled) {
					self.AddEffect(name, enabled.value_or(true));
				},
				"RemoveEffect", &RenderSettings::RemoveEffect,
				"MoveEffect", &RenderSettings::MoveEffect,
				"CopyChainFrom", &RenderSettings::CopyChainFrom,
				"SetEffectEnabled", &RenderSettings::SetEffectEnabled,
				"GetWindParams", &RenderSettings::GetWindParams,
				"SetWindParams", &RenderSettings::SetWindParams);

			// --- PostProcessRegistry -----------------------------------------
			// Exposed as a Lua table so scripts can call
			//   PostProcess.LoadFromDirectory("Resource/PostProcess")
			// once at startup. The C++ side owns the actual map;
			// Lua only calls into it.
			// --- Launcher flags ------------------------------------------------
			// Read-only view of the launcher's --flags for scripts:
			//   Launcher.GetFlag("auto_confirm") / ("auto_focus")
			sol::table launcher_tbl = lua.create_named_table("Launcher");
			launcher_tbl["GetFlag"] = [lua_state = lua.lua_state()](const std::string &name) -> sol::object {
				sol::state_view sv(lua_state);
				if (!s_launcher_options) return sol::nil;
				if (name == "auto_confirm") return sol::make_object(sv, s_launcher_options->auto_confirm);
				if (name == "auto_focus") return sol::make_object(sv, s_launcher_options->auto_focus);
				return sol::nil;
			};

			sol::table pp_tbl = lua.create_named_table("PostProcess");
			pp_tbl["LoadFromDirectory"] = [](const std::string &dir) {
				return fury::PostProcessRegistry::LoadFromDirectory(dir);
			};
			pp_tbl["Clear"] = []() {
				fury::PostProcessRegistry::Clear();
			};
			pp_tbl["GetAll"] = [lua_state = lua.lua_state()]() {
				sol::state_view sv(lua_state);
				std::vector<fury::PostProcessEffect::Ptr> all =
					fury::PostProcessRegistry::GetAll();
				sol::table out = sv.create_table();
				int i = 1;
				for (auto &e : all) {
					out[i++] = e;
				}
				return out;
			};

			// --- FileUtil (free functions in a Lua table) ---------------------
			sol::table fu_tbl = lua.create_named_table("FileUtil");
			fu_tbl["GetAbsPath"] = sol::overload(
				static_cast<std::string(*)()>(&FileUtil::GetAbsPath),
				[](const std::string &source) { return FileUtil::GetAbsPath(source, false); },
				static_cast<std::string(*)(const std::string&, bool)>(&FileUtil::GetAbsPath));
			fu_tbl["FileExist"] = &FileUtil::FileExist;
			fu_tbl["LoadString"] = [](const std::string& path) -> sol::optional<std::string> {
				std::string text;
				if (!FileUtil::LoadString(path, text)) return sol::nullopt;
				return text;
			};
			// Bind separate, distinctly-named functions for each Serializable subtype.
			// sol2's overload resolution from Lua usertype to a C++ shared_ptr<Base>
			// is fragile in v3.5; concrete signatures sidestep that.
			fu_tbl["LoadSceneFromCompressedFile"] = [](const std::shared_ptr<Scene> &s, const std::string &p) {
				return FileUtil::LoadCompressedFile(s, p);
			};
			fu_tbl["LoadPipelineFromFile"] = [](const std::shared_ptr<Pipeline> &p, const std::string &path) {
				return FileUtil::LoadFile(p, path);
			};
			// Save Scenes back to disk. Used by `Save Scene As` in Demo.lua's
			// File menu. SaveFile -> human-readable JSON; SaveCompressedFile -> LZ4 .bin.
			fu_tbl["SaveFile"] = [](const std::shared_ptr<Scene> &s, const std::string &p) {
				return FileUtil::SaveFile(s, p);
			};
			fu_tbl["SaveCompressedFile"] = [](const std::shared_ptr<Scene> &s, const std::string &p) {
				return FileUtil::SaveCompressedFile(s, p);
			};
			// Pick the underlying serializer by lowercased path
			// extension (.json -> SaveFile, .bin -> SaveCompressedFile).
			// The single dispatch point used by the editor and the CLI.
			fu_tbl["SaveByExtension"] = [](const std::shared_ptr<Scene> &s, const std::string &p) {
				return FileUtil::SaveByExtension(s, p);
			};
			fu_tbl["SerializeSceneToString"] = [](const std::shared_ptr<Scene> &s) {
				return FileUtil::SerializeToString(s);
			};
			fu_tbl["DeserializeSceneFromString"] = [](const std::shared_ptr<Scene> &s, const std::string &json) {
				return FileUtil::DeserializeFromString(s, json);
			};
			// Compare two saved scene documents and report the differing
			// fields. Reads .json directly and decompresses .bin, so the
			// two formats compare against each other.
			fu_tbl["CompareSceneFiles"] = [](const std::string &a, const std::string &b,
				sol::this_state ts) -> sol::table {
				sol::state_view lua(ts);
				return DiffToTable(lua, SceneCompare::DiffFiles(a, b));
			};
			// Enumerate a directory, with an optional case-insensitive extension
			// filter (a Lua array of strings like {".gltf", ".fbx"}). Hidden
			// files (leading '.') and subdirectories are excluded. Returns
			// a Lua array of relative filenames (no path prefix). Empty array
			// on missing path (with a warning logged).
			fu_tbl["ListDirectory"] = [lua_state = lua.lua_state()](const std::string &path, sol::object filter_obj) {
				sol::state_view sv(lua_state);
				sol::table out = sv.create_table();
				std::vector<std::string> filters;
				if (filter_obj.valid() && filter_obj.get_type() == sol::type::table)
				{
					sol::table t = filter_obj;
					for (size_t i = 1; i <= t.size(); ++i)
					{
						auto e = t.get<std::string>(i);
						std::transform(e.begin(), e.end(), e.begin(),
							[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
						filters.push_back(e);
					}
				}
				std::error_code ec;
				if (!std::filesystem::exists(path, ec) || ec)
				{
					FURYW << "FileUtil.ListDirectory: path '" << path << "' does not exist";
					return out;
				}
				int idx = 1;
				for (const auto &entry : std::filesystem::directory_iterator(path, ec))
				{
					if (!entry.is_regular_file(ec)) continue;
					std::string name = entry.path().filename().string();
					if (name.empty() || name[0] == '.') continue;
					if (!filters.empty())
					{
						std::string ext = entry.path().extension().string();
						std::transform(ext.begin(), ext.end(), ext.begin(),
							[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
						bool match = false;
						for (const auto &f : filters)
							if (ext == f) { match = true; break; }
						if (!match) continue;
					}
					out[idx++] = name;
				}
				return out;
			};

			// File copy (asset bake/populate scripts relocate textures).
			fu_tbl["CopyFile"] = [](const std::string &from, const std::string &to) -> bool {
				std::error_code ec;
				std::filesystem::copy_file(from, to,
					std::filesystem::copy_options::overwrite_existing, ec);
				if (ec)
				{
					FURYW << "FileUtil.CopyFile: " << from << " -> " << to << ": " << ec.message();
					return false;
				}
				return true;
			};

			// --- Importer (runtime asset import: glTF / FBX / engine scene) -
			sol::table importer_tbl = lua.create_named_table("Importer");
#if !PLATFORM_EMSCRIPTEN
			// Maps the optional `normal_mode` arg ("smooth" | "flat",
			// default smooth) onto GltfImporter::Options.
			auto make_import_opts = [](const sol::optional<std::string> &normal_mode) {
				GltfImporter::Options opts;
				if (normal_mode && *normal_mode == "flat")
					opts.normal_gen = GltfImporter::Options::NormalGen::Flat;
				else if (normal_mode && *normal_mode != "smooth")
					FURYW << "Importer: unknown normal_mode '" << *normal_mode << "' (expected smooth|flat); using smooth";
				// Mesh weld/dedup: on by default, opt-out via the editor's
				// "Optimize Mesh" import flag. In the headless/CLI build the
				// Editor stub returns the default (true), so CLI imports
				// always optimize.
				opts.optimize_mesh = Editor::GetImportFlag("optimize_mesh", true);
				// HDR-aware material translation (opsx camera-postprocess-hdr
				// task 5.2): when the active pipeline is in HDR mode, the
				// importer maps glTF metallic/roughness/normal/occlusion onto
				// the material's PBR slots instead of discarding them.
				opts.hdr_target = Pipeline::Active && Pipeline::Active->IsHDRMode();
				return opts;
			};
			// Import a .gltf or .glb into a fresh Scene::Ptr. Returns nil on
			// error (logged via FURYE before return). The Scene's working_dir
			// is the input file's directory so relative texture URIs resolve.
			// Optional 2nd arg: normal generation mode "smooth" (default) or "flat".
			importer_tbl["LoadGltf"] = [make_import_opts](const std::string &path, sol::optional<std::string> normal_mode) -> std::shared_ptr<Scene> {
				try
				{
					auto slash = path.find_last_of("/\\");
					std::string working = (slash == std::string::npos) ? std::string{} : path.substr(0, slash + 1);
					return GltfImporter::Import(path, path, working, make_import_opts(normal_mode));
				}
				catch (const std::exception &e)
				{
					FURYE << "Importer.LoadGltf threw: " << e.what();
					return nullptr;
				}
			};
			// Import an .fbx through the FBX2glTF subprocess + the glTF importer.
			// Cleans up the intermediate .glb in tempdir on success. Blocks for
			// the duration of the FBX2glTF run (no progress reporting in v1).
			// Optional 2nd arg: normal generation mode "smooth" (default) or "flat".
			importer_tbl["LoadFbx"] = [make_import_opts](const std::string &path, sol::optional<std::string> normal_mode) -> std::shared_ptr<Scene> {
				try
				{
					// FBX2glTF writes its intermediate .glb to a temp dir; the
					// directory is cleaned up after the importer consumes it.
					// Embedded image bytes flow through Texture::CreateFromMemory
					// (no on-disk extraction at import time).
					std::string tmpdir;
					try { tmpdir = (std::filesystem::temp_directory_path()
						/ "fury_runtime_fbx").string(); }
					catch (...) { tmpdir = "/tmp/fury_runtime_fbx"; }
					std::error_code ec;
					std::filesystem::create_directories(tmpdir, ec);
					auto res = FbxConverter::Convert(path, tmpdir);
					if (!res.ok())
					{
						FURYE << "Importer.LoadFbx: FBX2glTF failed (exit " << res.exit_code
							<< "): " << res.stderr_capture;
						return nullptr;
					}
					auto slash = path.find_last_of("/\\");
					std::string working = (slash == std::string::npos) ? std::string{} : path.substr(0, slash + 1);
					auto scene = GltfImporter::Import(res.output_path, path, working, make_import_opts(normal_mode));
					std::filesystem::remove(res.output_path, ec);
					return scene;
				}
				catch (const std::exception &e)
				{
					FURYE << "Importer.LoadFbx threw: " << e.what();
					return nullptr;
				}
			};
#endif
			// Convenience: pick the right loader based on file extension.
			// Recognized: .json (LoadFile), .bin (LoadCompressedFile),
			// .gltf/.glb (LoadGltf), .fbx (LoadFbx). Anything else -> nil.
			// Optional 2nd arg: normal generation mode "smooth" (default) or
			// "flat" (gltf/fbx only; native scenes ignore it).
			importer_tbl["LoadScene"] = [lua_state = lua.lua_state()](const std::string &path, sol::optional<std::string> normal_mode) -> std::shared_ptr<Scene> {
				sol::state_view sv(lua_state);
				auto dot = path.find_last_of('.');
				std::string ext = (dot == std::string::npos) ? "" : path.substr(dot);
				std::transform(ext.begin(), ext.end(), ext.begin(),
					[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (ext == ".json" || ext == ".bin")
				{
					// Resolve the scene's working_dir to the directory
					// containing the input scene file. This is what the
					// engine's relative-path resolution (Texture::CreateFromImage
					// -> Scene::Path) joins texture paths against. For scenes
					// produced by `convert fbx ... .json` the textures are
					// extracted as siblings (bare filenames), so the working
					// dir must be the scene file's directory for them to
					// resolve. For hand-authored scenes that use prefixed
					// paths (e.g. "Resource/Scene/foo.jpg") the working dir
					// can still be anything that combines correctly.
					std::string working;
					{
						auto slash = path.find_last_of("/\\");
						if (slash != std::string::npos)
							working = path.substr(0, slash + 1);
					}
					if (working.empty())
						working = FileUtil::GetAbsPath();
					auto scene = Scene::Create("imported", working);
					// MeshRender::Load and friends resolve mesh/material
					// references against Scene::Active->GetEntityManager()
					// (see Scene::Manager). When the demo is mid-edit (e.g.
					// after File -> New cleared the active scene), that
					// EntityManager is empty and the load would fail with
					// "Mesh ... not found!". Swap Scene::Active to the
					// import target for the duration of the load.
					auto prev_active = Scene::Active;
					Scene::Active = scene;
					bool ok = (ext == ".json")
						? FileUtil::LoadFile(scene, path)
						: FileUtil::LoadCompressedFile(scene, path);
					Scene::Active = prev_active;
					return ok ? scene : nullptr;
				}
				if (ext == ".gltf" || ext == ".glb")
					return sv["Importer"]["LoadGltf"](path, normal_mode);
				if (ext == ".fbx")
					return sv["Importer"]["LoadFbx"](path, normal_mode);
				FURYW << "Importer.LoadScene: unsupported extension '" << ext << "'";
				return nullptr;
			};
			// Merge source -> target: append source's root children to target's
			// root and transfer source's entities into target's EntityManager
			// (duplicate-by-hashcode entries are dropped with a warning). Then
			// re-register the new subtrees with the target's SceneManager so
			// they're visible to the renderer. Returns the count of merged
			// top-level children.
			importer_tbl["MergeInto"] = [](const std::shared_ptr<Scene> &target,
				const std::shared_ptr<Scene> &source) -> int
			{
				if (!target || !source) return 0;
				int merged = 0;
				auto target_root = target->GetRootNode();
				auto source_root = source->GetRootNode();
				// Detach children from source root and attach to target root.
				// We pop them in reverse so AddChild's indexing is stable.
				while (source_root->GetChildCount() > 0)
				{
					auto child = source_root->GetChildAt(source_root->GetChildCount() - 1);
					// Drop from the source scene manager FIRST (imported
					// scenes self-register now): otherwise the discarded
					// source tree's Clear() would wipe the back-pointer
					// after the node is re-registered into the target tree.
					child->RemoveFromOcTree(true);
					source_root->RemoveChild(child);
					target_root->AddChild(child);
					++merged;
				}
				// Transfer entities. EntityManager::Add dedupes by path (and
				// uuid); same-path source entries are absorbed by the target's
				// canonical entry.
				// Textures must be transferred explicitly: Materials only
				// hold shared_ptrs to their Textures, so without this
				// transfer the imported textures are invisible to the
				// active scene's EM, and the save path's memory-backed
				// texture extraction (which iterates the EM) skips them.
				auto target_em = target->GetEntityManager();
				auto source_em = source->GetEntityManager();
				source_em->ForEach<Texture>([&](const std::shared_ptr<Texture> &t) -> bool {
					target_em->Add(t); return true;
				});
				source_em->ForEach<Material>([&](const std::shared_ptr<Material> &m) -> bool {
					target_em->Add(m); return true;
				});
				source_em->ForEach<Mesh>([&](const std::shared_ptr<Mesh> &m) -> bool {
					target_em->Add(m); return true;
				});
				source_em->ForEach<AnimationClip>([&](const std::shared_ptr<AnimationClip> &c) -> bool {
					target_em->Add(c); return true;
				});
				// ParticleSystem is a top-level asset like AnimationClip --
				// skipping it here would strand the systems in the discarded
				// source scene (content browser misses them, renderers can't
				// resolve, and a re-save drops particleSystems[]).
				source_em->ForEach<ParticleSystem>([&](const std::shared_ptr<ParticleSystem> &p) -> bool {
					target_em->Add(p); return true;
				});
				// Heightmap assets (terrain) - same stranding risk as
				// ParticleSystem: skipped transfers drop the heightmaps[]
				// array on the next save and hide the asset from pickers.
				source_em->ForEach<Heightmap>([&](const std::shared_ptr<Heightmap> &h) -> bool {
					target_em->Add(h); return true;
				});
				// OceanWaves - same stranding risk: the component holds its
				// own shared_ptr so rendering works either way, but the
				// content browser / pickers enumerate the active EM and the
				// asset goes missing.
				source_em->ForEach<OceanWaves>([&](const std::shared_ptr<OceanWaves> &w) -> bool {
					target_em->Add(w); return true;
				});
				source_em->ForEach<ProbeVolumeAsset>([&](const std::shared_ptr<ProbeVolumeAsset> &asset) -> bool {
					target_em->Add(asset); return true;
				});
				target->GetSceneManager()->AddSceneNodeRecursively(target_root);
				return merged;
			};

			// --- Gui (free functions in a Lua table) --------------------------
			sol::table gui_tbl = lua.create_named_table("Gui");
			gui_tbl["ShowDefault"]         = &Gui::ShowDefault;
			gui_tbl["Render"]              = &Gui::Render;
			gui_tbl["WantCaptureMouse"]    = &Gui::WantCaptureMouse;
			gui_tbl["WantCaptureKeyboard"] = &Gui::WantCaptureKeyboard;
			gui_tbl["Begin"]               = &Gui::Begin;
			gui_tbl["End"]                 = &Gui::End;
			gui_tbl["SliderFloat"]         = &Gui::SliderFloat;
			gui_tbl["Checkbox"]            = &Gui::Checkbox;
			gui_tbl["Button"]              = &Gui::Button;
			gui_tbl["Separator"]           = &Gui::Separator;
			gui_tbl["Text"]                = &Gui::Text;
			gui_tbl["BeginMenu"]           = &Gui::BeginMenu;
			gui_tbl["EndMenu"]             = &Gui::EndMenu;
			gui_tbl["MenuItem"]            = &Gui::MenuItem;
			// Text input. Returns the edited string (in/out shape matching
			// SliderFloat / Checkbox). The label doubles as the InputText id;
			// max_len bounds the user input.
			gui_tbl["InputText"]           = &Gui::InputText;

			// --- GameUI (RmlUi game UI) --------------------------------------
			// Documents are addressed by their load path. Rich per-document
			// work (data models, event listeners, tree walks) goes through
			// the rmlui plugin global (rmlui.contexts["main"].documents[path]).
			sol::table gameui_tbl = lua.create_named_table("GameUI");
			// Loads and returns the path on success, nil on failure.
			gameui_tbl["LoadDocument"] = [](const std::string &path) -> sol::optional<std::string> {
				if (GameUI::LoadDocument(path) == nullptr) return sol::nullopt;
				return path;
			};
			gameui_tbl["IsLoaded"]            = [](const std::string &path) { return GameUI::GetDocument(path) != nullptr; };
			gameui_tbl["Show"]                = &GameUI::ShowDocument;
			gameui_tbl["Hide"]                = &GameUI::HideDocument;
			gameui_tbl["Toggle"]              = &GameUI::ToggleDocument;
			gameui_tbl["Close"]               = &GameUI::CloseDocument;
			gameui_tbl["WantCaptureMouse"]    = &GameUI::WantCaptureMouse;
			gameui_tbl["WantCaptureKeyboard"] = &GameUI::WantCaptureKeyboard;
			// Register a Lua-side menu-bar callback. Pass nil to clear.
			gui_tbl["SetMenuBarCallback"] = [](sol::object obj) {
				if (!obj.valid() || obj.get_type() != sol::type::function)
				{
					Gui::SetMenuBarCallback({});
					return;
				}
				sol::protected_function pf = obj.as<sol::protected_function>();
				Gui::SetMenuBarCallback([pf]() {
					sol::protected_function_result r = pf();
					if (!r.valid())
					{
						sol::error err = r;
						FURYE << "Lua menu-bar callback error: " << err.what();
					}
				});
			};

			// --- Window (engine window control) ------------------------------
			// The engine no longer renders a built-in File -> Quit. Scripts
			// own the File menu and use Window.Close() to terminate the
			// engine. Idempotent.
			sol::table window_tbl = lua.create_named_table("Window");
			window_tbl["Close"] = &Gui::CloseWindow;
			// Runtime display controls (options-menu plumbing); no-op when
			// headless. fps_cap <= 0 or false uncaps.
			window_tbl["SetFpsCap"] = [](sol::object cap) {
				int fps = 0;
				if (cap.is<double>() || cap.is<int>()) fps = cap.as<int>();
				Engine::SetFpsCap(fps);
			};
			window_tbl["SetVsync"]      = &Engine::SetVsync;
			window_tbl["SetResolution"] = &Engine::SetResolution;
			window_tbl["GetResolution"] = [](lua_State *L) {
				int w = 0, h = 0;
				if (InputUtil::Instance()) InputUtil::Instance()->GetWindowSize(w, h);
				lua_pushinteger(L, w);
				lua_pushinteger(L, h);
				return 2;
			};

			// --- Editor (C++-owned editor shell, behind WITH_EDITOR) ---------
			// When WITH_EDITOR is on, scripts route File-menu policy, console
			// commands, scene tree, and camera settings through the editor.
			// When off (no -DWITH_EDITOR), every Editor.* call is a safe no-op
			// so the same script runs unchanged in both build modes.
			sol::table editor_tbl = lua.create_named_table("Editor");
#if WITH_EDITOR
			editor_tbl["SetSceneIO"] = [](sol::table tbl) {
				Editor::SceneIO io;
				if (auto v = tbl["on_new"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.on_new = [pf]() {
						sol::protected_function_result r = pf();
						if (!r.valid()) { sol::error e = r; FURYE << "Editor on_new error: " << e.what(); }
					};
				}
				if (auto v = tbl["on_open"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.on_open = [pf](const std::string& p) {
						sol::protected_function_result r = pf(p);
						if (!r.valid()) { sol::error e = r; FURYE << "Editor on_open error: " << e.what(); }
					};
				}
				if (auto v = tbl["on_import"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.on_import = [pf](const std::string& p) {
						sol::protected_function_result r = pf(p);
						if (!r.valid()) { sol::error e = r; FURYE << "Editor on_import error: " << e.what(); }
					};
				}
				if (auto v = tbl["on_save"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.on_save = [pf](const std::string& p) {
						sol::protected_function_result r = pf(p);
						if (!r.valid()) { sol::error e = r; FURYE << "Editor on_save error: " << e.what(); }
					};
				}
				if (auto v = tbl["on_save_as"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.on_save_as = [pf](const std::string& p) {
						sol::protected_function_result r = pf(p);
						if (!r.valid()) { sol::error e = r; FURYE << "Editor on_save_as error: " << e.what(); }
					};
				}
				if (auto v = tbl["scene_dir"]; v.valid() && v.get_type() == sol::type::function)
				{
					sol::protected_function pf = v;
					io.scene_dir = [pf]() -> std::string {
						sol::protected_function_result r = pf();
						if (!r.valid()) { sol::error e = r; FURYE << "Editor scene_dir error: " << e.what(); return {}; }
						sol::object obj = r;
						if (obj.is<std::string>()) return obj.as<std::string>();
						return {};
					};
				}
				Editor::SetSceneIO(std::move(io));
			};

			editor_tbl["SetSceneTreeProvider"] = [](sol::object obj) {
				if (!obj.valid() || obj.get_type() != sol::type::function)
				{
					Editor::ClearSceneTreeProvider();
					return;
				}
				sol::protected_function pf = obj.as<sol::protected_function>();
				Editor::SetSceneTreeProvider([pf]() -> Editor::TreeNode {
					Editor::TreeNode root;
					sol::protected_function_result r = pf();
					if (!r.valid()) { sol::error e = r; FURYE << "Editor tree provider error: " << e.what(); return root; }
					sol::object res = r;
					if (!res.is<sol::table>()) return root;
					std::function<void(const sol::table&, Editor::TreeNode&)> walk =
						[&](const sol::table& t, Editor::TreeNode& tn) {
							tn.name = t.get_or<std::string>("name", "");
							sol::object kids = t["children"];
							if (kids.is<sol::table>())
							{
								sol::table kt = kids;
								for (size_t i = 1; i <= kt.size(); ++i)
								{
									sol::object child = kt[i];
									if (child.is<sol::table>())
									{
										Editor::TreeNode c;
										walk(child.as<sol::table>(), c);
										tn.children.push_back(std::move(c));
									}
								}
							}
						};
					walk(res.as<sol::table>(), root);
					return root;
				});
			};

			editor_tbl["SetCommandHandler"] = [](sol::object obj) {
				if (!obj.valid() || obj.get_type() != sol::type::function)
				{
					Editor::ClearCommandHandler();
					return;
				}
				sol::protected_function pf = obj.as<sol::protected_function>();
				Editor::SetCommandHandler([pf](const std::string& line) {
					sol::protected_function_result r = pf(line);
					if (!r.valid()) { sol::error e = r; FURYE << "Editor command handler error: " << e.what(); }
				});
			};

			editor_tbl["SetFrameSelectionHandler"] = [](sol::object obj) {
				if (!obj.valid() || obj.get_type() != sol::type::function)
				{
					Editor::SetFrameSelectionHandler(nullptr);
					return;
				}
				sol::protected_function pf = obj.as<sol::protected_function>();
				Editor::SetFrameSelectionHandler([pf](SceneNode* node) {
					sol::protected_function_result r = pf(node);
					if (!r.valid()) { sol::error e = r; FURYE << "Editor frame handler error: " << e.what(); }
				});
			};

			// Editor.OpenDialog({filter=..., default_path=..., multi=...})
			//   -> string | table<string> | nil
			// Editor.SaveDialog({filter=..., default_path=..., default_name=...})
			//   -> string | nil
			//
			// `filter` is a single nfd filter spec string ("png,jpg,jpeg"
			// comma-separated extensions without leading dots, or "All"
			// for no filter). It is forwarded as one filter item whose
			// display name is "Files". On cancel or nfd error, returns
			// nil; nfd errors are logged via FURYE (no throw).
			editor_tbl["OpenDialog"] = [](sol::table opts) -> sol::object {
				sol::state_view lua = opts.lua_state();
				const std::string filter      = opts.get_or<std::string>("filter", "All");
				const std::string default_path = opts.get_or<std::string>("default_path", "");
				// `get_or<bool>` is ambiguous against sol2's two overloads
				// (T=bool/D=bool); do the lookup manually like the
				// SetCameraSettings binding.
				sol::object multi_obj = opts["multi"];
				const bool multi = (multi_obj.valid() && multi_obj.is<bool>())
								   ? multi_obj.as<bool>() : false;

#if defined(FURY_UI_TEST_HOST)
				// Test-only service: queued dialog results replace the native
				// OS dialog so unattended runs never block on (or automate) it.
				std::string injected;
				if (fury::UiTestHost::ConsumeOpenDialogResult(injected))
					return injected.empty() ? sol::nil : sol::make_object(lua, injected);
#endif

				const std::string filter_name = "Files";
				nfdu8filteritem_t filter_item;
				filter_item.name = filter_name.c_str();
				filter_item.spec = filter.c_str();
				const nfdu8char_t* default_path_c = default_path.empty() ? nullptr : default_path.c_str();

				if (multi)
				{
					const nfdpathset_t* path_set = nullptr;
					nfdresult_t r = NFD_OpenDialogMultipleU8(&path_set, &filter_item, 1, default_path_c);
					// The modal dialog can swallow the modifier key-up (e.g. Ctrl+Shift+I), leaving ImGui's KeyCtrl stuck.
					ImGui::GetIO().ClearInputKeys();
					if (r == NFD_CANCEL) return sol::nil;
					if (r != NFD_OKAY)
					{
						FURYE << "NFD_OpenDialogMultipleU8 error: "
							  << (NFD_GetError() ? NFD_GetError() : "(unknown)");
						return sol::nil;
					}
					sol::table out = lua.create_table();
					nfdpathsetsize_t count = 0;
					if (NFD_PathSet_GetCount(path_set, &count) == NFD_OKAY)
					{
						for (nfdpathsetsize_t i = 0; i < count; ++i)
						{
							nfdu8char_t* path = nullptr;
							if (NFD_PathSet_GetPathU8(path_set, i, &path) == NFD_OKAY && path)
							{
								out[i + 1] = std::string(path); // 1-indexed
								NFD_PathSet_FreePathU8(path);
							}
						}
					}
					NFD_PathSet_Free(path_set);
					return out;
				}
				else
				{
					nfdu8char_t* out_path = nullptr;
					nfdresult_t r = NFD_OpenDialogU8(&out_path, &filter_item, 1, default_path_c);
					// The modal dialog can swallow the modifier key-up (e.g. Ctrl+O), leaving ImGui's KeyCtrl stuck.
					ImGui::GetIO().ClearInputKeys();
					if (r == NFD_CANCEL) return sol::nil;
					if (r != NFD_OKAY)
					{
						FURYE << "NFD_OpenDialogU8 error: "
							  << (NFD_GetError() ? NFD_GetError() : "(unknown)");
						return sol::nil;
					}
					std::string path(out_path);
					NFD_FreePathU8(out_path);
					return sol::make_object(lua, path);
				}
			};

			editor_tbl["SaveDialog"] = [](sol::table opts) -> sol::object {
				sol::state_view lua = opts.lua_state();
				const std::string filter        = opts.get_or<std::string>("filter", "All");
				const std::string default_path = opts.get_or<std::string>("default_path", "");
				const std::string default_name = opts.get_or<std::string>("default_name", "");

#if defined(FURY_UI_TEST_HOST)
				std::string injected;
				if (fury::UiTestHost::ConsumeSaveDialogResult(injected))
					return injected.empty() ? sol::nil : sol::make_object(lua, injected);
#endif

				const std::string filter_name = "Files";
				nfdu8filteritem_t filter_item;
				filter_item.name = filter_name.c_str();
				filter_item.spec = filter.c_str();
				const nfdu8char_t* default_path_c = default_path.empty() ? nullptr : default_path.c_str();
				const nfdu8char_t* default_name_c = default_name.empty() ? nullptr : default_name.c_str();

				nfdu8char_t* out_path = nullptr;
				nfdresult_t r = NFD_SaveDialogU8(&out_path, &filter_item, 1, default_path_c, default_name_c);
				// The modal dialog can swallow the modifier key-up (e.g. Ctrl+Shift+S), leaving ImGui's KeyCtrl stuck.
				ImGui::GetIO().ClearInputKeys();
				if (r == NFD_CANCEL) return sol::nil;
				if (r != NFD_OKAY)
				{
					FURYE << "NFD_SaveDialogU8 error: "
						  << (NFD_GetError() ? NFD_GetError() : "(unknown)");
					return sol::nil;
				}
				std::string path(out_path);
				NFD_FreePathU8(out_path);
				return sol::make_object(lua, path);
			};

			editor_tbl["SetCameraSettings"] = [](sol::table tbl) {
				std::vector<Editor::CameraControl> out;
				sol::object controls_obj = tbl["controls"];
				if (!controls_obj.is<sol::table>()) { Editor::ClearCameraControls(); return; }
				sol::table controls = controls_obj;
				for (size_t i = 1; i <= controls.size(); ++i)
				{
					sol::object e = controls[i];
					if (!e.is<sol::table>()) continue;
					sol::table ct = e;
					Editor::CameraControl cc;
					cc.label = ct.get_or<std::string>("label", "");
					cc.kind  = ct.get_or<std::string>("kind", "slider");
					{
						sol::object mn = ct["min"];
						sol::object mx = ct["max"];
						cc.vmin = (mn.valid() && mn.is<float>()) ? mn.as<float>() : 0.0f;
						cc.vmax = (mx.valid() && mx.is<float>()) ? mx.as<float>() : 1.0f;
					}
					if (cc.kind == "checkbox")
					{
						sol::object g = ct["get"], s = ct["set"];
						if (g.is<sol::protected_function>())
						{
							sol::protected_function pf = g;
							cc.get_b = [pf]() -> bool {
								sol::protected_function_result r = pf();
								if (!r.valid()) { sol::error e = r; FURYE << "camera get error: " << e.what(); return false; }
								return ((sol::object)r).as<bool>();
							};
						}
						if (s.is<sol::protected_function>())
						{
							sol::protected_function pf = s;
							cc.set_b = [pf](bool v) {
								sol::protected_function_result r = pf(v);
								if (!r.valid()) { sol::error e = r; FURYE << "camera set error: " << e.what(); }
							};
						}
					}
					else
					{
						sol::object g = ct["get"], s = ct["set"];
						if (g.is<sol::protected_function>())
						{
							sol::protected_function pf = g;
							cc.get_f = [pf]() -> float {
								sol::protected_function_result r = pf();
								if (!r.valid()) { sol::error e = r; FURYE << "camera get error: " << e.what(); return 0.0f; }
								return ((sol::object)r).as<float>();
							};
						}
						if (s.is<sol::protected_function>())
						{
							sol::protected_function pf = s;
							cc.set_f = [pf](float v) {
								sol::protected_function_result r = pf(v);
								if (!r.valid()) { sol::error e = r; FURYE << "camera set error: " << e.what(); }
							};
						}
					}
					out.push_back(std::move(cc));
				}
				Editor::SetCameraControls(std::move(out));
			};

			editor_tbl["Log"]                 = [](const std::string& level, const std::string& text) {
				Editor::Log(level.c_str(), text.c_str());
			};
		editor_tbl["GetSelectedSceneNode"] = []() -> SceneNode* { return Editor::GetSelectedSceneNode(); };
		editor_tbl["SetSelectedSceneNode"] = [](sol::object node_obj) {
			if (!node_obj.valid() || node_obj.get_type() == sol::type::nil
				|| node_obj.get_type() == sol::type::lua_nil)
				Editor::SetSelectedSceneNode(nullptr);
			else
				Editor::SetSelectedSceneNode(node_obj.as<SceneNode*>());
		};
		// Multi-select accessor: returns a Lua table of SceneNode*
		// usertypes in anchor-first order. The C++ side keeps the full
		// set in Editor::GetSelectionSet(); we copy each entry into a
		// new table so user scripts that mutate the table don't see
		// the set through a live reference.
		editor_tbl["GetSelection"] = [](sol::this_state s) -> sol::table {
			sol::state_view sview(s);
			const auto &set = fury::Editor::GetSelectionSet();
			sol::table t = sview.create_table();
			for (size_t i = 0; i < set.members.size(); ++i)
				t[i + 1] = set.members[i];
			return t;
		};
		editor_tbl["ClearSelection"] = []() { fury::Editor::ClearSelection(); };
		editor_tbl["SetWindowVisible"]    = [](const std::string &name, bool v) { Editor::SetWindowVisible(name.c_str(), v); };
		editor_tbl["GetWindowVisible"]    = [](const std::string& name) -> bool { return Editor::GetWindowVisible(name.c_str()); };
		editor_tbl["IsPickInFlight"]      = []() -> bool { return Editor::IsPickInFlight(); };
		editor_tbl["IsViewportHovered"]   = []() -> bool { return Editor::IsViewportHovered(); };
		editor_tbl["IsViewportContentHovered"] = []() -> bool { return Editor::IsViewportContentHovered(); };
			editor_tbl["SetImportFlag"]       = [](const std::string& name, bool v) { Editor::SetImportFlag(name.c_str(), v); };
			editor_tbl["GetImportFlag"]       = sol::overload(
				[](const std::string& name) -> bool { return Editor::GetImportFlag(name.c_str(), false); },
				[](const std::string& name, bool d) -> bool { return Editor::GetImportFlag(name.c_str(), d); });
			// Queued Yes/No modal (EditorConfirmDialog.h) -- the Lua
			// callback fires exactly once with true (Yes) / false (No/Esc).
			editor_tbl["RequestConfirmDialog"] = [](const std::string& title, const std::string& message,
													sol::protected_function cb) {
				auto invoke = [cb](bool yes) mutable {
					if (!cb.valid()) return;
					sol::protected_function_result r = cb(yes);
					if (!r.valid()) { sol::error e = r; FURYE << "confirm dialog callback error: " << e.what(); }
				};
				// --auto-confirm: fire the default (Yes) selection
				// immediately so headless runs never block on a modal.
				if (s_launcher_options && s_launcher_options->auto_confirm)
				{
					invoke(true);
					return;
				}
				Editor::RequestConfirmDialog(title, message, std::move(invoke));
			};
			editor_tbl["SetCurrentScene"]     = [](const std::string& path, bool is_native) {
				Editor::SetCurrentScene(path, is_native);
			};
			editor_tbl["ClearCurrentScene"]   = []() { Editor::ClearCurrentScene(); };
			editor_tbl["GetCurrentScenePath"] = []() -> std::string { return Editor::GetCurrentScenePath(); };
			// Scene dirty tracking. Marked by every inspector mutation
			// and cleared by the save path on success.
			editor_tbl["MarkSceneDirty"]      = []() { Editor::MarkSceneDirty(); };
			editor_tbl["ClearSceneDirty"]     = []() { Editor::ClearSceneDirty(); };

			// Gizmo controls -- optional power-user surface; the editor
			// works without scripts touching these. Unknown name strings
			// are silently ignored at the C++ layer.
			editor_tbl["SetGizmoMode"]        = [](const std::string& name) { Editor::SetGizmoMode(name.c_str()); };
			editor_tbl["SetGizmoSpace"]       = [](const std::string& name) { Editor::SetGizmoSpace(name.c_str()); };
			editor_tbl["SetSnapEnabled"]      = [](bool v) { Editor::SetSnapEnabled(v); };
			editor_tbl["GetGizmoMode"]        = []() -> std::string { return Editor::GetGizmoMode(); };
			editor_tbl["GetGizmoSpace"]       = []() -> std::string { return Editor::GetGizmoSpace(); };
			editor_tbl["GetSnapEnabled"]      = []() -> bool { return Editor::GetSnapEnabled(); };

			// Automation hooks: open per-asset editor windows by asset
			// name -- verification scripts use these to screenshot the
			// editors headlessly (no window-picker plumbing needed).
			editor_tbl["OpenParticleEditor"]  = [](const std::string& name) {
				if (!Scene::Active) return;
				if (auto em = Scene::Active->GetEntityManager())
					if (auto ps = em->Get<ParticleSystem>(name))
						Editor::OpenParticleEditor(ps);
			};
			editor_tbl["OpenMeshEditor"]      = [](const std::string& name) {
				if (!Scene::Active) return;
				if (auto em = Scene::Active->GetEntityManager())
					if (auto mesh = em->Get<Mesh>(name))
						Editor::OpenMeshEditor(mesh);
			};
			// Open the per-node BodySetup editor by node name - automation/
			// verification scripts use this to open the window without
			// driving the inspector button.
			editor_tbl["OpenBodySetupEditor"] = [](const std::string& nodeName) {
				if (!Scene::Active || !Scene::Active->GetRootNode()) return;
				if (auto node = Scene::Active->GetRootNode()->FindChildRecursively(nodeName))
					Editor::OpenBodySetupEditor(node);
			};
			editor_tbl["OpenTerrainEditor"] = [](const std::string& nodeName) {
				if (!Scene::Active || !Scene::Active->GetRootNode()) return;
				if (auto node = Scene::Active->GetRootNode()->FindChildRecursively(nodeName))
					Editor::OpenTerrainEditor(node);
			};
			editor_tbl["OpenSkyEditor"] = [](const std::string& nodeName) {
				if (!Scene::Active || !Scene::Active->GetRootNode()) return;
				if (auto node = Scene::Active->GetRootNode()->FindChildRecursively(nodeName))
					Editor::OpenSkyEditor(node);
			};
#else
			// No-op stubs so user scripts that reference Editor.* compose
			// with both build modes. Each accepts and discards arguments.
			editor_tbl["SetSceneIO"]            = [](sol::object) {};
			editor_tbl["SetSceneTreeProvider"]  = [](sol::object) {};
			editor_tbl["SetCommandHandler"]     = [](sol::object) {};
			editor_tbl["SetFrameSelectionHandler"] = [](sol::object) {};
			editor_tbl["OpenDialog"]            = [](sol::object) -> sol::object { return sol::nil; };
			editor_tbl["SaveDialog"]            = [](sol::object) -> sol::object { return sol::nil; };
			editor_tbl["SetCameraSettings"]     = [](sol::object) {};
			editor_tbl["Log"]                   = [](sol::object, sol::object) {};
		editor_tbl["GetSelectedSceneNode"]  = []() -> sol::object { return sol::nil; };
		editor_tbl["SetSelectedSceneNode"]  = [](sol::object) {};
		editor_tbl["GetSelection"]          = [](sol::this_state) { return sol::object(sol::nil); };
		editor_tbl["ClearSelection"]        = [](sol::object) {};
		editor_tbl["SetWindowVisible"]      = [](sol::object, sol::object) {};
		editor_tbl["GetWindowVisible"]      = [](sol::object) -> bool { return false; };
		editor_tbl["IsPickInFlight"]        = []() -> bool { return false; };
		editor_tbl["IsViewportHovered"]     = []() -> bool { return false; };
		editor_tbl["IsViewportContentHovered"] = []() -> bool { return false; };
			editor_tbl["SetImportFlag"]         = [](sol::object, sol::object) {};
			editor_tbl["GetImportFlag"]         = sol::overload(
				[](sol::object) -> bool { return false; },
				[](sol::object, bool d) -> bool { return d; });
			editor_tbl["RequestConfirmDialog"]  = [](sol::object, sol::object, sol::object) {};
			editor_tbl["SetCurrentScene"]       = [](sol::object, sol::object) {};
			editor_tbl["ClearCurrentScene"]     = []() {};
			editor_tbl["GetCurrentScenePath"]   = []() -> std::string { return {}; };
			editor_tbl["MarkSceneDirty"]        = [](sol::object) {};
			editor_tbl["ClearSceneDirty"]       = []() {};

			// Gizmo no-ops for non-editor builds: same surface as the
			// editor path so user scripts compose without #ifdefs.
			editor_tbl["SetGizmoMode"]          = [](sol::object) {};
			editor_tbl["SetGizmoSpace"]         = [](sol::object) {};
			editor_tbl["SetSnapEnabled"]        = [](bool) {};
			editor_tbl["GetGizmoMode"]          = []() -> std::string { return "translate"; };
			editor_tbl["GetGizmoSpace"]         = []() -> std::string { return "world"; };
			editor_tbl["GetSnapEnabled"]        = []() -> bool { return false; };
			editor_tbl["OpenParticleEditor"]    = [](sol::object) {};
			editor_tbl["OpenMeshEditor"]        = [](sol::object) {};
			editor_tbl["OpenTerrainEditor"]     = [](sol::object) {};
			editor_tbl["OpenSkyEditor"]         = [](sol::object) {};
#endif

			// --- RenderUtil (singleton; draw-call counters for headless
			// perf assertions) -------------------------------------------
			lua.new_usertype<RenderUtil>("RenderUtil",
				sol::no_constructor,
				"GetDrawCall", &RenderUtil::GetDrawCall,
				"GetTriangleCount", &RenderUtil::GetTriangleCount);
			lua["RenderUtil"]["Instance"] = []() { return RenderUtil::Instance(); };

			// --- InputUtil (singleton, polling-style accessors) ---------------
			// Enums are exposed as plain integer tables (Key, MouseButton) so
			// users can extend them by adding lua["Key"]["F11"] = ... lines
			// without touching sol2's typed-enum machinery.
			lua.new_usertype<InputUtil>("InputUtil",
				sol::no_constructor,
				"GetKeyDown",
					[](InputUtil &self, int key) {
						return self.GetKeyDown(KeyFromScriptValue(key));
					},
				"GetMouseDown",
					sol::overload(
						[](InputUtil &self) { return self.GetMouseDown(); },
						[](InputUtil &self, int btn) {
							return self.GetMouseDown(MouseButtonFromScriptValue(btn));
						}),
				"GetMousePosition",
					[](InputUtil &self) {
						auto p = self.GetMousePosition();
						return std::make_tuple(p.first, p.second);
					},
				"GetMouseWheel",    &InputUtil::GetMouseWheel,
				"GetWindowFocused", &InputUtil::GetWindowFocused,
				// Cursor grab/visibility for game UI and fps look.
				"SetCursorGrabbed",  &InputUtil::SetCursorGrabbed,
				"GetCursorGrabbed",  &InputUtil::GetCursorGrabbed,
				"SetCursorVisible",  &InputUtil::SetCursorVisible,
				"ConsumeMouseDelta",
					[](InputUtil &self) {
						const auto d = self.ConsumeMouseDelta();
						return std::make_tuple(d.first, d.second);
					},
				"AddMouseDelta",
					[](InputUtil &self, int dx, int dy) {
						self.AddMouseDelta(dx, dy);
					},
				"GetWindowSize",
					[](InputUtil &self) {
						int w = 0, h = 0;
						self.GetWindowSize(w, h);
						return std::make_tuple(w, h);
					});
			lua["InputUtil"]["Instance"] = []() { return InputUtil::Instance(); };

			// Joystick polling lives in JoyInputUtil. id is the canonical joystick
			// joystick index (0..7); state is refreshed each frame by
			// Engine::Update.
			lua.new_usertype<JoyInputUtil>("JoyInputUtil",
				sol::no_constructor,
				"PollState", &JoyInputUtil::PollState,
				"IsConnected", &JoyInputUtil::IsConnected,
				"GetButtonCount", &JoyInputUtil::GetButtonCount,
				"IsButtonDown",
					[](JoyInputUtil &self, unsigned int id, unsigned int button) {
						return self.IsButtonDown(id, button);
					},
				"WasButtonPressed",
					[](JoyInputUtil &self, unsigned int id, unsigned int button) {
						return self.WasButtonPressed(id, button);
					},
				"GetAxis",
					[](JoyInputUtil &self, unsigned int id, int axis) {
						return self.GetAxis(id, static_cast<unsigned int>(axis));
					});
			lua["JoyInputUtil"] = lua.create_named_table("JoyInputUtil");
			lua["JoyInputUtil"]["Instance"] = []() { return JoyInputUtil::Instance(); };
			lua["JoyInputUtil"]["MaxJoysticks"] = static_cast<int>(JoyInputUtil::MaxJoysticks);
			lua["JoyInputUtil"]["MaxButtons"] = static_cast<int>(JoyInputUtil::MaxButtons);
			lua["JoyInputUtil"]["MaxAxes"] = static_cast<int>(JoyInputUtil::MaxAxes);

			// XInput-style button names. Non-XInput pads may need a remap.
			sol::table gp_tbl = lua.create_named_table("GamepadButton");
			gp_tbl["A"]     = static_cast<int>(JoyInputUtil::Button::A);
			gp_tbl["B"]     = static_cast<int>(JoyInputUtil::Button::B);
			gp_tbl["X"]     = static_cast<int>(JoyInputUtil::Button::X);
			gp_tbl["Y"]     = static_cast<int>(JoyInputUtil::Button::Y);
			gp_tbl["LB"]    = static_cast<int>(JoyInputUtil::Button::LB);
			gp_tbl["RB"]    = static_cast<int>(JoyInputUtil::Button::RB);
			gp_tbl["BACK"]  = static_cast<int>(JoyInputUtil::Button::BACK);
			gp_tbl["START"] = static_cast<int>(JoyInputUtil::Button::START);
			gp_tbl["L3"]    = static_cast<int>(JoyInputUtil::Button::L3);
			gp_tbl["R3"]    = static_cast<int>(JoyInputUtil::Button::R3);

			// --- Key / MouseButton enum tables --------------------------------
			sol::table key_tbl = lua.create_named_table("Key");
			key_tbl["A"] = KeyToScriptValue(Key::A);
			key_tbl["B"] = KeyToScriptValue(Key::B);
			key_tbl["C"] = KeyToScriptValue(Key::C);
			key_tbl["D"] = KeyToScriptValue(Key::D);
			key_tbl["E"] = KeyToScriptValue(Key::E);
			key_tbl["F"] = KeyToScriptValue(Key::F);
			key_tbl["G"] = KeyToScriptValue(Key::G);
			key_tbl["H"] = KeyToScriptValue(Key::H);
			key_tbl["I"] = KeyToScriptValue(Key::I);
			key_tbl["J"] = KeyToScriptValue(Key::J);
			key_tbl["K"] = KeyToScriptValue(Key::K);
			key_tbl["L"] = KeyToScriptValue(Key::L);
			key_tbl["M"] = KeyToScriptValue(Key::M);
			key_tbl["N"] = KeyToScriptValue(Key::N);
			key_tbl["O"] = KeyToScriptValue(Key::O);
			key_tbl["P"] = KeyToScriptValue(Key::P);
			key_tbl["Q"] = KeyToScriptValue(Key::Q);
			key_tbl["R"] = KeyToScriptValue(Key::R);
			key_tbl["S"] = KeyToScriptValue(Key::S);
			key_tbl["T"] = KeyToScriptValue(Key::T);
			key_tbl["U"] = KeyToScriptValue(Key::U);
			key_tbl["V"] = KeyToScriptValue(Key::V);
			key_tbl["W"] = KeyToScriptValue(Key::W);
			key_tbl["X"] = KeyToScriptValue(Key::X);
			key_tbl["Y"] = KeyToScriptValue(Key::Y);
			key_tbl["Z"] = KeyToScriptValue(Key::Z);
			key_tbl["Num0"] = KeyToScriptValue(Key::Num0);
			key_tbl["Num1"] = KeyToScriptValue(Key::Num1);
			key_tbl["Num2"] = KeyToScriptValue(Key::Num2);
			key_tbl["Num3"] = KeyToScriptValue(Key::Num3);
			key_tbl["Num4"] = KeyToScriptValue(Key::Num4);
			key_tbl["Num5"] = KeyToScriptValue(Key::Num5);
			key_tbl["Num6"] = KeyToScriptValue(Key::Num6);
			key_tbl["Num7"] = KeyToScriptValue(Key::Num7);
			key_tbl["Num8"] = KeyToScriptValue(Key::Num8);
			key_tbl["Num9"] = KeyToScriptValue(Key::Num9);
			key_tbl["Space"]     = KeyToScriptValue(Key::Space);
			key_tbl["LShift"]    = KeyToScriptValue(Key::LShift);
			key_tbl["RShift"]    = KeyToScriptValue(Key::RShift);
			key_tbl["LControl"]  = KeyToScriptValue(Key::LControl);
			key_tbl["RControl"]  = KeyToScriptValue(Key::RControl);
			key_tbl["LAlt"]      = KeyToScriptValue(Key::LAlt);
			key_tbl["RAlt"]      = KeyToScriptValue(Key::RAlt);
			key_tbl["Up"]        = KeyToScriptValue(Key::Up);
			key_tbl["Down"]      = KeyToScriptValue(Key::Down);
			key_tbl["Left"]      = KeyToScriptValue(Key::Left);
			key_tbl["Right"]     = KeyToScriptValue(Key::Right);
			key_tbl["Escape"]    = KeyToScriptValue(Key::Escape);
			key_tbl["Enter"]     = KeyToScriptValue(Key::Enter);
			key_tbl["Tab"]       = KeyToScriptValue(Key::Tab);
			key_tbl["Backspace"] = KeyToScriptValue(Key::Backspace);

			sol::table mb_tbl = lua.create_named_table("MouseButton");
			mb_tbl["Left"]   = MouseButtonToScriptValue(MouseButton::Left);
			mb_tbl["Right"]  = MouseButtonToScriptValue(MouseButton::Right);
			mb_tbl["Middle"] = MouseButtonToScriptValue(MouseButton::Middle);

			// --- JoystickAxis enum table -------------------------------------
			// Used with JoyInputUtil.GetAxis(id, JoystickAxis.X).
			sol::table ja_tbl = lua.create_named_table("JoystickAxis");
			ja_tbl["X"]    = 0;
			ja_tbl["Y"]    = 1;
			ja_tbl["Z"]    = 2;
			ja_tbl["R"]    = 3;
			ja_tbl["U"]    = 4;
			ja_tbl["V"]    = 5;
			ja_tbl["PovX"] = 6;
			ja_tbl["PovY"] = 7;

#if PLATFORM_EMSCRIPTEN
			sol::table web_tbl = lua.create_named_table("Web");
			web_tbl["Fatal"] = [](const std::string& phase, const std::string& message) {
				EM_ASM({ window.Fury.fatal(UTF8ToString($0), UTF8ToString($1)); }, phase.c_str(), message.c_str());
				emscripten_cancel_main_loop();
			};
			web_tbl["Mark"] = [](const std::string& name) {
				EM_ASM({ window.Fury.mark(UTF8ToString($0)); }, name.c_str());
			};
#endif

			// --- Engine.run ---------------------------------------------------
			// The launcher injects the active PlatformWindow into lua["__window"];
			// we read it back and dispatch to Engine::Run.
			//
			// Lua signature: Engine.run(callbacks [, options])
			//   callbacks: { on_init, on_update, on_fixed_update, on_shutdown }
			//   options:   { max_fps, gui_scale, gui_font_scale, dpi_aware_override }
			sol::table engine_tbl = lua.create_named_table("Engine");
			engine_tbl["SetTracyEnabled"] = &Engine::SetTracyEnabled;
			// Global render clock (WIND shaders); SetTime pins it for
			// headless sway screenshots.
			engine_tbl["GetTime"] = &Engine::GetTime;
			engine_tbl["SetTime"] = &Engine::SetTime;
			// Active RHI backend name (after any fallback), and the platform's
			// supported list -- for game-side options menus (startup-only
			// switching; a change applies at next launch).
			engine_tbl["GetRhiBackend"] = []() -> std::string {
				return GRHIDevice != nullptr ? RHI::BackendToString(GRHIDevice->GetBackend()) : "none";
			};
			engine_tbl["GetSupportedRhiBackends"] = [](sol::this_state s) {
				sol::state_view l(s);
				sol::table t = l.create_table();
				int i = 1;
				for (const auto &name : RHI::GetSupportedBackendNames())
					t[i++] = name;
				return t;
			};

			sol::table console_tbl = lua.create_named_table("Console");
			console_tbl["Execute"] = [](const std::string& line) {
				ConsoleResult result = Console::Execute(line);
				const char* status = result.status == ConsoleStatus::Success ? "success" :
					(result.status == ConsoleStatus::Error ? "error" : "unhandled");
				return std::make_tuple(std::string(status), result.text);
			};
			// Applies a boot scene's config entry before Engine.run: a
			// live write with the scene source, rejected once the startup
			// window is closed.
			console_tbl["SetStartup"] = [](const std::string& name, const std::string& value) {
				auto& console = ConsoleManager::Instance();
				const ConsoleResult result = console.StartupWindowOpen()
					? console.Set(name, value, ConsoleSetBy::Scene)
					: ConsoleResult::Error("The startup window is closed");
				const char* status = result.status == ConsoleStatus::Success ? "success" :
					(result.status == ConsoleStatus::Error ? "error" : "unhandled");
				return std::make_tuple(std::string(status), result.text);
			};
			// Current value of a console variable, or nil when the name is
			// not a registered variable.
			console_tbl["Get"] = [](sol::this_state state, const std::string& name) -> sol::object {
				auto entry = ConsoleManager::Instance().Find(name);
				std::string value;
				std::string error;
				if (!entry || entry->Descriptor().kind != ConsoleKind::Variable || !entry->GetValue(value, error))
					return sol::nil;
				return sol::make_object(sol::state_view(state), value);
			};
			console_tbl["GetOutput"] = [](sol::this_state state) {
				sol::state_view lua(state);
				sol::table output = lua.create_table();
				int index = 1;
				for (const std::string& line : Console::RecentOutput()) output[index++] = line;
				return output;
			};
			console_tbl["Submit"] = [](const std::string& line) { Console::Submit(line); };
			console_tbl["ClearOutput"] = []() { Console::ClearOutput(); };

			sol::table backend_tbl = lua.create_named_table("AssetBackend");
			backend_tbl["MountPak"] = [](const std::string& path) {
				std::string error;
				bool mounted = AssetBackend::MountPak(path, error);
				return std::make_tuple(mounted, error);
			};
			backend_tbl["MountedBootEntry"] = [] { return AssetBackend::MountedBootEntry(); };

			sol::table streaming_tbl = lua.create_named_table("Streaming");
			// Starts the runtime explicitly; the r.streaming variables only
			// reconfigure a runtime that is already running.
			streaming_tbl["Configure"] = [](bool enabled) {
				AssetStreamingConfig config = AssetStreamingRuntime::Configuration();
				config.enabled = enabled;
				std::string error;
				if (!config.Validate(error)) return std::make_tuple(false, error);
				AssetStreamingRuntime::Configure(config);
				return std::make_tuple(true, error);
			};
			streaming_tbl["GetConfig"] = [](sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager) return sol::nil;
				const AssetStreamingConfig& config = manager->Configuration();
				sol::state_view lua(s);
				sol::table out = lua.create_table();
				out["enabled"] = AssetStreamingRuntime::Enabled();
				out["separate_pools"] = config.separate_pools;
				out["pool_mib"] = config.pool_mib;
				out["texture_pool_mib"] = config.texture_pool_mib;
				out["mesh_pool_mib"] = config.mesh_pool_mib;
				out["base_texture_size"] = config.base_texture_size;
				out["queue_requests"] = config.queue_requests;
				out["queue_mib"] = config.queue_mib;
				out["completion_requests"] = config.completion_requests;
				out["completion_mib"] = config.completion_mib;
				out["upload_requests"] = config.upload_requests;
				out["upload_mib"] = config.upload_mib;
				out["promote_threshold"] = config.promote_threshold;
				out["evict_threshold"] = config.evict_threshold;
				out["dwell_seconds"] = config.dwell_seconds;
				out["hidden_grace_seconds"] = config.hidden_grace_seconds;
				out["paused"] = manager->Paused();
				out["force_full_detail"] = manager->FullDetailForced();
				return out;
			};
			streaming_tbl["Pause"] = [] { if (auto manager = AssetStreamingRuntime::Manager()) manager->Pause(); };
			streaming_tbl["Shutdown"] = [] { AssetStreamingRuntime::Shutdown(); };
			streaming_tbl["Resume"] = [] { if (auto manager = AssetStreamingRuntime::Manager()) manager->Resume(); };
			streaming_tbl["ForceFullDetail"] = [](bool enabled) {
				if (auto manager = AssetStreamingRuntime::Manager()) manager->ForceFullDetail(enabled);
			};
			streaming_tbl["ResizePools"] = [](bool separate, uint64_t sharedMiB, uint64_t textureMiB, uint64_t meshMiB) {
				if (auto manager = AssetStreamingRuntime::Manager())
				{
					manager->Pump(Engine::GetTime());
					manager->ResizePools(separate, sharedMiB, textureMiB, meshMiB);
				}
			};
			streaming_tbl["Flush"] = [](sol::optional<bool> fullDetail) { AssetStreamingRuntime::Flush(fullDetail.value_or(false)); };
			streaming_tbl["Pump"] = [] { AssetStreamingRuntime::Pump(Engine::GetTime()); };
			streaming_tbl["IsIdle"] = [] {
				auto manager = AssetStreamingRuntime::Manager();
				return manager && manager->IsIdle();
			};
			streaming_tbl["GetPoolStats"] = [](const std::string& kind, sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager || (kind != "texture" && kind != "mesh")) return sol::nil;
				AssetStreamPoolStats stats = manager->PoolStats(kind == "texture" ? AssetStreamKind::Texture : AssetStreamKind::Mesh);
				sol::state_view lua(s);
				sol::table out = lua.create_table();
				out["configured_bytes"] = stats.configuredBytes;
				out["resident_bytes"] = stats.residentBytes;
				out["resident_cpu_bytes"] = stats.residentCpuBytes;
				out["resident_rhi_bytes"] = stats.residentRhiBytes;
				out["base_bytes"] = stats.baseBytes;
				out["reserved_bytes"] = stats.reservedBytes;
				out["peak_bytes"] = stats.peakBytes;
				out["queued_read_bytes"] = stats.queuedReadBytes;
				out["queued_upload_bytes"] = stats.queuedUploadBytes;
				out["queued_reads"] = stats.queuedReads;
				out["queued_uploads"] = stats.queuedUploads;
				out["deferred_releases"] = stats.deferredReleases;
				out["over_budget"] = stats.overBudget;
				return out;
			};
			streaming_tbl["GetCounters"] = [](sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager) return sol::nil;
				AssetStreamCounters counters = manager->Counters();
				sol::state_view lua(s);
				sol::table out = lua.create_table();
				out["requests"] = counters.requests;
				out["completions"] = counters.completions;
				out["promotions"] = counters.promotions;
				out["evictions"] = counters.evictions;
				out["cancellations"] = counters.cancellations;
				out["failures"] = counters.failures;
				out["upload_failures"] = counters.uploadFailures;
				out["stale_results"] = counters.staleResults;
				out["deferred_releases"] = counters.deferredReleases;
				return out;
			};
			auto residencyTable = [](sol::this_state s, const AssetResidency& residency) {
				sol::state_view lua(s);
				sol::table out = lua.create_table();
				out["state"] = static_cast<int>(residency.state);
				out["desired_level"] = residency.desiredLevel;
				out["resident_finest"] = residency.residentFinest;
				out["generation"] = residency.generation;
				out["last_visible_frame"] = residency.lastVisibleFrame;
				out["committed_cpu_bytes"] = residency.committedCpuBytes;
				out["committed_rhi_bytes"] = residency.committedRhiBytes;
				out["failures"] = residency.failures;
				out["demand"] = residency.demand;
				out["base_ready"] = residency.baseReady;
				out["pending"] = residency.pending;
				out["last_error"] = residency.lastError;
				sol::table levels = lua.create_table();
				for (size_t i = 0; i < residency.residentLevels.size(); ++i) levels[i] = residency.residentLevels[i];
				out["resident_levels"] = levels;
				return out;
			};
			streaming_tbl["GetTextureResidency"] = [residencyTable](const Texture::Ptr& texture, sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager || !texture || !texture->IsStreamed()) return sol::nil;
				sol::table out = residencyTable(s, manager->Residency(texture->GetStreamRegistration().key));
				out["source_width"] = texture->GetWidth();
				out["source_height"] = texture->GetHeight();
				if (auto rhi = texture->GetRHITexture())
				{
					const RHITextureDesc& desc = rhi->GetDesc();
					out["rhi_width"] = desc.Width;
					out["rhi_height"] = desc.Height;
					out["rhi_mip_levels"] = desc.MipLevels;
					out["sampler_base_mip"] = desc.Sampler.BaseMipLevel;
					out["sampler_max_mip"] = desc.Sampler.MaxMipLevel;
				}
				return sol::make_object(sol::state_view(s), out);
			};
			streaming_tbl["GetMeshResidency"] = [residencyTable](const Mesh::Ptr& mesh, sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager || !mesh || !mesh->IsStreamed()) return sol::nil;
				return sol::make_object(sol::state_view(s), residencyTable(s, manager->Residency(mesh->GetStreamRegistration().key)));
			};
			streaming_tbl["GetResidency"] = [residencyTable](const std::string& key, sol::this_state s) -> sol::object {
				auto manager = AssetStreamingRuntime::Manager();
				if (!manager) return sol::nil;
				return sol::make_object(sol::state_view(s), residencyTable(s, manager->Residency(key)));
			};
			engine_tbl["run"] = [lua](sol::table cb_table, sol::optional<sol::table> opt_table) {
				PlatformWindow* window = lua["__window"].get<PlatformWindow*>();
				if (!window)
				{
					FURYE << "Engine.run: __window is not set; the launcher must inject it before calling Engine.run.";
					return;
				}
				EngineCallbacks cb;
				cb.OnInit         = WrapVoid(cb_table["on_init"]);
				cb.OnUpdate       = WrapFloat(cb_table["on_update"]);
				cb.OnFixedUpdate  = WrapVoid(cb_table["on_fixed_update"]);
				cb.OnShutdown     = WrapVoid(cb_table["on_shutdown"]);

				EngineOptions opts;
				if (s_launcher_options)
				{
					opts.streaming = s_launcher_options->streaming;
					opts.streaming_cli_overrides = s_launcher_options->streaming_overrides;
				}
				if (opt_table)
				{
					sol::table o = *opt_table;
					// max_fps: accept number, or boolean false -> 0.
					sol::object mf = o["max_fps"];
					if (mf.valid())
					{
						if (mf.get_type() == sol::type::boolean)
							opts.max_fps = mf.as<bool>() ? opts.max_fps : 0;
						else if (mf.get_type() == sol::type::number)
							opts.max_fps = mf.as<int>();
					}
					opts.gui_scale      = o.get_or("gui_scale", opts.gui_scale);
					opts.gui_font_scale = o.get_or("gui_font_scale", opts.gui_font_scale);
					opts.dpi_aware_override = o.get_or("dpi_aware_override", opts.dpi_aware_override);
					// tracy = false shuts the profiler down for this run
					// (no-op when Tracy is not compiled in).
					sol::object tracy = o["tracy"];
					if (tracy.valid() && tracy.get_type() == sol::type::boolean)
						ConfigLayers::Instance().Remember("r.tracy", tracy.as<bool>() ? "1" : "0", ConsoleSetBy::LuaStartup);
					// render_thread = false forces the synchronous render
					// path (debug). Resolution order lives in
					// RenderThread::ResolveEnabled.
					sol::object rt = o["render_thread"];
					if (rt.valid() && rt.get_type() == sol::type::boolean)
						opts.render_thread = rt.as<bool>() ? 1 : 0;
					// rhi = "vulkan" requests a backend; resolution order
					// lives in RHI::ResolveBackend.
					sol::object rhi = o["rhi"];
					if (rhi.valid() && rhi.get_type() == sol::type::string)
						opts.rhi = rhi.as<std::string>();
					size_t streamingOptionCount = 0;
					const char* const* streamingOptions = AssetStreamingOptionNames(streamingOptionCount);
					for (size_t i = 0; i < streamingOptionCount; ++i)
					{
						const char* name = streamingOptions[i];
						if (opts.streaming_cli_overrides.find(name) != opts.streaming_cli_overrides.end())
							continue;
						sol::object value = o[name];
						if (!value.valid())
							continue;
						std::string text;
						if (value.get_type() == sol::type::boolean)
							text = value.as<bool>() ? "1" : "0";
						else if (value.get_type() == sol::type::number)
						{
							std::ostringstream stream;
							stream << value.as<double>();
							text = stream.str();
						}
						else if (value.get_type() == sol::type::string)
							text = value.as<std::string>();
						else
							continue;
						std::string error;
						if (!SetAssetStreamingOption(opts.streaming, name, text, error))
						{
							FURYE << "Engine.run: " << error;
						}
						else
						{
							opts.streaming_lua_overrides.insert(name);
						}
					}
				}

				// Layer launcher-supplied options over the script's. Launcher
				// wins for the screenshot fields (those are user-facing flags
				// that the script has no business overriding); the script's
				// values for max_fps / gui_scale stay intact.
				if (s_launcher_options && !s_launcher_options->screenshot_path.empty())
				{
					opts.screenshot_path = s_launcher_options->screenshot_path;
					opts.screenshot_frame = s_launcher_options->screenshot_frame;
					opts.exit_code_out = &s_launcher_options->exit_code;
				}
				if (s_launcher_options && !s_launcher_options->screenshot_series_path.empty())
				{
					opts.screenshot_series_path = s_launcher_options->screenshot_series_path;
					opts.series_count = s_launcher_options->series_count;
					opts.series_interval = s_launcher_options->series_interval;
					opts.screenshot_frame = s_launcher_options->screenshot_frame;
					opts.exit_code_out = &s_launcher_options->exit_code;
				}

				if (s_launcher_options && !s_launcher_options->gpu_dump_dir.empty())
				{
					opts.gpu_dump_dir = s_launcher_options->gpu_dump_dir;
					opts.gpu_dump_frame = s_launcher_options->gpu_dump_frame;
					opts.exit_code_out = &s_launcher_options->exit_code;
				}

				// CLI --render-thread=0|1 wins over env and lua (resolution
				// order in RenderThread::ResolveEnabled).
				if (s_launcher_options && s_launcher_options->render_thread != -1)
					RenderThread::SetCommandLineOverride(s_launcher_options->render_thread);

				// CLI --rhi=<backend> wins over env, lua and ini (resolution
				// order in RHI::ResolveBackend).
				if (s_launcher_options && !s_launcher_options->rhi.empty())
					RHI::SetCommandLineBackend(s_launcher_options->rhi);

#if PLATFORM_EMSCRIPTEN
				if (!Engine::BeginRun(*window, cb, opts))
					FURYE << "Engine.run: initialization failed";
#else
				Engine::Run(*window, cb, opts);

				// Clear the menu-bar callback before sol::state destruction;
				// the bound sol::protected_function holds a Lua-state ref that
				// would dangle otherwise.
				Gui::SetMenuBarCallback({});
#if WITH_EDITOR
				// Same hazard for Editor's Lua-captured callbacks.
				Editor::ClearSceneIO();
				Editor::ClearSceneTreeProvider();
				Editor::ClearCommandHandler();
				Editor::ClearCameraControls();
#endif
#endif
			};

			lua["ClusterLodTest"] = lua.create_table();
			lua["ClusterLodTest"]["BuildShared"] = [](sol::table meshes, sol::this_state s) {
				sol::state_view lua(s);
				sol::table report = lua.create_table();
				report["reference_count"] = meshes.size();
				report["unique_mesh_count"] = 0;
				report["build_count"] = 0;
				report["ok"] = false;
				std::set<const Mesh *> unique;
				std::shared_ptr<Mesh> source;
				for (std::size_t i = 1; i <= meshes.size(); ++i)
				{
					std::shared_ptr<Mesh> mesh = meshes.get<std::shared_ptr<Mesh>>(i);
					if (!mesh)
					{
						report["error"] = "null mesh reference";
						return report;
					}
					unique.insert(mesh.get());
					if (!source)
						source = std::move(mesh);
				}
				report["unique_mesh_count"] = unique.size();
				if (!source || unique.size() != 1)
				{
					report["error"] = "expected one shared mesh";
					return report;
				}

				const uint64_t source_hash = MeshContentHash(source.get());
				const ClusterLodBuildOptions options;
				ClusterLodBuildResult built = BuildClusterLod(*source, options);
				report["build_count"] = 1;
				report["source_unchanged"] = source_hash == MeshContentHash(source.get());
				report["source_vertex_count"] = source->Positions.Data.size() / 3;
				report["source_submesh_count"] = source->GetSubMeshCount();
				std::size_t source_triangles = 0;
				for (unsigned int i = 0; i < source->GetSubMeshCount(); ++i)
					source_triangles += source->GetSubMeshAt(i)->Indices.Data.size() / 3;
				report["source_triangle_count"] = source_triangles;
				if (!built)
				{
					report["error"] = built.error;
					return report;
				}

				const ClusterLodAsset &asset = *built.asset;
				report["cluster_count"] = asset.clusters.size();
				report["group_count"] = asset.groups.size();
				std::size_t lod0_triangles = 0;
				std::uint32_t max_level = 0;
				std::vector<std::size_t> material_triangles(source->GetSubMeshCount(), 0);
				ClusterLodSphere root_bounds;
				bool has_bounds = false;
				for (const ClusterLodCluster &cluster : asset.clusters)
				{
					max_level = std::max(max_level, cluster.level);
					if (cluster.level != 0)
						continue;
					lod0_triangles += cluster.index_count / 3;
					material_triangles[cluster.material_index] += cluster.index_count / 3;
					root_bounds = has_bounds ? ClusterLodMerge(root_bounds, cluster.bounds) : cluster.bounds;
					has_bounds = true;
				}
				report["lod0_triangle_count"] = lod0_triangles;
				report["leaf_cluster_count"] = std::count_if(asset.clusters.begin(), asset.clusters.end(),
					[](const ClusterLodCluster &cluster) { return cluster.level == 0; });
				report["max_level"] = max_level;
				sol::table materials = lua.create_table();
				for (std::size_t i = 0; i < material_triangles.size(); ++i)
					materials[i + 1] = material_triangles[i];
				report["material_triangles"] = materials;

				ClusterLodSelectionParams params;
				params.camera_position[0] = root_bounds.center[0];
				params.camera_position[1] = root_bounds.center[1];
				params.camera_position[2] = root_bounds.center[2] + root_bounds.radius * 3.0f + 1.0f;
				params.projection_scale = 100.0f;
				sol::table thresholds = lua.create_table();
				sol::table cut_triangles = lua.create_table();
				sol::table cut_cluster_counts = lua.create_table();
				bool cuts_valid = true;
				const float values[] = { 0.0f, 0.001f, 0.01f, 0.1f, 1.0f, 10.0f, 100.0f, 1e6f };
				for (std::size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
				{
					params.error_threshold = values[i];
					const auto selected = SelectClusterLodCut(asset, params);
					std::string error;
					cuts_valid = cuts_valid && ValidateClusterLodCut(asset, selected, error);
					std::size_t triangles = 0;
					for (std::uint32_t cluster : selected)
						triangles += asset.clusters[cluster].index_count / 3;
					thresholds[i + 1] = values[i];
					cut_triangles[i + 1] = triangles;
					cut_cluster_counts[i + 1] = selected.size();
				}
				report["cut_thresholds"] = thresholds;
				report["cut_triangles"] = cut_triangles;
				report["cut_cluster_counts"] = cut_cluster_counts;
				report["cuts_valid"] = cuts_valid;
				report["ok"] = true;
				return report;
			};
			lua["ClusterLodTest"]["BuildAndStore"] = [](std::shared_ptr<Mesh> mesh,
				const std::string &root, sol::this_state s) {
				sol::state_view lua(s);
				sol::table report = lua.create_table();
				report["ok"] = false;
				if (!mesh)
				{
					report["error"] = "null mesh";
					return report;
				}
				ClusterLodBuildResult built = BuildClusterLod(*mesh, ClusterLodBuildOptions());
				if (!built)
				{
					report["error"] = built.error;
					return report;
				}
				ClusterLodDescriptor descriptor;
				descriptor.content_hash = MeshContentHash(mesh.get());
				descriptor.options = built.asset->options;
				descriptor.enabled = true;
				DdcStore ddc(root);
				std::string error;
				if (!StoreClusterLodPayload(ddc, *built.asset, descriptor,
					mesh->Positions.Data.size() / 3, error))
				{
					report["error"] = error;
					return report;
				}
				ClusterLodPayloadResult loaded = LoadClusterLodPayload(descriptor,
					mesh->Positions.Data.size() / 3, ddc, error);
				if (!loaded)
				{
					report["error"] = error;
					return report;
				}
				mesh->SetClusterLodDescriptor(descriptor);
				mesh->SetClusterLodAsset(loaded.asset);
				report["key"] = MakeClusterLodPayloadKey(descriptor);
				report["cluster_count"] = loaded.asset->clusters.size();
				report["group_count"] = loaded.asset->groups.size();
				report["ok"] = true;
				return report;
			};
			lua["ClusterLodTest"]["Load"] = [](std::shared_ptr<Mesh> mesh,
				const std::string &root, sol::this_state s) {
				sol::state_view lua(s);
				sol::table report = lua.create_table();
				report["ok"] = false;
				const ClusterLodDescriptor *descriptor = mesh ? mesh->GetClusterLodDescriptor() : nullptr;
				if (!descriptor)
				{
					report["error"] = "mesh has no cluster descriptor";
					return report;
				}
				if (descriptor->content_hash != MeshContentHash(mesh.get()))
				{
					report["error"] = "stale cluster descriptor source hash";
					return report;
				}
				DdcStore ddc(root);
				std::string error;
				ClusterLodPayloadResult loaded = LoadClusterLodPayload(*descriptor,
					mesh->Positions.Data.size() / 3, ddc, error);
				if (!loaded)
				{
					report["error"] = error;
					return report;
				}
				mesh->SetClusterLodAsset(loaded.asset);
				report["cluster_count"] = loaded.asset->clusters.size();
				report["group_count"] = loaded.asset->groups.size();
				report["ok"] = true;
				return report;
			};
			lua["ClusterLodTest"]["Inspect"] = [](std::shared_ptr<Mesh> mesh, sol::this_state s) {
				sol::state_view lua(s);
				sol::table report = lua.create_table();
				const ClusterLodDescriptor *descriptor = mesh ? mesh->GetClusterLodDescriptor() : nullptr;
				const auto asset = mesh ? mesh->GetClusterLodAsset() : nullptr;
				report["has_descriptor"] = descriptor != nullptr;
				report["has_payload"] = asset != nullptr;
				report["cluster_count"] = asset ? asset->clusters.size() : 0;
				report["group_count"] = asset ? asset->groups.size() : 0;
				if (descriptor)
					report["key"] = MakeClusterLodPayloadKey(*descriptor);
				return report;
			};
			lua["ClusterLodTest"]["Prepare"] = [](std::shared_ptr<Mesh> mesh,
				const std::string &root, sol::this_state s) {
				sol::state_view lua(s);
				sol::table report = lua.create_table();
				bool cache_hit = false;
				std::string error;
#if PLATFORM_EMSCRIPTEN
				const bool ok = false;
				error = "cluster LOD import is host-only";
#else
				DdcStore ddc(root);
				const bool ok = PrepareClusterLodForImport(mesh, ddc, cache_hit, error);
#endif
				report["ok"] = ok;
				report["cache_hit"] = cache_hit;
				report["error"] = error;
				if (mesh && mesh->GetClusterLodDescriptor())
					report["key"] = MakeClusterLodPayloadKey(*mesh->GetClusterLodDescriptor());
				return report;
			};
			lua["ClusterLodTest"]["DetachPayload"] = [](Mesh &mesh) {
				mesh.SetClusterLodAsset(nullptr);
			};
			lua["ClusterLodTest"]["ClearDescriptor"] = [](Mesh &mesh) {
				mesh.ClearClusterLodDescriptor();
			};

			// --- Mesh --------------------------------------------------------
			// Buffer accessors round-trip through flat Lua tables
			// (`{x0,y0,z0,x1,y1,z1,...}`) per design decision D6. The
			// `sol::as_container` route was considered but it complicates the
			// agent-facing API with ownership / lifetime semantics that an
			// LLM is unlikely to write correctly on the first try. Plain
			// tables round-trip cleanly and are easy to reason about.
			lua.new_usertype<SubMesh>("SubMesh",
				sol::no_constructor,
				"Create", &SubMesh::Create);
			lua["SubMesh"]["SetIndices"] = [](SubMesh &submesh, sol::table t) {
				SubMesh* target = &submesh;
				if (auto owner = submesh.GetOwner())
				{
					unsigned int index = owner->GetSubMeshCount();
					for (unsigned int i = 0; i < owner->GetSubMeshCount(); ++i)
						if (owner->GetSubMeshAt(i).get() == &submesh)
							index = i;
					if (!AssetStreamingRuntime::MaterializeMesh(owner)) return;
					if (index < owner->GetSubMeshCount())
						target = owner->GetSubMeshAt(index).get();
				}
				target->Indices.Data.clear();
				target->Indices.Data.reserve(t.size());
				for (std::size_t i = 1; i <= t.size(); ++i)
					target->Indices.Data.push_back(t.get<unsigned int>(i));
			};

			lua.new_usertype<Mesh>("Mesh",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"GetName", &Mesh::GetName,
				// Entity::SetName returns size_t (the unchanged UUID hash)
				// which sol2 refuses to marshal - wrap and discard it.
				"SetName", [](Mesh &m, const std::string &name) { m.SetName(name); },
				"GetAABB", &Mesh::GetAABB,
				"IsSkinnedMesh", &Mesh::IsSkinnedMesh,
				"IsStreamed", &Mesh::IsStreamed,
				"IsStreamPinned", &Mesh::IsStreamPinned,
				"IsStreamResident", &Mesh::IsStreamResident,
				"GetStreamDetail", &Mesh::GetStreamDetail,
				"GetJointCount", &Mesh::GetJointCount,
				"GetJointAt", &Mesh::GetJointAt,
				"CalculateAABB", sol::overload(
					static_cast<void(Mesh::*)()>(&Mesh::CalculateAABB),
					static_cast<void(Mesh::*)(const Vector4 &, const Vector4 &)>(&Mesh::CalculateAABB)),
				"CalculateSkinnedWorldAABB", &Mesh::CalculateSkinnedWorldAABB,
				"GetCastShadows", &Mesh::GetCastShadows,
				"SetCastShadows", &Mesh::SetCastShadows,
				"AddSubMesh", &Mesh::AddSubMesh,
				// Submesh accessors.
				"GetSubmeshCount", &Mesh::GetSubMeshCount,
				// LOD chain accessors -- direct mirror of Mesh.h:227-236.
				"GetLodCount", &Mesh::GetLodCount,
				"GetLodMesh",  &Mesh::GetLodMesh,
				"GetLodThreshold", &Mesh::GetLodThreshold,
				"IsLodBillboard", &Mesh::IsLodBillboard,
				"GetBillboardMaterial", &Mesh::GetBillboardMaterial,
				"ClearLodChain", &Mesh::ClearLodChain);

			// Flat-table round-trip helpers. Done outside the usertype literal
			// because the getters need access to the `lua` state_view to build
			// the result table. The setters accept the same flat shape.
			lua["Mesh"]["GetPositions"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Positions.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetPositions"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.Positions.Data.clear();
				m.Positions.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.Positions.Data.push_back(t.get<float>(i));
				// mark dirty so the next draw re-uploads the channel
				m.Positions.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetNormals"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Normals.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetNormals"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.Normals.Data.clear();
				m.Normals.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.Normals.Data.push_back(t.get<float>(i));
				// mark dirty so the next draw re-uploads the channel
				m.Normals.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetUVs"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.UVs.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetUVs"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.UVs.Data.clear();
				m.UVs.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.UVs.Data.push_back(t.get<float>(i));
				// mark dirty so the next draw re-uploads the channel
				m.UVs.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetTangents"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Tangents.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			// Vertex colors (wind weights on kraut trees) -- same flat
			// vec4-float table shape as the other channels.
			lua["Mesh"]["GetColors"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Colors.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["GetColorCount"] = [](Mesh &m) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return size_t(0);
				return m.Colors.Data.size() / 4;
			};
			lua["Mesh"]["SetTangents"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.Tangents.Data.clear();
				m.Tangents.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.Tangents.Data.push_back(t.get<float>(i));
				// mark dirty so the next draw re-uploads the channel
				m.Tangents.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetBoneIds"] = [](const Mesh &m, sol::this_state s) -> sol::table {
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.IDs.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetBoneIds"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.IDs.Data.clear();
				m.IDs.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.IDs.Data.push_back(t.get<unsigned int>(i));
				// mark dirty so the next draw re-uploads the channel
				m.IDs.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetBoneWeights"] = [](const Mesh &m, sol::this_state s) -> sol::table {
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Weights.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetBoneWeights"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.Weights.Data.clear();
				m.Weights.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.Weights.Data.push_back(t.get<float>(i));
				// mark dirty so the next draw re-uploads the channel
				m.Weights.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetIndices"] = [](Mesh &m, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				const auto &data = m.Indices.Data;
				for (size_t i = 0; i < data.size(); ++i)
					t[i + 1] = data[i];
				return t;
			};
			lua["Mesh"]["SetIndices"] = [](Mesh &m, sol::table t) {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return;
				m.Indices.Data.clear();
				m.Indices.Data.reserve(t.size());
				for (size_t i = 1; i <= t.size(); ++i)
					m.Indices.Data.push_back(t.get<unsigned int>(i));
				// mark dirty so the next draw re-uploads the channel
				m.Indices.SetDirty();
				m.SetDirty();  // mesh-level (Buffer base): BindMesh gates UpdateBuffer on this
			};
			lua["Mesh"]["GetSubmeshIndices"] = [](Mesh &m, unsigned int i, sol::this_state s) -> sol::table {
				if (!AssetStreamingRuntime::MaterializeMesh(m.shared_from_this())) return sol::table();
				sol::state_view lua(s);
				sol::table t = lua.create_table();
				auto sub = m.GetSubMeshAt(i);
				if (!sub) return t;
				const auto &data = sub->Indices.Data;
				for (size_t k = 0; k < data.size(); ++k)
					t[k + 1] = data[k];
				return t;
			};
			// LOD chain setter: accepts parallel arrays (meshes, thresholds)
			// plus an optional billboard-flags table (nil = clear flags, the
			// pre-kraut behavior). Mirrors Mesh::SetLodMeshes' validation:
			// sizes must match and thresholds must be non-increasing -- the
			// C++ side enforces and logs FURYE on mismatch, so we forward
			// and trust.
			lua["Mesh"]["SetLodMeshes"] = [](Mesh &m, sol::table meshes_tbl, sol::table thresholds_tbl, sol::optional<sol::table> flags_tbl) {
				std::vector<std::shared_ptr<Mesh>> meshes;
				std::vector<float> thresholds;
				std::vector<bool> flags;
				meshes.reserve(meshes_tbl.size());
				for (size_t i = 1; i <= meshes_tbl.size(); ++i)
					meshes.push_back(meshes_tbl.get<std::shared_ptr<Mesh>>(i));
				thresholds.reserve(thresholds_tbl.size());
				for (size_t i = 1; i <= thresholds_tbl.size(); ++i)
					thresholds.push_back(thresholds_tbl.get<float>(i));
				if (flags_tbl)
				{
					flags.reserve(flags_tbl->size());
					for (size_t i = 1; i <= flags_tbl->size(); ++i)
						flags.push_back(flags_tbl->get<bool>(i));
				}
				m.SetLodMeshes(meshes, thresholds, flags);
			};

			// --- Texture ---------------------------------------------------
			lua.new_usertype<Texture>("Texture",
				sol::no_constructor,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"GetName", &Texture::GetName,
				"GetFilePath", &Texture::GetFilePath,
				"GetWidth", &Texture::GetWidth,
				"GetHeight", &Texture::GetHeight,
				"IsSRGB", &Texture::IsSRGB,
				"IsContentValid", &Texture::IsContentValid,
				"IsStreamed", &Texture::IsStreamed,
				"IsResident", &Texture::IsResident,
				"GetStreamResidentLevel", &Texture::GetStreamResidentLevel,
				"SetFilePathAndSRGB", &Texture::SetFilePathAndSRGB);

			// --- Material ----------------------------------------------------
			// GetUniform returns number/table/nil based on the underlying
			// uniform type. SetUniform infers the type from the Lua value's
			// shape: number -> Uniform1f, integer-valued number -> Uniform1ui,
			// 3-element table -> Uniform3f, 4-element table -> Uniform4f.
			lua.new_usertype<Material>("Material",
				// Material.Create(name) -- for scripts that build test/demo
				// content programmatically (scene imports own materials
				// otherwise).
				"Create", &Material::Create,
				sol::base_classes, sol::bases<Entity, Serializable>(),
				"GetName", &Material::GetName,
				"SetName", [](Material &m, const std::string &name) { m.SetName(name); },
				"IsOpaque", &Material::GetOpaque,
				"SetOpaque", &Material::SetOpaque,
				"GetAlphaMode", [](const Material &mat) { return static_cast<int>(mat.GetAlphaMode()); },
				"SetAlphaMode", [](Material &mat, int mode) { mat.SetAlphaMode(static_cast<AlphaMode>(mode)); },
				"GetTwoSided", &Material::GetTwoSided,
				"SetTwoSided", &Material::SetTwoSided,
				"GetWindEnabled", &Material::GetWindEnabled,
				"SetWindEnabled", &Material::SetWindEnabled,
				"GetPreZ", &Material::GetPreZ,
				"SetPreZ", &Material::SetPreZ,
				"GetTextureCount", &Material::GetTextureCount,
				"GetTexture", [](const Material &mat, const std::string &key, sol::this_state s) -> sol::object {
					auto tex = mat.GetTexture(key);
					if (!tex) return sol::nil;
					return sol::make_object(sol::state_view(s), tex->GetFilePath());
				},
				// Flip the sRGB flag on the material's embedded texture object
				// (the one the renderer actually samples); Texture::Save then
				// emits "srgb": <flag> for the embedded record.
				"SetTextureSRGB", [](Material &mat, const std::string &key, bool srgb) {
					if (auto tex = mat.GetTexture(key))
						if (tex->IsSRGB() != srgb && !tex->GetFilePath().empty())
							tex->CreateFromImage(tex->GetFilePath(), srgb, tex->GetMipmap());
				},
				"GetTextureSRGB", [](const Material &mat, const std::string &key) -> bool {
					auto tex = mat.GetTexture(key);
					return tex && tex->IsSRGB();
				},
				"SetTexture", [](Material &mat, const std::string &key, const std::string &path) -> Texture::Ptr {
					auto tex = Texture::Create(key);
					// Resolve/decode on the game thread; CreateFromImage queues the
					// upload before the next frame submission when threaded.
					tex->CreateFromImage(path, true, true);
					mat.SetTexture(key, tex);
					return tex;
				},
				"GetUniform", [](Material &mat, const std::string &key, sol::this_state s) -> sol::object {
					auto u = mat.GetUniform(key);
					if (!u) return sol::nil;
					sol::state_view lua(s);
					// Uniform<int,1> -> integer; Uniform<unsigned int,1> -> uint;
					// Uniform<float,N> -> number for N==1, table for N>1.
					if (auto p = std::dynamic_pointer_cast<Uniform<int, 1>>(u))
						return sol::make_object(lua, p->GetDataAt(0));
					if (auto p = std::dynamic_pointer_cast<Uniform<unsigned int, 1>>(u))
						return sol::make_object(lua, p->GetDataAt(0));
					if (auto p = std::dynamic_pointer_cast<Uniform<float, 1>>(u))
						return sol::make_object(lua, p->GetDataAt(0));
					if (auto p = std::dynamic_pointer_cast<Uniform<float, 2>>(u)) {
						sol::table t = lua.create_table();
						t[1] = p->GetDataAt(0);
						t[2] = p->GetDataAt(1);
						return sol::object(t);
					}
					if (auto p = std::dynamic_pointer_cast<Uniform<float, 3>>(u)) {
						sol::table t = lua.create_table();
						t[1] = p->GetDataAt(0);
						t[2] = p->GetDataAt(1);
						t[3] = p->GetDataAt(2);
						return sol::object(t);
					}
					if (auto p = std::dynamic_pointer_cast<Uniform<float, 4>>(u)) {
						sol::table t = lua.create_table();
						t[1] = p->GetDataAt(0);
						t[2] = p->GetDataAt(1);
						t[3] = p->GetDataAt(2);
						t[4] = p->GetDataAt(3);
						return sol::object(t);
					}
					return sol::nil;
				},
				"SetUniform", [](Material &mat, const std::string &key, sol::object value) {
					if (value.is<float>() || value.is<double>())
					{
						auto u = Uniform<float, 1>::Create({ static_cast<float>(value.as<double>()) });
						mat.SetUniform(key, u);
						return;
					}
					if (value.is<int>() || value.is<unsigned int>())
					{
						auto u = Uniform<unsigned int, 1>::Create({ static_cast<unsigned int>(value.as<int>()) });
						mat.SetUniform(key, u);
						return;
					}
					if (value.is<sol::table>())
					{
						sol::table t = value;
						size_t n = t.size();
						if (n == 3)
						{
							auto u = Uniform<float, 3>::Create({
								t.get<float>(1), t.get<float>(2), t.get<float>(3) });
							mat.SetUniform(key, u);
						}
						else if (n == 4)
						{
							auto u = Uniform<float, 4>::Create({
								t.get<float>(1), t.get<float>(2),
								t.get<float>(3), t.get<float>(4) });
							mat.SetUniform(key, u);
						}
						else if (n == 2)
						{
							auto u = Uniform<float, 2>::Create({
								t.get<float>(1), t.get<float>(2) });
							mat.SetUniform(key, u);
						}
					}
				});

			// --- MeshUtil namespace table ------------------------------------
			// Primitive factories + mesh-processing utilities. Mirrors
			// MeshUtil.h:46-67. The "CreateCube / CreateQuad" calls below
			// produce unit primitives (centered at origin, +/-0.5 extents)
			// via the named-variants CreateCube(name, min, max). The
			// variants with min/max are exposed as CreateBox / CreateQuadBox
			// so the unit-vs-named split is unambiguous to Lua callers.
			sol::table mesh_util_tbl = lua.create_named_table("MeshUtil");
			mesh_util_tbl["CreateCube"] = [](sol::this_state s) -> std::shared_ptr<Mesh> {
				(void)s;
				return MeshUtil::CreateCube("cube",
					Vector4(-0.5f, -0.5f, -0.5f, 1.0f),
					Vector4( 0.5f,  0.5f,  0.5f, 1.0f));
			};
			mesh_util_tbl["CreateQuad"] = [](sol::this_state s) -> std::shared_ptr<Mesh> {
				(void)s;
				return MeshUtil::CreateQuad("quad",
					Vector4(-0.5f, -0.5f, 0.0f, 1.0f),
					Vector4( 0.5f,  0.5f, 0.0f, 1.0f));
			};
			mesh_util_tbl["CreateSphere"] = [](int segments) -> std::shared_ptr<Mesh> {
				int seg = segments > 2 ? segments : 16;
				return MeshUtil::CreateSphere("sphere", 0.5f, seg, seg);
			};
			mesh_util_tbl["CreateIcoSphere"] = [](int subdivisions) -> std::shared_ptr<Mesh> {
				int sub = subdivisions >= 0 ? subdivisions : 1;
				return MeshUtil::CreateIcoSphere("icosphere", 0.5f, sub);
			};
			mesh_util_tbl["CreateCylinder"] = [](int segments) -> std::shared_ptr<Mesh> {
				int seg = segments > 2 ? segments : 16;
				return MeshUtil::CreateCylinder("cylinder", 0.5f, 0.5f, 1.0f, seg, 1);
			};
			// Matrix is a flat 16-element Lua table, row-major (matches the
			// engine's Matrix4 layout: m00..m33).
			mesh_util_tbl["TransformMesh"] = [](const std::shared_ptr<Mesh> &mesh, sol::table m) {
				Matrix4 mat;
				for (size_t i = 0; i < 16; ++i)
					mat.Raw[i] = m.get<float>(i + 1);
				MeshUtil::TransformMesh(mesh, mat);
			};
			mesh_util_tbl["OptimizeMesh"] = [](const std::shared_ptr<Mesh> &mesh) {
				MeshUtil::OptimizeMesh(mesh);
			};
			mesh_util_tbl["CalculateNormal"] = [](const std::shared_ptr<Mesh> &mesh) {
				MeshUtil::CalculateNormal(mesh);
			};
			mesh_util_tbl["CalculateTangent"] = [](const std::shared_ptr<Mesh> &mesh) {
				MeshUtil::CalculateTangent(mesh);
			};

			// --- Physics namespace table -------------------------------------
		// PhysicsWorld gate + helpers. SetEnabled builds/destroys bodies for
		// the loaded scene; Step(n) runs n fixed ticks synchronously (for
		// headless `fury exec` tests - no window, no Run loop). The exec
		// path skips Engine::Initialize, so enabling lazily creates the
		// world there (pure Jolt - no GL dependency).
		sol::table physics_tbl = lua.create_named_table("Physics");
		physics_tbl["SetEnabled"] = [](bool enabled, sol::optional<bool> singleThreaded) {
			if (enabled && !PhysicsWorld::Exists())
				PhysicsWorld::Initialize(singleThreaded.value_or(false));
			if (PhysicsWorld::Exists())
				PhysicsWorld::Instance()->SetSimulationEnabled(enabled);
		};
		physics_tbl["IsSingleThreaded"] = []() -> bool {
			return PhysicsWorld::Exists() && PhysicsWorld::Instance()->IsSingleThreaded();
		};
		physics_tbl["GetEnabled"] = []() -> bool {
			return PhysicsWorld::Exists() && PhysicsWorld::Instance()->IsSimulationEnabled();
		};
		physics_tbl["Step"] = [](sol::object n_obj) {
			int n = 1;
			if (n_obj.valid() && n_obj.is<int>())
				n = n_obj.as<int>();
			if (PhysicsWorld::Exists())
				PhysicsWorld::Instance()->Step(n);
		};
		physics_tbl["SetGravity"] = [](const Vector4 &gravity) {
			if (PhysicsWorld::Exists())
				PhysicsWorld::Instance()->SetGravity(gravity);
		};
		physics_tbl["GetGravity"] = []() -> Vector4 {
			return PhysicsWorld::Exists()
				? PhysicsWorld::Instance()->GetGravity()
				: Vector4(0.0f, -981.0f, 0.0f, 0.0f);
		};

		// --- MeshSimplifier namespace table ------------------------------
			// Single entry point: SimplifyMesh(mesh, opts). `opts` is a
			// plain Lua table with optional lod_count / reduction_ratio /
			// target_error / lock_borders; nil/omitted means use defaults.
			// Returns { lod_meshes = {...}, thresholds = {...} } so the
			// caller can attach via mesh:SetLodMeshes(r.lod_meshes,
			// r.thresholds).
			sol::table mesh_simplifier_tbl = lua.create_named_table("MeshSimplifier");
			mesh_simplifier_tbl["SimplifyMesh"] = [](sol::this_state s,
				const std::shared_ptr<Mesh> &mesh, sol::object opts_obj) -> sol::table
			{
				sol::state_view lua(s);
				sol::table out = lua.create_table();
				if (!mesh) return out;

				MeshSimplifyOptions opts;
				if (opts_obj.valid() && opts_obj.is<sol::table>())
				{
					sol::table t = opts_obj;
					sol::object lc = t["lod_count"];
					if (lc.valid() && lc.is<int>())       opts.lod_count       = lc.as<int>();
					sol::object rr = t["reduction_ratio"];
					if (rr.valid() && rr.is<float>())     opts.reduction_ratio = rr.as<float>();
					sol::object te = t["target_error"];
					if (te.valid() && te.is<float>())     opts.target_error    = te.as<float>();
					sol::object lb = t["lock_borders"];
					if (lb.valid() && lb.is<bool>())      opts.lock_borders    = lb.as<bool>();
					// Method: 0 = Quadric (default), 1 = Sloppy, 2 = QuadricLegacy.
					sol::object m = t["method"];
					if (m.valid() && m.is<int>())
					{
						int mi = m.as<int>();
						if (mi == 1) opts.method = MeshSimplifyOptions::Method::Sloppy;
						else if (mi == 2) opts.method = MeshSimplifyOptions::Method::QuadricLegacy;
						else opts.method = MeshSimplifyOptions::Method::Quadric;
					}
				}

				MeshSimplifyResult res = SimplifyMesh(mesh, opts);

				sol::table lods_tbl = lua.create_table();
				for (size_t i = 0; i < res.lod_meshes.size(); ++i)
					lods_tbl[i + 1] = res.lod_meshes[i];
				sol::table thr_tbl = lua.create_table();
				for (size_t i = 0; i < res.thresholds.size(); ++i)
					thr_tbl[i + 1] = res.thresholds[i];
				out["lod_meshes"] = lods_tbl;
				out["thresholds"] = thr_tbl;
				return out;
			};
		}
	}
}
