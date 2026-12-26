// Editor UI automation host. Compiled only into furye-ui-tests (the target
// defines FURY_UI_TEST_HOST); production binaries never see this file.

#if defined(FURY_UI_TEST_HOST) && WITH_EDITOR

#include "Fury/Editor/UiTestHost.h"

#include "ImGui/imgui.h"
#include "ImGui/imgui_internal.h"
#include "imgui_te_context.h"
#include "imgui_te_engine.h"
#include "imgui_te_exporters.h"
#include "imgui_te_internal.h" // ImGuiTestRunTask definition

#include "Fury/Color.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/Camera.h"
#include "Fury/ClusterLodImport.h"
#include "Fury/ClusterRenderer.h"
#include "Fury/Console.h"
#include "Fury/ConsoleFeatures.h"
#include "Fury/GpuCapture.h"
#include "Fury/DeferredPipeline.h"
#include "Fury/Editor/Editor.h"
#include "Fury/Editor/Editor3DPreview.h"
#include "Fury/Editor/EditorAssetWindows.h"
#include "Fury/Editor/EditorRenderJobs.h"
#include "Fury/Editor/EditorSceneNodePicker.h"
#include "Fury/EntityManager.h"
#include "Fury/Gui.h"
#include "Fury/Light.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshUtil.h"
#include "Fury/Pipeline.h"
#include "Fury/ProbeBakeJob.h"
#include "Fury/RenderSettings.h"
#include "Fury/RenderThread.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RuntimeDiagnostics.h"
#include "Fury/RenderUtil.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/SceneManager.h"
#include "Fury/Transform.h"
#include "Fury/Texture.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>

namespace fury
{
	namespace Editor
	{
		extern ImVec2 g_ViewportContentMin;
		extern ImVec2 g_ViewportContentSize;
		extern bool g_CaptureButtonVisible;
		extern ImRect g_CaptureButtonRect;
		extern ImRect g_PlayButtonRect;
		extern int g_CaptureOpenAttempts;
		extern int g_SelectedShadowLightIndex;
	}

	namespace UiTestHost
	{
		namespace
		{
			ImGuiTestEngine *s_Engine = nullptr;

			bool s_Active = false;
			bool s_Ran = false;
			bool s_Started = false;      // engine started + tests queued
			bool s_Finished = false;     // results exported, window closing
			bool s_FixtureReady = false; // fixture exists in the active scene
			bool s_QueuePerfGroup = false;
			int s_ExitCode = 0;
			int s_FailureSettleFrames = 0;

			std::string s_Filter;
			std::string s_ArtifactDir = "ui_test_artifacts";
			std::string s_JunitPath;
			std::string s_IniPath;
			float s_TimeoutSeconds = 120.0f;
			std::chrono::steady_clock::time_point s_StartTime;

			std::deque<std::string> s_OpenDialogResults;
			std::deque<std::string> s_SaveDialogResults;
			std::string s_LastRestartRequest;
			bool s_LastCaptureRelaunch = false;

			// Fixture asset identities (stable names; never written to disk).
			const char *kSubjectName = "UiTestSubject";   // persisted on save
			const char *kTargetName = "SmokeTarget";      // editor-only
			const char *kMeshPath = "uitest_cube.mesh";   // content-root asset

			// Exit codes: failed test 1, empty selection 2, timeout 3.
			constexpr int kExitFailed = 1;
			constexpr int kExitEmpty = 2;
			constexpr int kExitTimeout = 3;

			bool MatchArg(const char *a, const char *name, const char **value, int argc, char **argv, int &i)
			{
				const size_t n = std::strlen(name);
				if (std::strncmp(a, name, n) != 0)
					return false;
				if (a[n] == '=')
				{
					*value = a + n + 1;
					return true;
				}
				if (a[n] == '\0' && i + 1 < argc)
				{
					*value = argv[++i];
					return true;
				}
				return false;
			}

			std::string IniPath() { return s_ArtifactDir + "/imgui.ini"; }
			std::string DefaultJunitPath() { return s_ArtifactDir + "/junit.xml"; }

			std::shared_ptr<SceneNode> FindNode(const char *name)
			{
				if (!Scene::Active || !Scene::Active->GetRootNode())
					return nullptr;
				return Scene::Active->GetRootNode()->FindChildRecursively(name);
			}

			void RegisterWithSceneManager(const std::shared_ptr<SceneNode> &node)
			{
				if (Scene::Active && Scene::Active->GetSceneManager())
					Scene::Active->GetSceneManager()->AddSceneNodeRecursively(node);
			}

			std::shared_ptr<SceneNode> MakeFixtureNode(const char *name, bool editorOnly,
				const Vector4 &pos)
			{
				auto node = SceneNode::Create(name);
				node->SetEditorOnly(editorOnly);
				node->SetLocalPosition(pos);
				node->Recompose(false);
				node->AddComponent(Transform::Create());
				auto light = Light::Create();
				light->SetType(LightType::POINT);
				light->SetColor(Color(1.0f, 1.0f, 1.0f, 1.0f));
				light->SetIntensity(editorOnly ? 1.0f : 7.0f);
				light->SetCastShadows(true);
				light->CalculateAABB();
				node->AddComponent(light);
				node->Recompose(true);
				return node;
			}

			// Deterministic cube + quad LOD chain registered as a content
			// asset so the Content Browser / mesh editor have real content.
			std::shared_ptr<Mesh> MakeFixtureMesh()
			{
				auto mesh = MeshUtil::CreateCube(kMeshPath,
					Vector4(-1.0f, -1.0f, -1.0f, 1.0f), Vector4(1.0f, 1.0f, 1.0f, 1.0f));
				auto lod1 = MeshUtil::CreateQuad(std::string(kMeshPath) + "#lod1",
					Vector4(-1.0f, 0.0f, -1.0f, 1.0f), Vector4(1.0f, 0.0f, 1.0f, 1.0f));
				mesh->SetLodMeshes({lod1}, {0.5f});
				return mesh;
			}

			// Fixture pieces are re-added whenever they go missing (File ->
			// Open replaces the scene), so tests can rely on them existing.
			void EnsureFixture()
			{
				if (!Scene::Active || !Scene::Active->GetRootNode())
					return;
				auto root = Scene::Active->GetRootNode();
				if (!FindNode(kTargetName))
				{
					auto node = MakeFixtureNode(kTargetName, true, Vector4(10.0f, 20.0f, 30.0f, 1.0f));
					root->AddChild(node);
					RegisterWithSceneManager(node);
					FURYI << "[uitest] fixture node SmokeTarget created";
				}
				if (!FindNode(kSubjectName))
				{
					auto node = MakeFixtureNode(kSubjectName, false, Vector4(1.0f, 2.0f, 3.0f, 1.0f));
					root->AddChild(node);
					RegisterWithSceneManager(node);
					FURYI << "[uitest] fixture node UiTestSubject created";
				}
				if (auto em = Scene::Active->GetEntityManager())
				{
					if (!em->Get<Mesh>(kMeshPath))
					{
						em->Add<Mesh>(MakeFixtureMesh());
						FURYI << "[uitest] fixture mesh uitest_cube.mesh registered";
					}
				}
				s_FixtureReady = true;
			}

			void ExportResults()
			{
				if (s_JunitPath.empty())
					return;
				ImGuiTestEngine_ExportEx(s_Engine, ImGuiTestEngineExportFormat_JUnitXml, s_JunitPath.c_str());
				FURYI << "[uitest] JUnit written to " << s_JunitPath;
			}

			void Finish(int exitCode)
			{
				if (s_Finished)
					return;
				s_Finished = true;
				s_ExitCode = exitCode;
				if (s_Started)
				{
					// ImGuiTestEngine_Stop is deferred to Shutdown(): Stop joins and nulls the
					// test coroutine, but the engine's EndFrame hook keeps
					// resuming it on ImGui::Render calls this frame and
					// crashes. The empty queue is inert, so letting the
					// coroutine idle until shutdown is safe.
					ImGuiTestEngine_PrintResultSummary(s_Engine);
					ExportResults();
				}
				std::printf("[uitest] result: exit=%d filter='%s' junit='%s'\n",
					s_ExitCode, s_Filter.c_str(), s_JunitPath.c_str());
				std::fflush(stdout);
				// Unattended exit: close the window; the main loop unwinds and
				// Engine::Shutdown tears everything down in order.
				Gui::CloseWindow();
			}

			// Failure captures land in a cwd-relative "output/" tree; relocate
			// them into the artifact dir so runs never leave files in the
			// working directory.
			void RelocateCaptures()
			{
				std::error_code ec;
				if (!std::filesystem::exists("output", ec))
					return;
				const std::string dest = s_ArtifactDir + "/captures";
				std::filesystem::create_directories(dest, ec);
				for (std::filesystem::recursive_directory_iterator it("output", ec), end;
					 !ec && it != end; it.increment(ec))
				{
					if (!it->is_regular_file(ec))
						continue;
					const std::string target = dest + "/" + it->path().filename().string();
					std::filesystem::rename(it->path(), target, ec);
					if (ec)
					{
						ec.clear();
						std::filesystem::copy_file(it->path(), target, ec);
						std::filesystem::remove(it->path(), ec);
					}
				}
				std::filesystem::remove_all("output", ec);
			}

			// Reads the whole backbuffer and copies the requested region with
			// a vertical flip (GL origin is bottom-left; ImGui capture is
			// top-left). Runs on the presentation thread inside PostSwap.
			bool ScreenCaptureRHI(ImGuiID, int x, int y, int w, int h,
				unsigned int *pixels, void *)
			{
				if (GRHIDevice == nullptr || x < 0 || w <= 0 || h <= 0)
					return false;
				RHIPixelData data;
				if (!GRHIDevice->ReadbackBackbuffer(data) || data.Width <= 0 || data.Height <= 0)
					return false;
				for (int row = 0; row < h; ++row)
				{
					const int srcY = data.Height - 1 - (y + row);
					const int copyW = x + w <= data.Width ? w : data.Width - x;
					if (srcY < 0 || srcY >= data.Height || copyW <= 0)
						continue;
					std::memcpy(reinterpret_cast<unsigned char *>(pixels) + static_cast<size_t>(row) * w * 4,
						data.Pixels.data() +
							(static_cast<size_t>(srcY) * data.Width + x) * 4,
						static_cast<size_t>(copyW) * 4);
				}
				return true;
			}

			// ----- tests ---------------------------------------------------

			void TestTextureLifetime(ImGuiTestContext *ctx)
			{
				// Texture creation is GL-thread-only and the test body runs
				// on the test engine's thread, so the work goes through the
				// editor's overlay-job queue: those jobs run inside the frame
				// executor, which owns the GL context whether the render
				// thread is running or not. The test must YIELD while it
				// waits: single-threaded, the game thread can only advance
				// to the next frame (and so run the job) once the test
				// coroutine hands control back.
				struct ProbeState
				{
					std::atomic<bool> done{ false };
					std::atomic<bool> ok{ true };
				};
				auto state = std::make_shared<ProbeState>();
				const auto imagePath = std::filesystem::absolute("../tests/lua/_fixtures/editor/unspecified.png").string();
				Editor::QueueOverlayJob([imagePath, state]() {
					bool ok = true;
					// A result can wait several frames before a preview consumes it.
					// Returning a texture to the pool must not end that ownership.
					auto texture = Texture::GetTemporary(13, 17, 0, TextureFormat::RGBA8);
					auto *original = texture.get();
					FrameResult result;
					result.shadowTextures[1] = texture;
					Texture::ReleaseTemporary(texture);
					texture.reset();
					auto acquireAnother = [&]() {
						auto next = Texture::GetTemporary(13, 17, 0, TextureFormat::RGBA8);
						ok = ok && next.get() != original;
						Texture::ReleaseTemporary(next);
					};
					for (int frame = 0; frame < 4; ++frame)
						acquireAnother();
					std::function<void()> preview = [held = result.shadowTextures.at(1)]() {};
					result.shadowTextures.clear();
					for (int frame = 0; frame < 4; ++frame)
						acquireAnother();
					preview = nullptr;
					// The two idle textures are reusable once all borrowers drop them.
					auto first = Texture::GetTemporary(13, 17, 0, TextureFormat::RGBA8);
					auto second = Texture::GetTemporary(13, 17, 0, TextureFormat::RGBA8);
					ok = ok && (first.get() == original || second.get() == original);
					Texture::ReleaseTemporary(first);
					Texture::ReleaseTemporary(second);

					// Reloading from GetFilePath() must survive DeleteBuffer clearing
					// the old resource, and preserve an explicitly disabled mip chain.
					auto image = Texture::Create("reload_probe");
					image->CreateFromImage(imagePath, true, false);
					const int width = image->GetWidth(), height = image->GetHeight();
					image->CreateFromImage(image->GetFilePath(), false, image->GetMipmap());
					ok = ok && width > 0 && height > 0 && image->GetWidth() == width
						&& image->GetHeight() == height && image->GetFilePath() == imagePath
						&& image->GetRHITexture() && !image->IsSRGB() && !image->GetMipmap();
					state->ok.store(ok);
					state->done.store(true);
				});
				for (int i = 0; i < 600 && !state->done.load(); ++i)
					ctx->Yield(1);
				IM_CHECK(state->done.load());
				IM_CHECK(state->ok.load());

				// An empty result must evict a light that stopped casting shadows.
				auto pipeline = DeferredPipeline::Create("shadow_cache_probe");
				auto node = FindNode(kSubjectName);
				IM_CHECK(node != nullptr);
				auto texture = Texture::Create("cache_probe");
				pipeline->UpdateShadowTextureCache({{reinterpret_cast<std::uint64_t>(node.get()), texture}});
				IM_CHECK(pipeline->GetLastShadowTexture(*node) == texture);
				pipeline->UpdateShadowTextureCache({});
				IM_CHECK(pipeline->GetLastShadowTexture(*node) == nullptr);
			}

			// Same render-thread read `dump cluster` performs; the command
			// only logs its snapshot, so the probe re-issues the read
			// against the pipeline for machine-checkable counts.
			ClusterLodStats ProbeClusterStats()
			{
				auto pipeline = Pipeline::Active;
				std::promise<ClusterLodStats> done;
				auto wait = done.get_future();
				RenderThread::Get().EnqueueJob([pipeline, &done]() {
					ClusterLodStats result;
					if (auto deferred = dynamic_cast<DeferredPipeline *>(pipeline.get()))
						deferred->ReadClusterLodStats(result);
					else
						result.unavailableReason = "deferred pipeline is unavailable";
					done.set_value(std::move(result));
				});
				return wait.get();
			}

			bool ClusterDumpLogged()
			{
				for (const std::string &line : Console::RecentOutput())
					if (line.find("[dump cluster]") != std::string::npos) return true;
				return false;
			}

			// Finds an ImGui child window ("Parent/Prefix_HASH") by its parent
			// window and id prefix. Item refs cannot traverse child scopes, so
			// tests re-base onto the child window. The child is named after the
			// parent's full name, which carries the title's icon indent.
			ImGuiWindow *FindChildWindow(const char *parentName, const char *prefix)
			{
				ImGuiWindow *parent = ImGui::FindWindowByName(parentName);
				if (parent == nullptr) return nullptr;
				const std::string head = std::string(parent->Name) + "/" + prefix;
				for (ImGuiWindow *w : ImGui::GetCurrentContext()->Windows)
					if (strncmp(w->Name, head.c_str(), head.size()) == 0)
						return w;
				return nullptr;
			}

			// Selects the fixture node through the real hierarchy row and edits
			// a component value through the real inspector widget, verifying
			// both the editor state and the underlying model values.
			void TestSelectAndEditKnownNode(ImGuiTestContext *ctx)
			{
				IM_CHECK(Scene::Active != nullptr);
				auto node = FindNode(kTargetName);
				IM_CHECK(node != nullptr);

				// Selection through the hierarchy row's stable ID. Rows are
				// scoped by the tree structure (see NodeAutomationId).
				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				ctx->ItemClick("hier:RootNode/hier:SmokeTarget");
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == node.get());

				// Edit through the inspector widget; the model must follow.
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				ctx->ItemInputValue("Light/Intensity", 2.5f);
				ctx->Yield(2);
				auto light = node->GetComponent<Light>();
				IM_CHECK(light != nullptr);
				IM_CHECK(light->GetIntensity() == 2.5f);

				// The widget must display the committed value.
				float shown = 0.0f;
				IM_CHECK(ctx->ItemReadAsScalar("Light/Intensity", ImGuiDataType_Float, &shown));
				IM_CHECK(shown == 2.5f);
			}

			// Plain / ctrl / shift row selection, inspector contents, and
			// selection state reset after the scene is replaced.
			void TestHierarchySelection(ImGuiTestContext *ctx)
			{
				auto target = FindNode(kTargetName);
				auto subject = FindNode(kSubjectName);
				IM_CHECK(target != nullptr && subject != nullptr);
				auto root = Scene::Active->GetRootNode();
				IM_CHECK(root != nullptr);

				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");

				// Plain click: single selection, anchor = clicked row.
				ctx->ItemClick("hier:RootNode/hier:SmokeTarget");
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == target.get());
				IM_CHECK(Editor::GetSelectionSet().members.size() == 1);

				// Inspector shows the selected node's sections. The Node TRS
				// row is a DragFloat3: per-component items at $$0/$$1/$$2.
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				IM_CHECK(ctx->ItemExists("Node"));
				IM_CHECK(ctx->ItemExists("ins:node/Position/$$1"));
				IM_CHECK(ctx->ItemExists("Light/Intensity"));
				IM_CHECK(ctx->ItemExists("Transform/Position/$$1"));
				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");

				// Ctrl+click adds to the set without dropping the anchor row.
				ctx->KeyDown(ImGuiMod_Ctrl);
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->KeyUp(ImGuiMod_Ctrl);
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectionSet().members.size() == 2);
				IM_CHECK(Editor::GetSelectedSceneNode() == subject.get());

				// Ctrl+click on the same row toggles it back out.
				ctx->KeyDown(ImGuiMod_Ctrl);
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->KeyUp(ImGuiMod_Ctrl);
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectionSet().members.size() == 1);

				// Shift+click selects the contiguous visible range between the
				// anchor and the clicked row (both directions).
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->Yield(2);
				ctx->KeyDown(ImGuiMod_Shift);
				ctx->ItemClick("hier:RootNode/hier:SmokeTarget");
				ctx->KeyUp(ImGuiMod_Shift);
				ctx->Yield(2);
				const auto &range = Editor::GetSelectionSet();
				IM_CHECK(range.members.size() == 2);

				// A final plain click collapses back to a single selection.
				ctx->ItemClick("hier:RootNode/hier:SmokeTarget");
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == target.get());
				IM_CHECK(Editor::GetSelectionSet().members.size() == 1);

				// Same-named siblings keep independent row identity and open state.
				auto first = MakeFixtureNode("UiTestDuplicate", true, Vector4(0.0f, 0.0f, 0.0f, 1.0f));
				auto second = MakeFixtureNode("UiTestDuplicate", true, Vector4(1.0f, 0.0f, 0.0f, 1.0f));
				first->AddChild(SceneNode::Create("FirstChild"));
				second->AddChild(SceneNode::Create("SecondChild"));
				root->AddChild(first);
				root->AddChild(second);
				RegisterWithSceneManager(first);
				RegisterWithSceneManager(second);
				ctx->Yield(2);
				const std::string firstId = "hier:RootNode/hier:UiTestDuplicate[" + first->GetUUID() + "]";
				const std::string secondId = "hier:RootNode/hier:UiTestDuplicate[" + second->GetUUID() + "]";
				ctx->ItemOpen(firstId.c_str());
				ctx->Yield(2);
				IM_CHECK(Editor::IsNodeOpen(first.get()));
				IM_CHECK(!Editor::IsNodeOpen(second.get()));
				ctx->ItemOpen(secondId.c_str());
				ctx->Yield(2);
				IM_CHECK(Editor::IsNodeOpen(first.get()));
				IM_CHECK(Editor::IsNodeOpen(second.get()));
				ctx->ItemClose(firstId.c_str());
				ctx->Yield(2);
				IM_CHECK(!Editor::IsNodeOpen(first.get()));
				IM_CHECK(Editor::IsNodeOpen(second.get()));
				ctx->ItemClick(secondId.c_str());
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == second.get());
				first->RemoveFromParent();
				second->RemoveFromParent();
				ctx->Yield(2);

				// Two imports of one scene file share node UUIDs; rows must still differ.
				auto third = MakeFixtureNode("UiTestDuplicate", true, Vector4(2.0f, 0.0f, 0.0f, 1.0f));
				auto fourth = MakeFixtureNode("UiTestDuplicate", true, Vector4(3.0f, 0.0f, 0.0f, 1.0f));
				fourth->SetUUID(third->GetUUID());
				root->AddChild(third);
				root->AddChild(fourth);
				RegisterWithSceneManager(third);
				RegisterWithSceneManager(fourth);
				ctx->Yield(2);
				const std::string thirdId = "hier:RootNode/hier:UiTestDuplicate[" + third->GetUUID() + "][" +
					std::to_string(reinterpret_cast<uintptr_t>(third.get())) + "]";
				const std::string fourthId = "hier:RootNode/hier:UiTestDuplicate[" + fourth->GetUUID() + "][" +
					std::to_string(reinterpret_cast<uintptr_t>(fourth.get())) + "]";
				ctx->ItemClick(thirdId.c_str());
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == third.get());
				ctx->ItemClick(fourthId.c_str());
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == fourth.get());
				third->RemoveFromParent();
				fourth->RemoveFromParent();
				ctx->Yield(2);
			}

			// Clicks centered and off-center meshes and verifies GPU picking selects them.
			void TestViewportPicking(ImGuiTestContext *ctx)
			{
				auto root = Scene::Active ? Scene::Active->GetRootNode() : nullptr;
				auto em = Scene::Active ? Scene::Active->GetEntityManager() : nullptr;
				IM_CHECK(root != nullptr && em != nullptr);

				auto mesh = MeshUtil::CreateCube("uitest_pick.mesh",
					Vector4(-1.0f, -1.0f, -1.0f, 1.0f), Vector4(1.0f, 1.0f, 1.0f, 1.0f));
				auto material = Material::Create("uitest_pick.mat");
				em->Add(mesh);
				em->Add(material);
				auto surface = SceneNode::Create("UiTestPickTarget");
				surface->SetEditorOnly(true);
				surface->SetLocalScale(Vector4(100.0f, 100.0f, 100.0f, 1.0f));
				surface->AddComponent(Transform::Create());
				surface->AddComponent(MeshRender::Create(material, mesh));
				root->AddChild(surface);
				surface->Recompose(true);
				RegisterWithSceneManager(surface);
				Editor::ClearSelection();
				Editor::FrameSelection(surface.get());
				ctx->Yield(8);

				auto click = [&](const ImVec2 &pos) {
					ctx->MouseTeleportToPos(pos);
					ctx->Yield(2);
					ctx->MouseClick(0);
					ctx->Yield(8);
				};
				ImGuiWindow *viewport = ImGui::FindWindowByName("Viewport");
				IM_CHECK(viewport != nullptr);
				if (viewport != nullptr)
				{
					ctx->WindowFocus("//Viewport");
					const ImVec2 center(
						(viewport->ContentRegionRect.Min.x + viewport->ContentRegionRect.Max.x) * 0.5f,
						(viewport->ContentRegionRect.Min.y + viewport->ContentRegionRect.Max.y) * 0.5f);
					click(center);
					IM_CHECK(Editor::GetSelectedSceneNode() == surface.get());
				}

				// Keep the framed camera fixed so a second Y flip reads empty space.
				surface->SetLocalPosition(Vector4(0.0f, 150.0f, 0.0f, 1.0f));
				surface->Recompose(true);
				Editor::ClearSelection();
				ctx->Yield(4);
				auto cameraNode = Pipeline::Active ? Pipeline::Active->GetCurrentCamera() : nullptr;
				auto camera = cameraNode ? cameraNode->GetComponent<Camera>() : nullptr;
				IM_CHECK(camera != nullptr);
				if (camera != nullptr)
				{
					const Matrix4 viewProj = camera->GetProjectionMatrix() * cameraNode->GetWorldMatrix().Inverse();
					const Vector4 clip = viewProj.Multiply(surface->GetWorldPosition());
					IM_CHECK(clip.w > 0.0f);
					if (clip.w > 0.0f)
					{
						const ImVec2 &origin = Editor::g_ViewportContentMin;
						const ImVec2 &size = Editor::g_ViewportContentSize;
						const float ndcX = clip.x / clip.w;
						const float ndcY = clip.y / clip.w;
						click(ImVec2(origin.x + (ndcX * 0.5f + 0.5f) * size.x,
							origin.y + (1.0f - (ndcY * 0.5f + 0.5f)) * size.y));
						IM_CHECK(Editor::GetSelectedSceneNode() == surface.get());
					}
				}

				Editor::ClearSelection();
				surface->RemoveFromParent();
				ctx->Yield(2);
			}

			// Commits a transform and a component edit, verifies live model
			// values + dirty state, and exercises the input widget's built-in undo.
			void TestInspectorEditDirtyUndo(ImGuiTestContext *ctx)
			{
				auto node = FindNode(kTargetName);
				IM_CHECK(node != nullptr);

				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				ctx->ItemClick("hier:RootNode/hier:SmokeTarget");
				ctx->Yield(2);

				Editor::ClearSceneDirty();
				IM_CHECK(!Editor::IsSceneDirty());

				// Component edit: committed value lands in the model, the
				// widget shows it, and the scene is marked dirty.
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				ctx->ItemInputValue("Light/Intensity", 3.25f);
				ctx->Yield(2);
				auto light = node->GetComponent<Light>();
				IM_CHECK(light != nullptr);
				IM_CHECK(light->GetIntensity() == 3.25f);
				float shown = 0.0f;
				IM_CHECK(ctx->ItemReadAsScalar("Light/Intensity", ImGuiDataType_Float, &shown));
				IM_CHECK(shown == 3.25f);
				IM_CHECK(Editor::IsSceneDirty());

				// Transform edit through the Node TRS widget. DragFloat3
				// components are separate items; $$1 is the Y field.
				ctx->ItemInput("ins:node/Position/$$1");
				ctx->KeyCharsReplaceEnter("25");
				ctx->Yield(2);
				IM_CHECK(node->GetLocalPosition().y == 25.0f);
				IM_CHECK(Editor::IsSceneDirty());

				// Supported undo: while the field is still in edit mode, Ctrl+Z
				// steps back through the edit records (typed char, then the
				// replace-selection delete) to the value at activation.
				ctx->ItemInput("ins:node/Position/$$1");
				ctx->KeyCharsReplace("9");
				ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
				ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_Z);
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(2);
				IM_CHECK(node->GetLocalPosition().y == 25.0f);
			}

			// Drives the clustered setting and debug selector through real editor widgets.
			void TestClusterSettingsDebug(ImGuiTestContext *ctx)
			{
				IM_CHECK(Pipeline::Active != nullptr);
				auto settings = Scene::Active ? Scene::Active->GetRenderSettings() : nullptr;
				IM_CHECK(settings != nullptr);
				auto mesh = Scene::Active->GetEntityManager()->Get<Mesh>(kMeshPath);
				IM_CHECK(mesh != nullptr);
				auto material = Material::Create("uitest_cluster_surface.mat");
				Scene::Active->GetEntityManager()->Add(material);
				auto surface = SceneNode::Create("UiTestClusterSurface");
				surface->SetEditorOnly(true);
				surface->SetLocalScale(Vector4(100.0f, 100.0f, 100.0f, 1.0f));
				surface->AddComponent(Transform::Create());
				surface->AddComponent(MeshRender::Create(material, mesh));
				Scene::Active->GetRootNode()->AddChild(surface);
				surface->Recompose(true);
				RegisterWithSceneManager(surface);
				ctx->Yield(4);
				IM_CHECK(Console::Execute("r.clustered 0").status == ConsoleStatus::Success);
				Editor::ClearSceneDirty();

				Editor::SetWindowVisible("Settings", true);
				ctx->Yield(2);
				ctx->WindowFocus("//Settings");
				ctx->SetRef("Settings");
				ctx->ItemClick("**/Project/Render");
				ctx->Yield(2);
				ctx->ItemClick("**/Clustered Lighting");
				ctx->Yield(2);
				IM_CHECK(settings->IsClusteredLighting());
				std::string configValue;
				IM_CHECK(Scene::Active->GetConfig("r.clustered", configValue));
				IM_CHECK(configValue == "1");
				IM_CHECK(Editor::IsSceneDirty());
				if (GRHIDevice && GRHIDevice->GetBackend() == RHIBackend::OPENGL)
				{
					ctx->Yield(4);
					IM_CHECK(!Pipeline::Active->IsClusteredLightingEffective());
					IM_CHECK(Pipeline::Active->GetClusteredLightingDiagnostic()[0] != '\0');
				}

				Editor::ClearSceneDirty();
				ctx->WindowFocus("//Viewport");
				ctx->SetRef("Viewport");
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Clusters/Cluster Grid");
				ctx->Yield(4);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_GRID_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);

				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Clusters/Cluster Light Count");
				ctx->Yield(4);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_LIGHT_COUNT_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);

				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Clusters/Off");
				ctx->Yield(2);
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_GRID_VIEW));
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_LIGHT_COUNT_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);

				Scene::Active->SetConfigMap({});
				Scene::ApplyConfigLayers(Scene::Active);
				Editor::ClearSceneDirty();
			}

			// Cluster LOD render settings (default state, enablement, screen
			// error, on-demand stats), the Geometry Clusters debug views, and
			// the MeshRender cluster inspector with its rebuild button.
			void TestClusterLodEditor(ImGuiTestContext *ctx)
			{
				IM_CHECK(Pipeline::Active != nullptr);
				auto settings = Scene::Active ? Scene::Active->GetRenderSettings() : nullptr;
				IM_CHECK(settings != nullptr);
				auto root = Scene::Active->GetRootNode();
				IM_CHECK(root != nullptr);
				auto mesh = Scene::Active->GetEntityManager()->Get<Mesh>(kMeshPath);
				IM_CHECK(mesh != nullptr);

				// Cluster LOD needs compute + storage buffers. On backends
				// without them (e.g. macOS GL 4.1) the renderer falls back to
				// the legacy path by design, so there is nothing to assert
				// beyond the reported unavailability.
				const auto &caps = GRHIDevice->GetCapabilities();
				if (!caps.SupportsCompute || !caps.SupportsSSBO)
				{
					FURYI << "[uitest] cluster LOD unsupported on this backend; skipping";
					return;
				}

				// The isolated run starts from a fresh scene: the setting
				// must load disabled. Force the known state regardless.
				IM_CHECK(Console::Execute("r.clusterLod 0").status == ConsoleStatus::Success);
				IM_CHECK(Console::Execute("r.clusterLod.error 1").status == ConsoleStatus::Success);
				Editor::ClearSceneDirty();

				// Eligible cluster surface so stats/debug views have content.
				// MeshUtil shapes ship no SubMesh records, which
				// IsClusterLodEligibleMesh requires; the ico sphere is large
				// enough that the builder emits a group DAG above the leaves.
				auto clusterMesh = MeshUtil::CreateIcoSphere("uitest_cluster.mesh", 1.0f, 3);
				auto subMesh = SubMesh::Create();
				subMesh->Indices.Data = clusterMesh->Indices.Data;
				clusterMesh->AddSubMesh(subMesh);
				Scene::Active->GetEntityManager()->Add(clusterMesh);
				IM_CHECK(IsClusterLodEligibleMesh(*clusterMesh));
				auto material = Material::Create("uitest_clod_surface.mat");
				Scene::Active->GetEntityManager()->Add(material);
				auto surface = SceneNode::Create("UiTestClodSurface");
				surface->SetEditorOnly(true);
				surface->SetLocalScale(Vector4(100.0f, 100.0f, 100.0f, 1.0f));
				surface->AddComponent(Transform::Create());
				surface->AddComponent(MeshRender::Create(material, clusterMesh));
				root->AddChild(surface);
				surface->Recompose(true);
				RegisterWithSceneManager(surface);
				ctx->Yield(4);

				// --- Settings -> Project -> Render ---------------------------
				Editor::SetWindowVisible("Settings", true);
				ctx->Yield(2);
				ctx->WindowFocus("//Settings");
				ctx->SetRef("Settings");
				ctx->ItemClick("**/Project/Render");
				ctx->Yield(2);

				// Enablement round-trip: each click must flip model + dirty.
				ctx->ItemClick("**/Cluster LOD");
				ctx->Yield(2);
				IM_CHECK(settings->IsClusterLodEnabled());
				IM_CHECK(Editor::IsSceneDirty());
				ctx->ItemClick("**/Cluster LOD");
				ctx->Yield(2);
				IM_CHECK(!settings->IsClusterLodEnabled());
				IM_CHECK(Editor::IsSceneDirty());
				ctx->ItemClick("**/Cluster LOD");
				ctx->Yield(2);
				IM_CHECK(settings->IsClusterLodEnabled());
				Editor::ClearSceneDirty();

				// Positive screen-error edit lands in model + widget.
				ctx->ItemInputValue("**/Cluster Screen Error", 2.5f);
				ctx->Yield(2);
				IM_CHECK(settings->GetClusterLodScreenError() == 2.5f);
				float shown = 0.0f;
				IM_CHECK(ctx->ItemReadAsScalar("**/Cluster Screen Error", ImGuiDataType_Float, &shown));
				IM_CHECK(shown == 2.5f);
				IM_CHECK(Editor::IsSceneDirty());
				Editor::ClearSceneDirty();

				// On-demand stats. No cluster payload yet, so the read may
				// report the legacy-fallback reason; the frame must be valid.
				IM_CHECK(Console::ExecuteInteractive("dump cluster").status == ConsoleStatus::Success);
				ctx->Yield(2);
				IM_CHECK(ClusterDumpLogged());
				ClusterLodStats stats = ProbeClusterStats();
				IM_CHECK(stats.frameIndex != 0);
				FURYI << "[uitest] pre-rebuild cluster stats: frame " << stats.frameIndex
					<< " candidates " << stats.candidateInstances
					<< " reason '" << stats.unavailableReason << "'";
				ctx->CaptureScreenshotWindow("//Settings", ImGuiCaptureFlags_HideMouseCursor);

				// --- Viewport debug menu: Geometry Clusters -------------------
				ctx->WindowFocus("//Viewport");
				ctx->SetRef("Viewport");
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Geometry Clusters/Cluster LOD");
				ctx->Yield(4);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_LOD_VIEW));
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_ID_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);

				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Geometry Clusters/Cluster ID");
				ctx->Yield(4);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_ID_VIEW));
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_LOD_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);

				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/Geometry Clusters/Off");
				ctx->Yield(2);
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_LOD_VIEW));
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::CLUSTER_ID_VIEW));
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);

				// --- MeshRender inspector: status + rebuild -------------------
				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				ctx->ItemClick("hier:RootNode/hier:UiTestClodSurface");
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == surface.get());
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				IM_CHECK(ctx->ItemExists("MeshRender/Cast Shadows"));
				IM_CHECK(ctx->ItemExists("MeshRender/Rebuild Cluster LOD"));
				IM_CHECK(clusterMesh->GetClusterLodDescriptor() == nullptr);

				// Rebuild writes the DDC cache and updates the in-memory mesh;
				// checked-in assets and scenes are untouched.
				ctx->ItemClick("MeshRender/Rebuild Cluster LOD");
				ctx->Yield(4);
				const ClusterLodDescriptor *descriptor = clusterMesh->GetClusterLodDescriptor();
				IM_CHECK(descriptor != nullptr);
				IM_CHECK(descriptor->enabled);
				auto clodAsset = clusterMesh->GetClusterLodAsset();
				IM_CHECK(clodAsset != nullptr);
				IM_CHECK(!clodAsset->clusters.empty());
				IM_CHECK(!clodAsset->groups.empty());
				IM_CHECK(Editor::IsSceneDirty());
				ctx->CaptureScreenshotWindow("//Node Properties", ImGuiCaptureFlags_HideMouseCursor);

				// With a payload in place the on-demand stats report counts.
				ctx->WindowFocus("//Settings");
				ctx->SetRef("Settings");
				IM_CHECK(Console::ExecuteInteractive("dump cluster").status == ConsoleStatus::Success);
				ctx->Yield(2);
				IM_CHECK(ClusterDumpLogged());
				stats = ProbeClusterStats();
				IM_CHECK(stats.frameIndex != 0);
				IM_CHECK(stats.unavailableReason.empty());
				IM_CHECK(stats.candidateInstances >= 1);
				IM_CHECK(stats.instances >= 1);
				FURYI << "[uitest] post-rebuild cluster stats: frame " << stats.frameIndex
					<< " candidates " << stats.candidateInstances
					<< " accepted " << stats.instances << " selected " << stats.selected;
				ctx->CaptureScreenshotWindow("//Settings", ImGuiCaptureFlags_HideMouseCursor);

				// Per-test cleanup: drop the surface, restore the setting.
				surface->RemoveFromParent();
				Scene::Active->SetConfigMap({});
				Scene::ApplyConfigLayers(Scene::Active);
				Editor::ClearSceneDirty();
				ctx->Yield(2);
			}

			// Settings tree sidebar, Project rows writing the scene's
			// config, and the startup-read-only restart modal.
			void TestSettingsSceneConfig(ImGuiTestContext *ctx)
			{
				auto scene = Scene::Active;
				IM_CHECK(scene != nullptr);
				if (!scene) return;
				scene->SetConfigMap({});
				Scene::ApplyConfigLayers(scene);
				Editor::ClearSceneDirty();

				Editor::SetWindowVisible("Settings", true);
				ctx->Yield(2);
				ctx->WindowFocus("//Settings");
				ImGui::SetWindowPos("Settings", ImVec2(280, 100));
				ctx->Yield(2);
				ctx->SetRef("Settings");
				IM_CHECK(ctx->ItemExists("**/Project"));
				IM_CHECK(ctx->ItemExists("**/Editor"));
				ctx->ItemClick("**/Project/Render");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("**/HDR"));
				IM_CHECK(!ctx->ItemExists("**/Appearance"));

				ctx->ItemClick("**/Clustered Lighting");
				ctx->Yield(2);
				std::string value;
				IM_CHECK(scene->GetConfig("r.clustered", value));
				IM_CHECK(value == "1");
				IM_CHECK(scene->GetRenderSettings()->IsClusteredLighting());
				IM_CHECK(Editor::IsSceneDirty());
				Editor::ClearSceneDirty();

				IM_CHECK(Console::Execute("r.csm 0").status == ConsoleStatus::Success);
				IM_CHECK(ctx->ItemIsChecked("**/Cascaded Shadow Map (CSM)"));
				IM_CHECK(!Editor::IsSceneDirty());
				ctx->ItemClick("**/Shadows");
				ctx->Yield(2);
				IM_CHECK(!ctx->ItemExists("**/Cascaded Shadow Map (CSM)"));
				ctx->ItemClick("**/Shadows");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemIsChecked("**/Cascaded Shadow Map (CSM)"));

				ctx->ItemClick("**/Editor/Misc");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("**/Appearance"));
				IM_CHECK(ctx->ItemExists("**/Auto-Focus on Open"));
				IM_CHECK(!ctx->ItemExists("**/Cascaded Shadow Map (CSM)"));
				IM_CHECK(!ctx->ItemExists("**/Show Grid"));
				IM_CHECK(!ctx->ItemExists("**/GPU Capture (gfxrecon)"));

				ctx->ItemClick("**/Editor/Render");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("**/Debugging"));
				IM_CHECK(ctx->ItemExists("**/GPU Capture (gfxrecon)"));
				ctx->ItemClick("**/GPU Capture (gfxrecon)");
				ctx->Yield(2);
				IM_CHECK(Editor::GetGpuCaptureEnabled());
				IM_CHECK(!Editor::IsSceneDirty());
				IM_CHECK(ImGui::FindWindowByName("GPU Capture") != nullptr);
				// The short prompt stays a compact box rather than a tall narrow column.
				IM_CHECK(ImGui::FindWindowByName("GPU Capture")->Size.y <= 160.0f);
				ctx->SetRef("GPU Capture");
				ctx->ItemClick("Relaunch");
				ctx->Yield(2);
				IM_CHECK(UiTestHost::LastCaptureRelaunch());
				ctx->SetRef("Settings");
				ctx->ItemClick("**/GPU Capture (gfxrecon)");
				ctx->Yield(2);
				IM_CHECK(!Editor::GetGpuCaptureEnabled());

				ctx->ItemClick("**/Project/Engine");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("**/Enable Streaming"));
				std::string error;
				std::string live;
				IM_CHECK(ConsoleManager::Instance().Find("r.renderThread")->GetValue(live, error));
				IM_CHECK(scene->SetConfig("r.renderThread", live, error));
				const std::string sceneValue = live == "1" ? "0" : "1";
				ctx->Yield(2);
				ctx->ItemClick("**/Render Thread");
				ctx->Yield(3);
				IM_CHECK(scene->GetConfig("r.renderThread", value));
				IM_CHECK(value == sceneValue);
				IM_CHECK(Editor::IsSceneDirty());
				ctx->SetRef("RestartRequired");
				IM_CHECK(ctx->ItemInfo("Restart").ItemFlags & ImGuiItemFlags_Disabled);
				ctx->ItemClick("Ignore");
				ctx->Yield(2);
				IM_CHECK(UiTestHost::LastRestartRequest().empty());

				ctx->SetRef("Settings");
				IM_CHECK(ctx->ItemInfo("**/Render Thread").ItemFlags & ImGuiItemFlags_Disabled);
				IM_CHECK(!(ctx->ItemInfo("**/Tracy Profiler").ItemFlags & ImGuiItemFlags_Disabled));

				const std::string path = ArtifactDir() + "/uitest_settings_scene.bin";
				scene->SetFilePath(path);
				Editor::SetCurrentScene(path, true);
				Editor::MarkSceneDirty();
				ctx->Yield(3);
				ctx->SetRef("RestartRequired");
				ctx->ItemClick("Restart");
				ctx->Yield(2);
				IM_CHECK(UiTestHost::LastRestartRequest() == path);
				const auto config = Scene::ReadConfigFile(path);
				const auto saved = config.find("r.renderthread");
				IM_CHECK(saved != config.end() && saved->second == sceneValue);
				IM_CHECK(!Editor::IsSceneDirty());

				scene->SetConfigMap({});
				scene->SetFilePath("");
				Scene::ApplyConfigLayers(scene);
				Editor::ClearCurrentScene();
				ctx->Yield(2);
			}

			// Drives Content Browser filtering into the mesh editor: metadata,
			// LOD selection, and orbit-camera controls.
			void TestContentBrowserMeshPreview(ImGuiTestContext *ctx)
			{
				if (auto em = Scene::Active ? Scene::Active->GetEntityManager() : nullptr)
					IM_CHECK(em->Get<Mesh>(kMeshPath) != nullptr);

				Editor::SetWindowVisible("ContentBrowser", true);
				ctx->WindowFocus("//Content Browser");
				ctx->Yield(2);
				ctx->SetRef("Content Browser");

				// Type filter + fuzzy search narrow the grid to the fixture.
				ctx->ComboClick("##cb_type/Mesh");
				ctx->Yield(2);
				// Tiles render inside the "##cb_tiles" child window; item refs
				// cannot traverse child scopes, so gather from the child
				// (clip-independent) and look for the tile's button ID.
				ImGuiWindow *tilesChild = FindChildWindow("Content Browser", "##cb_tiles");
				IM_CHECK(tilesChild != nullptr);
				const ImGuiID tileScope = ImHashStr(
					(std::string("cb:Mesh:") + kMeshPath).c_str(), 0, tilesChild->ID);
				const ImGuiID tileBtn = ImHashStr("##cb_tile", 0, tileScope);
				const ImGuiID thumbBtn = ImHashStr("##cb_thumb", 0, tileScope);
				auto tileVisible = [&]() -> bool {
					ImGuiTestItemList items;
					ctx->GatherItems(&items, ImGuiTestRef(tilesChild->ID), 3);
					return items.GetByID(tileBtn) != nullptr;
				};
				IM_CHECK(tileVisible());
				ctx->ItemInputValue("##cb_search", "cube");
				ctx->Yield(2);
				IM_CHECK(tileVisible());
				ctx->ItemInputValue("##cb_search", "zzzz");
				ctx->Yield(2);
				IM_CHECK(!tileVisible());
				ctx->ItemInputValue("##cb_search", "");
				ctx->Yield(2);
				IM_CHECK(tileVisible());

				auto thumbnailMesh = Scene::Active->GetEntityManager()->Get<Mesh>(kMeshPath);
				IM_CHECK(thumbnailMesh != nullptr);
				(void)Editor::GetMeshThumbnail(thumbnailMesh);
				ctx->Yield(6);
				IM_CHECK(Editor::GetMeshThumbnail(thumbnailMesh) != 0);
				ctx->CaptureScreenshotWindow("//Content Browser", ImGuiCaptureFlags_HideMouseCursor);

				// Double-click opens the mesh editor on the expected asset.
				// ##cb_thumb overlaps ##cb_tile, so drive the thumb button.
				// Scroll it into view first (double-click needs hover).
				ctx->ScrollToItem(ImGuiTestRef(thumbBtn), ImGuiAxis_Y);
				ctx->ItemDoubleClick(ImGuiTestRef(thumbBtn));
				ctx->Yield(3);
				const std::string meshWin = std::string("Mesh: uitest_cube.mesh###") + kMeshPath;
				IM_CHECK(ImGui::FindWindowByName(meshWin.c_str()) != nullptr);
				ctx->SetRef(meshWin.c_str());

				// Metadata + renderable content from the model.
				if (auto em = Scene::Active->GetEntityManager())
				{
					auto mesh = em->Get<Mesh>(kMeshPath);
					IM_CHECK(mesh != nullptr);
					IM_CHECK(mesh->GetLodCount() == 2);
					IM_CHECK(!mesh->Positions.Data.empty());
					IM_CHECK(mesh->GetLodMesh(1) != nullptr);
				}

				// LOD dropdown: selecting LOD 1 switches the preview override.
				// The combo lives in the "metadata" child window; re-base the
				// ref onto it (item paths cannot traverse child scopes).
				ImGuiWindow *meta = FindChildWindow(meshWin.c_str(), "metadata");
				IM_CHECK(meta != nullptr);
				ctx->SetRef(meta);
				IM_CHECK(ctx->ItemExists("##mesh_lod"));
				Editor::OrbitState &orbit = Editor::OrbitFor(std::string("MeshEditor:") + kMeshPath);
				ctx->ItemClick("##mesh_lod");
				ctx->Yield(2);
				ctx->ItemClick("//$FOCUSED/LOD 1");
				ctx->Yield(2);
				IM_CHECK(orbit.preview_lod_override == 1);
				ctx->SetRef(meshWin.c_str());

				// Preview camera: LMB drag orbits, wheel zooms. Aim at the
				// viewer pane (left ~70% of the window) by coordinates.
				const float yaw0 = orbit.yaw;
				const float dist0 = orbit.distance;
				ImGuiWindow *meshWinPtr = ImGui::FindWindowByName(meshWin.c_str());
				IM_CHECK(meshWinPtr != nullptr);
				ctx->MouseTeleportToPos(ImVec2(
					meshWinPtr->Pos.x + meshWinPtr->Size.x * 0.35f,
					meshWinPtr->Pos.y + meshWinPtr->Size.y * 0.5f));
				ctx->Yield(1);
				ctx->MouseDragWithDelta(ImVec2(80.0f, 0.0f));
				ctx->Yield(2);
				IM_CHECK(orbit.yaw != yaw0);
				ctx->MouseWheelY(-2.0f);
				ctx->Yield(2);
				IM_CHECK(orbit.distance != dist0);

				// Per-test cleanup: close the editor, reset the LOD override
				// and the browser filters.
				orbit.preview_lod_override = -1;
				ImGuiWindow *mwClose = ImGui::FindWindowByName(meshWin.c_str());
				IM_CHECK(mwClose != nullptr);
				ctx->ItemClick(ImGuiTestRef(mwClose->GetID("#CLOSE")));
				ctx->Yield(2);
				ctx->SetRef("Content Browser");
				ctx->ComboClick("##cb_type/All");
				ctx->ItemInputValue("##cb_search", "");
				ctx->Yield(2);
			}

			// Visits the Perf/GBuffer tabs and asserts populated data, never timings.
			void TestProfilerTabs(ImGuiTestContext *ctx)
			{
				Editor::SetWindowVisible("Profiler", true);
				ctx->Yield(2);
				ctx->WindowFocus("//Profiler");
				ctx->Yield(1);
				ImGuiWindow *profWin = ImGui::FindWindowByName("Profiler");
				IM_CHECK(profWin != nullptr);
				ImGui::SetWindowSize(profWin, ImVec2(700, 900));
				ctx->Yield(2);
				const ImGuiID barId = profWin->GetID("ProfilerTabs");
				const ImGuiID tabPerf = ImHashStr("prof:perf", 0, barId);
				const ImGuiID tabStreaming = ImHashStr("prof:streaming", 0, barId);
				const ImGuiID tabGBuffer = ImHashStr("prof:gbuffer", 0, barId);
				const ImGuiID tabShadows = ImHashStr("prof:shadows", 0, barId);
				ctx->SetRef(profWin);
				IM_CHECK(ctx->ItemInfo(ImGuiTestRef(tabPerf)).RectFull.Min.x < ctx->ItemInfo(ImGuiTestRef(tabGBuffer)).RectFull.Min.x);
				IM_CHECK(!ctx->ItemExists(ImGuiTestRef(tabStreaming)));
				IM_CHECK(!ctx->ItemExists(ImGuiTestRef(tabShadows)));

				ctx->ItemClick(ImGuiTestRef(tabPerf));
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("**/DrawCall"));
				ctx->ItemClick("**/DrawCall");
				ctx->Yield(1);
				IM_CHECK(std::string(ImGui::GetClipboardText()).find("DrawCall: ") == 0);
				IM_CHECK(!ctx->ItemExists("**/Texture Pool Budget"));

				IM_CHECK(Console::Execute("stat rendering").status == ConsoleStatus::Success);
				IM_CHECK(Console::Execute("stat streaming").status == ConsoleStatus::Success);
				IM_CHECK(Console::Execute("stat engine").status == ConsoleStatus::Success);
				ctx->Yield(2);
				float viewportX = 0.0f;
				float viewportY = 0.0f;
				float viewportW = 0.0f;
				float viewportH = 0.0f;
				IM_CHECK(Editor::GetViewportContentOrigin(viewportX, viewportY));
				IM_CHECK(Editor::GetViewportContentSize(viewportW, viewportH));
				auto statWindow = [](const char *name) {
					ImGuiWindow *window = ImGui::FindWindowByName(name);
					return window != nullptr && window->Active ? window : nullptr;
				};
				// Panels stack downward; each one is clipped to the viewport content rect.
				struct StatPanel { const char *name; float top; float height; };
				const StatPanel panels[] = {
					{ "##stat rendering", 8.0f, 270.0f },
					{ "##stat streaming", 286.0f, 610.0f },
					{ "##stat engine", 904.0f, 255.0f }
				};
				for (const StatPanel &panel : panels)
				{
					ImGuiWindow *window = statWindow(panel.name);
					const float visible = viewportH - 8.0f - panel.top;
					if (visible < 1.0f)
					{
						IM_CHECK(window == nullptr);
						continue;
					}
					IM_CHECK(window != nullptr);
					if (window == nullptr) continue;
					IM_CHECK(std::abs(window->Pos.x - (viewportX + 8.0f)) < 1.0f);
					IM_CHECK(std::abs(window->Pos.y - (viewportY + panel.top)) < 1.0f);
					IM_CHECK(std::abs(window->Size.y - std::min(panel.height, visible)) < 1.0f);
					IM_CHECK(window->Pos.y + window->Size.y <= viewportY + viewportH);
				}
				ctx->CaptureScreenshot(ImGuiCaptureFlags_HideMouseCursor);
				ctx->Yield(1);
				IM_CHECK(Console::Execute("stat streaming").status == ConsoleStatus::Success);
				ctx->Yield(2);
				ImGuiWindow *engineStats = statWindow("##stat engine");
				const bool engineVisible = viewportH - 8.0f - 286.0f >= 1.0f;
				IM_CHECK((engineStats != nullptr) == engineVisible);
				IM_CHECK(!engineStats || std::abs(engineStats->Pos.y - (viewportY + 286.0f)) < 1.0f);
				IM_CHECK(!engineStats || engineStats->Pos.y + engineStats->Size.y <= viewportY + viewportH);
				IM_CHECK(Console::Execute("stat rendering").status == ConsoleStatus::Success);
				IM_CHECK(Console::Execute("stat engine").status == ConsoleStatus::Success);

				ctx->SetRef(profWin);
				ctx->WindowFocus("//Profiler");
				ctx->Yield(1);
				ctx->ItemClick(ImGuiTestRef(tabGBuffer));
				ctx->Yield(5);
				IM_CHECK(Editor::DisplayTextureId("GBufferPreview:gbuffer_depth") != 0);
				IM_CHECK(Editor::DisplayTextureId("GBufferPreview:gbuffer_normal") != 0);
				IM_CHECK(!ctx->ItemExists("**/Use Cascaded Shadow Maps"));
				const ImGuiID shadowPicker = ImHashStr("##shadow_light_picker", 0, tabGBuffer);
				IM_CHECK(ctx->ItemExists(ImGuiTestRef(shadowPicker)));
				IM_CHECK(Editor::g_SelectedShadowLightIndex == 0);
				ctx->ItemClick(ImGuiTestRef(shadowPicker));
				ctx->Yield(1);
				ctx->ItemClick("**/POINT - UiTestSubject");
				ctx->Yield(2);
				IM_CHECK(Editor::g_SelectedShadowLightIndex == 1);
				ctx->ItemClick(ImGuiTestRef(tabPerf));
				ctx->Yield(1);
				ctx->ItemClick(ImGuiTestRef(tabGBuffer));
				ctx->Yield(2);
				IM_CHECK(Editor::g_SelectedShadowLightIndex == 1);

				Editor::SetWindowVisible("Profiler", false);
			}

			void TestCaptureSession(ImGuiTestContext *ctx)
			{
				const std::filesystem::path session = std::filesystem::absolute(s_ArtifactDir + "/fake_capture_session");
				std::filesystem::remove_all(session);
				std::filesystem::create_directories(session / "requests");
				GpuCapture::SetClientForTesting(std::make_unique<GpuCaptureClient>(session));
				// Completion auto-opens the GUI; keep a stray FURY_GFXRECON_GUI out of the run.
				const char* guiEnvironment = std::getenv("FURY_GFXRECON_GUI");
				const std::string savedGui = guiEnvironment ? guiEnvironment : "";
#if defined(_WIN32)
				_putenv_s("FURY_GFXRECON_GUI", "");
#else
				unsetenv("FURY_GFXRECON_GUI");
#endif
				const int openAttempts = Editor::g_CaptureOpenAttempts;
				ctx->Yield(2);
				IM_CHECK(!Editor::g_CaptureButtonVisible);
				IM_CHECK(Editor::g_PlayButtonRect.GetWidth() > 0.0f);
				const std::string scenePath = Editor::GetCurrentScenePath();
				auto clickRect = [&](const ImRect& rect) {
					ctx->MouseTeleportToPos(rect.GetCenter());
					ctx->Yield(1);
					ctx->MouseClick(0);
					ctx->Yield(1);
				};
				Editor::SetGpuCaptureEnabled(true);
				ctx->Yield(2);
				IM_CHECK(Editor::g_CaptureButtonVisible);
				clickRect(Editor::g_CaptureButtonRect);
				IM_CHECK(ImGui::FindWindowByName("GPU Capture") != nullptr);
				ctx->SetRef("GPU Capture");
				ctx->ItemClick("Cancel");
				Editor::SetGpuCaptureEnabled(false);
				ctx->Yield(2);
				IM_CHECK(!Editor::g_CaptureButtonVisible);
				auto escape = [](const std::string& value) {
					std::string out;
					for (char c : value) { if (c == '\\' || c == '"') out += '\\'; out += c; }
					return out;
				};
				auto event = [&](const std::string& name, const std::string& extra = "") {
					std::ofstream output(session / "events.jsonl", std::ios::app | std::ios::binary);
					output << "{\"schema\":\"gfxrecon-desktop-session/1\",\"event\":\"" << name
						<< "\",\"api\":\"opengl\",\"status\":\"ok\"" << (extra.empty() ? "" : "," + extra) << "}\n";
				};
				event("armed", "\"requests\":\"" + escape((session / "requests").string()) +
					"\",\"stop_file\":\"" + escape((session / "stop").string()) + "\"");
				ctx->Yield(3);
				IM_CHECK(Editor::g_CaptureButtonVisible);
				IM_CHECK(Editor::g_CaptureButtonRect.Min.x < Editor::g_PlayButtonRect.Min.x);
				IM_CHECK(Editor::g_CaptureButtonRect.Min.y == Editor::g_PlayButtonRect.Min.y);
				clickRect(Editor::g_CaptureButtonRect);
				IM_CHECK(!GpuCapture::Client()->CanCapture());
				clickRect(Editor::g_CaptureButtonRect);
				size_t requestCount = 0;
				for (const auto& entry : std::filesystem::directory_iterator(session / "requests")) ++requestCount;
				IM_CHECK(requestCount == 1);

				const std::filesystem::path trace = session / "capture.trace";
				{ std::ofstream output(trace, std::ios::binary); output << "trace"; }
				std::filesystem::create_directories(trace.string() + ".assets");
				{ std::ofstream output(trace.string() + ".assets/manifest.json"); output << "{}"; }
				const std::string request = GpuCapture::Client()->ActiveRequest();
				event("capture_complete", "\"request_id\":\"" + request + "\",\"capture_path\":\"" +
					escape(trace.string()) + "\",\"frame_range\":{\"first\":1,\"last\":3,\"count\":3}");
				ctx->Yield(4);
				IM_CHECK(Editor::g_CaptureOpenAttempts == openAttempts + 1);
				IM_CHECK(ImGui::FindWindowByName("GPU Capture Complete") != nullptr);
				// A collapsed popup stacks the text one word per line and grows tall.
				IM_CHECK(ImGui::FindWindowByName("GPU Capture Complete")->Size.y <= 220.0f);
				ctx->SetRef("GPU Capture Complete");
				IM_CHECK(ctx->ItemExists("Open Folder"));
				IM_CHECK(ctx->ItemExists("Open in gfxrecon-gui"));
				ctx->ItemClick("Close");
				ctx->Yield(2);
				IM_CHECK(Editor::g_PlayButtonRect.GetWidth() > 0.0f);
				IM_CHECK(Editor::GetCurrentScenePath() == scenePath);

				clickRect(Editor::g_CaptureButtonRect);
				const std::string failedRequest = GpuCapture::Client()->ActiveRequest();
				IM_CHECK(!failedRequest.empty());
				event("capture_failed", "\"request_id\":\"" + failedRequest +
					"\",\"error\":{\"code\":\"fake_failure\",\"message\":\"injected failure\"}");
				ctx->Yield(4);
				IM_CHECK(Editor::g_CaptureOpenAttempts == openAttempts + 1);
				IM_CHECK(ImGui::FindWindowByName("GPU Capture Failed") != nullptr);
				IM_CHECK(ImGui::FindWindowByName("GPU Capture Failed")->Size.y <= 220.0f);
				ctx->SetRef("GPU Capture Failed");
				IM_CHECK(!ctx->ItemExists("Open Folder"));
				ctx->ItemClick("Close");
				ctx->Yield(2);
				event("session_ended", "\"game_running\":true,\"close_app\":false");
				ctx->Yield(3);
				IM_CHECK(!Editor::g_CaptureButtonVisible);
				IM_CHECK(Editor::g_PlayButtonRect.GetWidth() > 0.0f);
				GpuCapture::SetClientForTesting(nullptr);
				if (guiEnvironment) {
#if defined(_WIN32)
					_putenv_s("FURY_GFXRECON_GUI", savedGui.c_str());
#else
					setenv("FURY_GFXRECON_GUI", savedGui.c_str(), 1);
#endif
				}
			}

			// File menu + shortcut open/save against injected dialog paths, then
			// selection/state checks on the reloaded scene. The saved file is
			// verified by the headless round-trip lane.
			void TestFileSaveOpen(ImGuiTestContext *ctx)
			{
				const std::string saved = s_ArtifactDir + "/saved_scene.json";
				std::error_code ec;
				std::filesystem::remove(saved, ec);

				auto subject = FindNode(kSubjectName);
				IM_CHECK(subject != nullptr);

				// Modify a persisted value through the inspector.
				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->Yield(2);
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				ctx->ItemInputValue("Light/Intensity", 9.5f);
				ctx->Yield(2);
				IM_CHECK(Editor::IsSceneDirty());

				// File -> Save As with an injected temp path. MenuAction
				// hashes the leading window name from the current ref seed,
				// so base the ref on the resolved menu-bar window first.
				ImGuiWindow *menuBar = ImGui::FindWindowByName("##MainMenuBar");
				IM_CHECK(menuBar != nullptr);
				QueueSaveDialogResult(saved);
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:save_as");
				ctx->Yield(4);
				IM_CHECK(Editor::GetCurrentScenePath() == saved);
				IM_CHECK(!Editor::IsSceneDirty());
				IM_CHECK(std::filesystem::exists(saved, ec) && !ec);

				// Ctrl+S saves in place at the tracked native path.
				ctx->KeyPress(ImGuiMod_Ctrl | ImGuiMod_Super | ImGuiKey_S);
				ctx->Yield(4);
				IM_CHECK(Editor::GetCurrentScenePath() == saved);
				IM_CHECK(!Editor::IsSceneDirty());

				// A cancelled Save As leaves the tracked path untouched.
				QueueSaveDialogResult("");
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:save_as");
				ctx->Yield(3);
				IM_CHECK(Editor::GetCurrentScenePath() == saved);

				// File -> Open replaces the scene: selection resets and the
				// persisted edit is live in the model.
				QueueOpenDialogResult(saved);
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:open");
				ctx->Yield(8);
				IM_CHECK(Editor::GetSelectionSet().members.empty());
				IM_CHECK(Editor::GetCurrentScenePath() == saved);
				auto reloaded = FindNode(kSubjectName);
				IM_CHECK(reloaded != nullptr);
				auto light = reloaded->GetComponent<Light>();
				IM_CHECK(light != nullptr);
				IM_CHECK(light->GetIntensity() == 9.5f);
				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				IM_CHECK(ctx->ItemExists("hier:RootNode/hier:UiTestSubject"));
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == reloaded.get());

				auto reloadedMesh = Scene::Active->GetEntityManager()->Get<Mesh>(kMeshPath);
				IM_CHECK(reloadedMesh != nullptr);
				(void)Editor::GetMeshThumbnail(reloadedMesh);
				ctx->Yield(2);
				(void)Editor::GetMeshThumbnail(reloadedMesh);
				ctx->Yield(6);
				IM_CHECK(Editor::GetMeshThumbnail(reloadedMesh) != 0);
			}

			void TestAdaptiveProbeVolume(ImGuiTestContext *ctx)
			{
				auto node = FindNode(kSubjectName);
				IM_CHECK(node != nullptr);
				auto volume = AdaptiveProbeVolume::Create();
				volume->SetBounds(BoxBounds(Vector4(0.0f, 0.0f, 0.0f), Vector4(300.0f, 300.0f, 300.0f)));
				volume->SetMinSpacing(100.0f);
				volume->SetMaxSpacing(100.0f);
				volume->SetSamples(16);
				volume->SetBounces(1);
				volume->SetDilationIterations(0);
				const std::string assetPath = s_ArtifactDir + "/editor.apv";
				volume->SetAssetPath(assetPath);
				node->AddComponent(volume);
				RegisterWithSceneManager(node);
				Editor::ClearSceneDirty();

				ctx->WindowFocus("//Scene Inspector");
				ctx->SetRef("Scene Inspector");
				ctx->ItemClick("hier:RootNode/hier:UiTestSubject");
				ctx->Yield(2);
				ctx->WindowFocus("//Node Properties");
				ctx->SetRef("Node Properties");
				ImGui::GetStateStorage()->SetInt(ImGui::GetID("AdaptiveProbeVolume"), 1);
				ctx->Yield(2);
				ctx->ItemInputValue("AdaptiveProbeVolume/Min Spacing (cm)", 100.0f);
				ctx->ItemInputValue("AdaptiveProbeVolume/Ray Samples", 32);
				ctx->Yield(2);
				IM_CHECK(volume->GetSamples() == 32);
				IM_CHECK(Editor::IsSceneDirty());
				ctx->ItemClick("AdaptiveProbeVolume/Preview Placement");
				ctx->Yield(2);
				auto preview = volume->GetPreviewJob();
				IM_CHECK(preview != nullptr);
				IM_CHECK(preview->GetStatistics().ProbeCount > 0);
				ctx->ItemClick("AdaptiveProbeVolume/Bake");
				for (int i = 0; i < 120 && volume->GetActiveBakeJob() != nullptr; ++i)
					ctx->Yield(1);
				IM_CHECK(volume->GetActiveBakeJob() == nullptr);
				auto asset = volume->GetAsset();
				IM_CHECK(asset != nullptr && asset->IsValid());
				IM_CHECK(asset->GetData().Placement.UniqueProbes.size() == preview->GetStatistics().ProbeCount);
				const std::string previousHash = asset->GetContentHash();
				ctx->ItemClick("AdaptiveProbeVolume/Change##probeasset");
				ctx->Yield(2);
				ctx->WindowFocus("//ProbeVolumeAssetPicker");
				ctx->SetRef("ProbeVolumeAssetPicker");
				ctx->ItemClick("Cancel");
				ctx->Yield(2);
				IM_CHECK(volume->GetAssetPath() == assetPath);
				ctx->SetRef("Node Properties");
				ctx->MouseMove("AdaptiveProbeVolume/Bake");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("AdaptiveProbeVolume/Bake"));

				volume->SetSamples(100000);
				ctx->ItemClick("AdaptiveProbeVolume/Bake");
				auto active = volume->GetActiveBakeJob();
				IM_CHECK(active != nullptr);
				active->Cancel();
				ctx->Yield(3);
				IM_CHECK(volume->GetAsset()->GetContentHash() == previousHash);

				volume->SetSamples(64);
				ctx->Yield(2);
				IM_CHECK(volume->GetRuntimeStatus() == "stale");
				ImGui::SetScrollY(ImGui::FindWindowByName("Node Properties"), 100000.0f);
				ctx->Yield(2);
				ctx->CaptureScreenshotWindow("//Node Properties", ImGuiCaptureFlags_HideMouseCursor);
				volume->SetAssetPath("ProbeVolumes/missing.apv");
				ctx->Yield(2);
				IM_CHECK(volume->GetRuntimeStatus().find("missing or invalid") != std::string::npos);
				ctx->CaptureScreenshotWindow("//Node Properties", ImGuiCaptureFlags_HideMouseCursor);
				volume->SetAssetPath(assetPath);
				ctx->Yield(2);
				IM_CHECK(volume->GetRuntimeStatus() == "current");

				Editor::ClearSceneDirty();
				ctx->WindowFocus("//Viewport");
				ctx->SetRef("Viewport");
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::DEBUG_XRAY));
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/GI/Bricks");
				ctx->Yield(2);
				IM_CHECK(ConsoleFeatures::GIDebugMode() == 5);
				IM_CHECK(volume->GetDebugMode() == 0);
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/X-Ray");
				ctx->Yield(2);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::DEBUG_XRAY));
				IM_CHECK(ConsoleFeatures::GIDebugMode() == 5);
				IM_CHECK(volume->GetDebugMode() == 0);
				IM_CHECK(!Editor::IsSceneDirty());
				ImGui::ClosePopupToLevel(0, true);
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/X-Ray");
				ctx->Yield(2);
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::DEBUG_XRAY));
				ImGui::ClosePopupToLevel(0, true);
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/GI/Off");
				ctx->Yield(2);
				IM_CHECK(ConsoleFeatures::GIDebugMode() == 0);
				IM_CHECK(volume->GetDebugMode() == 0);
				ImGui::ClosePopupToLevel(0, true);

				const std::string saved = s_ArtifactDir + "/probe_editor_scene.json";
				QueueSaveDialogResult(saved);
				ImGuiWindow *menuBar = ImGui::FindWindowByName("##MainMenuBar");
				IM_CHECK(menuBar != nullptr);
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:save_as");
				ctx->Yield(4);
				IM_CHECK(!Editor::IsSceneDirty());
				QueueOpenDialogResult(saved);
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:open");
				ctx->Yield(8);
				auto reloaded = FindNode(kSubjectName);
				IM_CHECK(reloaded != nullptr);
				auto reopened = reloaded->GetComponent<AdaptiveProbeVolume>();
				IM_CHECK(reopened != nullptr);
				IM_CHECK(reopened->GetSamples() == 64);
				IM_CHECK(reopened->GetAssetPath() == assetPath);
				IM_CHECK(reopened->GetDebugMode() == 0);
			}

			void TestAdaptiveProbeResize(ImGuiTestContext *ctx)
			{
				QueueOpenDialogResult("Projects/sponza_gi/sponza_gi.bin");
				ImGuiWindow *menuBar = ImGui::FindWindowByName("##MainMenuBar");
				IM_CHECK(menuBar != nullptr);
				ctx->SetRef(menuBar);
				ctx->MenuClick("File/file:open");
				ctx->Yield(30);
				IM_CHECK(FindNode("GI") != nullptr);
				Editor::SetSelectedSceneNode(FindNode("GI").get());
				ctx->Yield(2);
				IM_CHECK(Editor::GetSelectedSceneNode() == FindNode("GI").get());
				ImGuiWindow *properties = ImGui::FindWindowByName("Node Properties");
				IM_CHECK(properties != nullptr && properties->DockNode != nullptr);
				ImGuiDockNode *split = properties->DockNode->ParentNode;
				while (split != nullptr && split->SplitAxis != ImGuiAxis_X)
					split = split->ParentNode;
				IM_CHECK(split != nullptr && split->ChildNodes[0] != nullptr && split->ChildNodes[1] != nullptr);
				ImGuiDockNode *left = split->ChildNodes[0];
				ImGuiDockNode *right = split->ChildNodes[1];
				const ImVec2 grip(left->Pos.x + left->Size.x + 1.0f, right->Pos.y + right->Size.y * 0.5f);
				ctx->MouseMoveToPos(grip);
				ctx->MouseDown(0);
				ctx->Yield(1);
				for (int i = 0; i < 120; ++i)
				{
					const float delta = (i & 1) ? -300.0f : 300.0f;
					ctx->MouseMoveToPos(ImVec2(grip.x + delta, grip.y));
					ctx->Yield(1);
				}
				ctx->MouseUp(0);
				ctx->Yield(4);
				FURYI << "[uitest] resize drag: right width " << right->Size.x;

				auto volume = FindNode("GI")->GetComponent<AdaptiveProbeVolume>();
				ctx->WindowFocus("//Viewport");
				ctx->SetRef("Viewport");
				IM_CHECK(!Pipeline::Active->IsSwitchOn(PipelineSwitch::DEBUG_XRAY));
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/GI/Original Validity");
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(30);
				IM_CHECK(ConsoleFeatures::GIDebugMode() == 7);
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);
				ctx->ItemClick("##debug_views");
				ctx->MenuClick("//$FOCUSED/X-Ray");
				ImGui::ClosePopupToLevel(0, true);
				ctx->Yield(2);
				IM_CHECK(Pipeline::Active->IsSwitchOn(PipelineSwitch::DEBUG_XRAY));
				IM_CHECK(ConsoleFeatures::GIDebugMode() == 7);
				IM_CHECK(!Editor::IsSceneDirty());
				ctx->CaptureScreenshotWindow("//Viewport", ImGuiCaptureFlags_HideMouseCursor);
			}

			void TestConsoleAutocomplete(ImGuiTestContext *ctx)
			{
				Editor::SetWindowVisible("Console", false);
				ctx->WindowFocus("//Viewport");
				ctx->Yield(2);
				PlatformEvent grave;
				grave.Type = PlatformEventType::KeyPressed;
				grave.KeyCode = Key::Grave;
				IM_CHECK(Gui::HandleConsoleEvent(grave));
				ctx->Yield(2);
				IM_CHECK(Editor::GetWindowVisible("Console"));
				ctx->SetRef("Console");
				IM_CHECK(ImGui::GetActiveID() == ctx->GetID("##cmd"));

				// ItemReadAsString presses Enter and would submit the command being checked.
				auto inputValue = [&]() {
					const ImGuiInputTextState* inputState = ImGui::GetInputTextState(ctx->GetID("##cmd"));
					return inputState && inputState->TextA.Data ? std::string(inputState->TextA.Data) : std::string();
				};
				PlatformEvent graveText;
				graveText.Type = PlatformEventType::TextEntered;
				graveText.Unicode = U'`';
				IM_CHECK(Gui::HandleConsoleEvent(graveText));
				Gui::HandleEvent(graveText);
				ctx->Yield(1);
				IM_CHECK(inputValue().empty());

				auto settings = Scene::Active ? Scene::Active->GetRenderSettings() : nullptr;
				IM_CHECK(settings != nullptr);
				const float originalBlend = settings->GetCsmSplitBlend();
				ctx->ItemInput("##cmd");
				ctx->KeyCharsReplace("r.csm.sp");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("//Console Suggestions/r.csm.split"));
				IM_CHECK(ctx->ItemExists("//Console Suggestions/r.csm.splitblend"));
				ctx->KeyPress(ImGuiKey_DownArrow);
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(1);
				IM_CHECK(inputValue() == "r.csm.splitblend ");
				IM_CHECK(ImGui::GetActiveID() == ctx->GetID("##cmd"));
				ctx->KeyChars("0.65");
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(2);
				IM_CHECK(std::abs(settings->GetCsmSplitBlend() - 0.65f) < 0.0001f);

				ctx->KeyPress(ImGuiKey_UpArrow);
				ctx->Yield(1);
				IM_CHECK(inputValue() == "r.csm.splitblend 0.65");
				ctx->KeyPress(ImGuiKey_DownArrow);
				ctx->Yield(1);
				IM_CHECK(inputValue().empty());

				ctx->KeyCharsReplace("csb");
				ctx->Yield(2);
				ctx->ItemClick("//Console Suggestions/r.csm.splitblend");
				ctx->Yield(2);
				ctx->SetRef("Console");
				IM_CHECK(inputValue() == "r.csm.splitblend ");
				IM_CHECK(ImGui::GetActiveID() == ctx->GetID("##cmd"));

				ctx->ItemInput("##cmd");
				ctx->KeyCharsReplace("r.csm");
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(1);
				IM_CHECK(inputValue().empty());
				ctx->KeyPress(ImGuiKey_UpArrow);
				ctx->Yield(1);
				IM_CHECK(inputValue() == "r.csm");

				ctx->ItemInput("##cmd");
				ctx->KeyCharsReplace("r.csm.sp");
				ctx->Yield(2);
				ctx->WindowFocus("//Viewport");
				ctx->Yield(2);
				Editor::FocusConsoleInput();
				ctx->Yield(2);
				ImGuiWindow* suggestions = ImGui::FindWindowByName("Console Suggestions");
				IM_CHECK(suggestions != nullptr);
				IM_CHECK(ImGui::GetCurrentContext()->Windows.back() == suggestions);
				ImGui::BringWindowToDisplayBack(suggestions);
				ctx->Yield(1);
				IM_CHECK(ImGui::GetCurrentContext()->Windows.back() == suggestions);

				// Bare commands: hints survive the space, Enter copies without a trailing space, next Enter runs.
				if (Diagnostics::IsStatOpen("stat rendering")) Console::Execute("stat rendering");
				ctx->ItemInput("##cmd");
				ctx->KeyCharsReplace("stat ");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("//Console Suggestions/stat rendering"));
				ctx->KeyChars("r");
				ctx->Yield(2);
				IM_CHECK(ctx->ItemExists("//Console Suggestions/stat rendering"));
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(1);
				IM_CHECK(inputValue() == "stat rendering");
				IM_CHECK(!Diagnostics::IsStatOpen("stat rendering"));
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(2);
				IM_CHECK(Diagnostics::IsStatOpen("stat rendering"));
				Console::Execute("stat rendering");

				char restore[128];
				std::snprintf(restore, sizeof(restore), "r.csm.splitBlend %.9g", originalBlend);
				Console::Execute(restore);
			}

			void TestLogFilter(ImGuiTestContext *ctx)
			{
				IM_CHECK(Console::Execute("log.filter").status == ConsoleStatus::Success);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 15);
				IM_CHECK(Console::Execute("log.filter EROR,WARN").status == ConsoleStatus::Success);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 3);
				IM_CHECK(Console::Execute("log.filter none").status == ConsoleStatus::Success);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 0);
				IM_CHECK(Console::Execute("log.filter bogus").status == ConsoleStatus::Error);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 0);

				Editor::SetWindowVisible("Console", true);
				ctx->Yield(2);
				ctx->WindowFocus("//Console");
				ctx->SetRef("Console");
				ctx->ItemClick("##LogFilter");
				ImGuiWindow *popup = ctx->GetWindowByRef("//$FOCUSED");
				IM_CHECK(popup && (popup->Flags & ImGuiWindowFlags_Popup));
				ctx->SetRef(popup->ID);
				ctx->ItemClick("WARN");
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 2);
				ctx->ItemClick("INFO");
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 6);
				ctx->ItemClick("WARN");
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 4);
				ctx->KeyPress(ImGuiKey_Escape);

				IM_CHECK(Console::Execute("log.filter all").status == ConsoleStatus::Success);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 15);
				Scene::ApplyConfigLayers(Scene::Active);
				IM_CHECK(ConsoleFeatures::LogFilterMask() == 4);
				Editor::SetEditorCVarValue("log.filter", "all");
			}

			// Confirmation handling through the real Yes/No modal: the console
			// queues a confirm dialog from Lua and the test answers it.
			void TestConfirmDialog(ImGuiTestContext *ctx)
			{
				Editor::SetWindowVisible("Console", true);
				ctx->WindowFocus("//Console");
				ctx->Yield(2);
				ctx->SetRef("Console");
				ctx->ItemInput("##cmd");
				ctx->KeyCharsReplaceEnter(
					"Editor.RequestConfirmDialog(\"UiTest Confirm\",\"Proceed?\","
					"function(y) Editor.SetImportFlag(\"uitest_confirm\",y) end)");
				ctx->Yield(3);
				IM_CHECK(ctx->WindowInfo("//UiTest Confirm").ID != 0);
				ctx->ItemClick("//UiTest Confirm/Yes");
				ctx->Yield(2);
				IM_CHECK(Editor::GetImportFlag("uitest_confirm", false));
			}

			bool s_OpenSceneNodePicker = false;
			std::shared_ptr<SceneNode> s_PickedNode;

			// Submits the picker modal every frame while the test drives it.
			void GuiSceneNodePicker(ImGuiTestContext *ctx)
			{
				(void)ctx;
				ImGui::Begin("UiTestPickerHost");
				if (s_OpenSceneNodePicker)
				{
					ImGui::OpenPopup("UiTestPicker");
					s_OpenSceneNodePicker = false;
				}
				Editor::RenderSceneNodePickerModal("UiTestPicker", "Pick Light", typeid(Light),
					[](std::shared_ptr<SceneNode> n) { s_PickedNode = n; });
				ImGui::End();
			}

			// Regression: a closed parent row over-popped the ID stack; Enter with no selection read past the list.
			void TestSceneNodePicker(ImGuiTestContext *ctx)
			{
				auto root = Scene::Active ? Scene::Active->GetRootNode() : nullptr;
				IM_CHECK(root != nullptr);
				if (!root) return;

				auto pickerOpen = []() {
					ImGuiContext& g = *ImGui::GetCurrentContext();
					for (int i = 0; i < g.Windows.Size; ++i)
						if (g.Windows[i]->Active && strcmp(g.Windows[i]->Name, "UiTestPicker") == 0)
							return true;
					return false;
				};

				auto outer = MakeFixtureNode("UiTestPickOuter", true, Vector4(0.0f, 0.0f, 0.0f, 1.0f));
				auto mid = MakeFixtureNode("UiTestPickMid", true, Vector4(0.0f, 0.0f, 0.0f, 1.0f));
				auto inner = MakeFixtureNode("UiTestPickInner", true, Vector4(0.0f, 0.0f, 0.0f, 1.0f));
				outer->AddChild(mid);
				mid->AddChild(inner);
				root->AddChild(outer);
				RegisterWithSceneManager(outer);
				RegisterWithSceneManager(mid);
				RegisterWithSceneManager(inner);
				ctx->Yield(2);

				s_PickedNode.reset();
				s_OpenSceneNodePicker = true;
				ctx->Yield(3);
				IM_CHECK(pickerOpen());

				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(2);
				IM_CHECK(s_PickedNode == nullptr);
				IM_CHECK(pickerOpen());

				ctx->KeyPress(ImGuiKey_DownArrow);
				ctx->Yield(1);
				ctx->KeyPress(ImGuiKey_Enter);
				ctx->Yield(2);
				IM_CHECK(s_PickedNode != nullptr);
				IM_CHECK(s_PickedNode && s_PickedNode->GetComponent<Light>() != nullptr);
				IM_CHECK(!pickerOpen());

				outer->RemoveFromParent();
				ctx->Yield(2);
			}

			// Deliberate failure in the perf group; never queued by the
			// functional suite. Run with --ui-test-group=perf to verify the
			// failure-capture/JUnit evidence path.
			void TestFailureProbe(ImGuiTestContext *ctx)
			{
				// Intentional failure; the surrounding run verifies the
				// capture + JUnit evidence it produces.
				IM_CHECK(1 == 2);
			}
		}

		bool ConsumeLauncherArg(int argc, char **argv, int &i)
		{
			const char *a = argv[i];
			const char *value = nullptr;

			if (std::strcmp(a, "--ui-test") == 0)
			{
				s_Active = true;
				return true;
			}
			if (MatchArg(a, "--ui-test-filter", &value, argc, argv, i))
			{
				s_Filter = value;
				return true;
			}
			if (MatchArg(a, "--ui-test-artifacts", &value, argc, argv, i))
			{
				s_ArtifactDir = value;
				return true;
			}
			if (MatchArg(a, "--ui-test-junit", &value, argc, argv, i))
			{
				s_JunitPath = value;
				return true;
			}
			if (MatchArg(a, "--ui-test-timeout", &value, argc, argv, i))
			{
				s_TimeoutSeconds = std::strtof(value, nullptr);
				if (s_TimeoutSeconds <= 0.0f)
					s_TimeoutSeconds = 120.0f;
				return true;
			}
			if (MatchArg(a, "--ui-test-group", &value, argc, argv, i))
			{
				// "perf" queues the non-default group (failure probes);
				// anything else queues the functional Tests group.
				s_QueuePerfGroup = std::strcmp(value, "perf") == 0;
				return true;
			}
			return false;
		}

		bool Active() { return s_Active; }

		std::string IniOverridePath() { return IniPath(); }

		void ApplyWindowConstraints(unsigned int &w, unsigned int &h)
		{
			w = 1280;
			h = 720;
		}

		float ForceGuiScale(float /*scale*/) { return 1.0f; }

		void Initialize()
		{
			if (!s_Active || s_Engine != nullptr)
				return;

			std::error_code ec;
			std::filesystem::create_directories(s_ArtifactDir, ec);
			if (s_JunitPath.empty())
				s_JunitPath = DefaultJunitPath();

			// Complete ini override: ImGui reads/writes only inside the
			// artifact dir, and the editor's early manual readers follow
			// via Editor::SetPersistedIniPath (set by the launcher);
			// io.IniFilename borrows our string for the whole run.
			s_IniPath = IniPath();
			ImGui::GetIO().IniFilename = s_IniPath.c_str();

			s_Engine = ImGuiTestEngine_CreateContext();
			ImGuiTestEngineIO &io = ImGuiTestEngine_GetIO(s_Engine);
			io.ConfigVerboseLevel = ImGuiTestVerboseLevel_Info;
			io.ConfigSavedSettings = false;
			// Captures run on the presentation thread; failures leave a
			// screenshot in the artifact dir (relocated from ./output).
			io.ConfigCaptureEnabled = true;
			io.ConfigCaptureOnError = true;
			io.ScreenCaptureFunc = ScreenCaptureRHI;
			io.ConfigWatchdogWarning = s_TimeoutSeconds * 0.5f;
			io.ConfigWatchdogKillTest = s_TimeoutSeconds * 0.75f;
			// Crash-safe export: a crash mid-test still leaves JUnit output.
			io.ExportResultsFormat = ImGuiTestEngineExportFormat_JUnitXml;
			io.ExportResultsFilename = s_JunitPath.c_str();

			ImGuiTest *test = nullptr;
			test = IM_REGISTER_TEST(s_Engine, "editor", "texture_lifetime");
			test->TestFunc = TestTextureLifetime;
			test = IM_REGISTER_TEST(s_Engine, "editor", "select_and_edit_known_node");
			test->TestFunc = TestSelectAndEditKnownNode;
			test = IM_REGISTER_TEST(s_Engine, "editor", "hierarchy_selection");
			test->TestFunc = TestHierarchySelection;
			test = IM_REGISTER_TEST(s_Engine, "editor", "viewport_picking");
			test->TestFunc = TestViewportPicking;
			test = IM_REGISTER_TEST(s_Engine, "editor", "inspector_edit_dirty_undo");
			test->TestFunc = TestInspectorEditDirtyUndo;
			test = IM_REGISTER_TEST(s_Engine, "editor", "cluster_settings_debug");
			test->TestFunc = TestClusterSettingsDebug;
			test = IM_REGISTER_TEST(s_Engine, "editor", "cluster_lod_editor");
			test->TestFunc = TestClusterLodEditor;
			test = IM_REGISTER_TEST(s_Engine, "editor", "settings_scene_config");
			test->TestFunc = TestSettingsSceneConfig;
			test = IM_REGISTER_TEST(s_Engine, "editor", "content_browser_mesh_preview");
			test->TestFunc = TestContentBrowserMeshPreview;
			test = IM_REGISTER_TEST(s_Engine, "editor", "profiler_tabs");
			test->TestFunc = TestProfilerTabs;
			test = IM_REGISTER_TEST(s_Engine, "editor", "capture_session");
			test->TestFunc = TestCaptureSession;
			test = IM_REGISTER_TEST(s_Engine, "editor", "file_save_open");
			test->TestFunc = TestFileSaveOpen;
			test = IM_REGISTER_TEST(s_Engine, "editor", "adaptive_probe_volume");
			test->TestFunc = TestAdaptiveProbeVolume;
			test = IM_REGISTER_TEST(s_Engine, "editor", "adaptive_probe_resize");
			test->TestFunc = TestAdaptiveProbeResize;
			test = IM_REGISTER_TEST(s_Engine, "editor", "console_autocomplete");
			test->TestFunc = TestConsoleAutocomplete;
			test = IM_REGISTER_TEST(s_Engine, "editor", "log_filter");
			test->TestFunc = TestLogFilter;
			test = IM_REGISTER_TEST(s_Engine, "editor", "confirm_dialog");
			test->TestFunc = TestConfirmDialog;
			test = IM_REGISTER_TEST(s_Engine, "editor", "scene_node_picker");
			test->GuiFunc = GuiSceneNodePicker;
			test->TestFunc = TestSceneNodePicker;
			// Intentional failure; only queued via --ui-test-group=perf.
			test = IM_REGISTER_TEST(s_Engine, "perf", "failure_probe");
			test->TestFunc = TestFailureProbe;

			ImGuiTestEngine_Start(s_Engine, ImGui::GetCurrentContext());
			s_Started = true;
			s_Ran = true;
			s_StartTime = std::chrono::steady_clock::now();

			ImGuiTestEngine_QueueTests(s_Engine,
				s_QueuePerfGroup ? ImGuiTestGroup_Perfs : ImGuiTestGroup_Tests,
				s_Filter.empty() ? nullptr : s_Filter.c_str());
			ImVector<ImGuiTestRunTask> queue;
			ImGuiTestEngine_GetTestQueue(s_Engine, &queue);
			if (queue.empty())
			{
				FURYE << "[uitest] filter '" << s_Filter << "' matched no tests";
				Finish(kExitEmpty);
				return;
			}
			FURYI << "[uitest] queued " << queue.Size << " test(s), timeout "
				<< s_TimeoutSeconds << "s, artifacts " << s_ArtifactDir;
		}

		void Pump()
		{
			if (!s_Active || s_Engine == nullptr || s_Finished)
				return;

			// Fixture must exist before every test frame; re-created after a
			// File -> Open replaces the scene.
			EnsureFixture();

			if (!s_Started)
				return; // empty selection already finished in Initialize

			if (ImGuiTestEngine_IsTestQueueEmpty(s_Engine))
			{
				ImGuiTestEngineResultSummary summary;
				ImGuiTestEngine_GetResultSummary(s_Engine, &summary);
				const bool failed = summary.CountTested > 0 && summary.CountSuccess != summary.CountTested;
				if (failed && s_FailureSettleFrames < 15)
				{
					// Let in-flight failure captures land before shutdown.
					++s_FailureSettleFrames;
					return;
				}
				Finish(failed ? kExitFailed : 0);
				return;
			}

			const double elapsed = std::chrono::duration<double>(
				std::chrono::steady_clock::now() - s_StartTime).count();
			if (elapsed > s_TimeoutSeconds)
			{
				FURYE << "[uitest] global timeout after " << elapsed << "s";
				ImGuiTestEngine_TryAbortEngine(s_Engine);
				Finish(kExitTimeout);
			}
		}

		void PreSwap() {}
		void PostSwap()
		{
			if (s_Engine != nullptr)
				ImGuiTestEngine_PostSwap(s_Engine);
		}

		void Shutdown()
		{
			if (s_Engine == nullptr)
				return;
			if (s_Started)
			{
				// Stop while the ImGui context is alive: joining runs the
				// coroutine, which asserts on the bound context.
				ImGuiTestEngine_Stop(s_Engine);
				s_Started = false;
				if (!s_Finished)
					ExportResults();
			}
			RelocateCaptures();
		}

		void DestroyEngine()
		{
			if (s_Engine == nullptr)
				return;
			// Documented order: DestroyContext after ImGui::DestroyContext.
			ImGuiTestEngine_DestroyContext(s_Engine);
			s_Engine = nullptr;
		}

		bool Ran() { return s_Ran; }
		int ExitCode() { return s_ExitCode; }

		const std::string &ArtifactDir() { return s_ArtifactDir; }

		void QueueOpenDialogResult(const std::string &path) { s_OpenDialogResults.push_back(path); }
		void QueueSaveDialogResult(const std::string &path) { s_SaveDialogResults.push_back(path); }

		bool ConsumeOpenDialogResult(std::string &out)
		{
			if (s_OpenDialogResults.empty())
				return false;
			out = s_OpenDialogResults.front();
			s_OpenDialogResults.pop_front();
			return true;
		}

		bool ConsumeSaveDialogResult(std::string &out)
		{
			if (s_SaveDialogResults.empty())
				return false;
			out = s_SaveDialogResults.front();
			s_SaveDialogResults.pop_front();
			return true;
		}

		void RecordRestartRequest(const std::string &scenePath) { s_LastRestartRequest = scenePath; }

		const std::string &LastRestartRequest() { return s_LastRestartRequest; }

		void RecordCaptureRelaunch() { s_LastCaptureRelaunch = true; }

		bool LastCaptureRelaunch() { return s_LastCaptureRelaunch; }
	}
}

#endif // FURY_UI_TEST_HOST && WITH_EDITOR
