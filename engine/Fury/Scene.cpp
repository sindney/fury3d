#include "Fury/Scene.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <functional>
#include <set>
#include <system_error>
#include <unordered_map>
#include <vector>

#include "Fury/AnimationClip.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/Archive.h"
#include "Fury/AssetBackend.h"
#include "Fury/AssetLoader.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/ClusterLodImport.h"
#include "Fury/ClusterLodPayloadStore.h"
#include "Fury/DdcStore.h"
#include "Fury/FileUtil.h"
#include "Fury/EntityManager.h"
#include "Fury/Heightmap.h"
#include "Fury/Joint.h"
#include "Fury/ParticleSystem.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/OcTree.h"
#include "Fury/PhysicsWorld.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/RenderSettings.h"
#include "Fury/SceneNode.h"
#include "Fury/Texture.h"

namespace fury {
Scene::Ptr Scene::Active = nullptr;

template<typename T>
void SerializeSceneAssets(Archive& ar, const char* name, ArchiveFieldPolicy policy,
	const std::shared_ptr<EntityManager>& manager)
{
	if (ar.IsLoading())
	{
		if (!ar.EnterArray(name, policy)) return;
		std::set<std::string> warned;
		for (size_t i = 0; i < ar.GetArraySize(); ++i)
		{
			ar.SetArrayIndex(i);
			if (!ar.EnterObject()) continue;
			auto ptr = T::Create("temp");
			ptr->Serialize(ar);
			if (!manager->Add(ptr) && !ptr->GetPath().empty() && warned.insert(ptr->GetPath()).second)
				FURYW << "Scene::Load: duplicate asset path '" << ptr->GetPath()
					  << "' -- first registered entry wins";
			ar.LeaveObject();
		}
		ar.LeaveArray();
		return;
	}
	if (!ar.EnterArray(name, policy)) return;
	// The EntityManager keeps assets in hash-ordered maps; sort them so the
	// saved document does not depend on registration order.
	std::vector<std::shared_ptr<T>> assets;
	manager->ForEach<T>([&](const std::shared_ptr<T>& ptr) -> bool
	{
		assets.push_back(ptr);
		return true;
	});
	std::sort(assets.begin(), assets.end(),
		[](const std::shared_ptr<T>& a, const std::shared_ptr<T>& b)
		{
			const int pathCmp = a->GetPath().compare(b->GetPath());
			if (pathCmp != 0) return pathCmp < 0;
			const int nameCmp = a->GetName().compare(b->GetName());
			if (nameCmp != 0) return nameCmp < 0;
			return a->GetUUID() < b->GetUUID();
		});
	for (const auto& ptr : assets)
	{
		if (!ar.IsValid()) break;
		if (ar.EnterObject())
		{
			ptr->Serialize(ar);
			ar.LeaveObject();
		}
	}
	ar.LeaveArray();
}

void PrefetchSceneTextures(Archive& ar)
{
	if (!ar.EnterArray("textures", ArchiveFieldPolicy::Optional)) return;
	AssetLoader& loader = AssetLoader::Get();
	if (loader.IsUp())
	{
		for (size_t i = 0; i < ar.GetArraySize(); ++i)
		{
			ar.SetArrayIndex(i);
			if (!ar.EnterObject()) continue;
			std::string path, name;
			ar << Optional("path", path);
			ar << Optional("name", name);
			if (path.empty()) path = name;
			if (!path.empty()) loader.Prefetch(Scene::ResolveAsset(path));
			ar.LeaveObject();
		}
		loader.Flush();
	}
	ar.LeaveArray();
}

std::string Scene::Path(const std::string& path) {
	if (Scene::Active != nullptr)
		return Scene::Active->GetWorkingDir() + path;
	else
		return path;
}

namespace { constexpr const char* kEnginePrefix = "Engine/"; }
namespace { constexpr const char* kEngineAssetRoot = "Resource/"; }

std::string Scene::ResolveAsset(const std::string& path) {
	if (path.empty()) return path;

	// Engine asset: strip "Engine/" and resolve to the engine resource
	// root (cwd + "Resource/"). The engine resource root lives next
	// to fury/furye on a typical launch (cwd = examples/).
	if (path.compare(0, std::strlen(kEnginePrefix), kEnginePrefix) == 0) {
		const std::string rest = path.substr(std::strlen(kEnginePrefix));
		return FileUtil::GetAbsPath() + kEngineAssetRoot + rest;
	}

	// Project asset: scene's working_dir + path (the Scene::Path semantics).
	return Scene::Path(path);
}

std::shared_ptr<EntityManager> Scene::Manager() {
	ASSERT_MSG(Scene::Active != nullptr, "Scene::Active == nullptr");
	return Scene::Active->GetEntityManager();
}

Scene::Ptr Scene::Create(const std::string& name, const std::string& workingDir, const std::shared_ptr<SceneManager>& sceneManager) {
	return std::make_shared<Scene>(name, workingDir, sceneManager);
}

Scene::Scene(const std::string& name, const std::string& workingDir, const std::shared_ptr<SceneManager>& sceneManager)
	: Entity(name), m_WorkingDir(workingDir) {
	m_TypeIndex = typeid(Scene);
	if (sceneManager == nullptr)
		m_SceneManager = OcTree::Create();
	else
		m_SceneManager = sceneManager;

	m_EntityManager = EntityManager::Create();
	m_RootNode = SceneNode::Create("RootNode");

	// Defaults: LDR, CSM on, empty chain (legacy behavior).
	m_RenderSettings = std::make_shared<RenderSettings>();
}

Scene::~Scene() {
	FURYD << "Scene " << m_Name << " Destoried!";
	Clear();
}

void Scene::Clear() {
	m_EntityManager->RemoveAll();
	m_SceneManager->Clear();
	m_RootNode->RemoveAllChilds();
	m_RootNode->RemoveAllComponents();
	// Reset render settings to defaults; Load replaces this if the
	// scene carries the block.
	m_RenderSettings = std::make_shared<RenderSettings>();
	m_Config.clear();
	m_FilePath.clear();
}

namespace {
	void RefreshProbeVolumeStaleness(const SceneNode::Ptr &node)
	{
		if (!node) return;
		if (auto volume = node->GetComponent<AdaptiveProbeVolume>())
			volume->RefreshStaleness();
		for (unsigned int i = 0; i < node->GetChildCount(); ++i)
			RefreshProbeVolumeStaleness(node->GetChildAt(i));
	}
}

void Scene::Serialize(Archive& ar) {
	int version = ar.IsLoading() ? 1 : kFormatVersion;
	ar << Optional("version", version);
	if (!ar.IsLoading() && Scene::Active.get() == this)
		RefreshProbeVolumeStaleness(m_RootNode);
	if (ar.IsLoading()) {
		if (version > kFormatVersion) {
			ar.SetError("scene format version " + std::to_string(version) +
				" is newer than supported " + std::to_string(kFormatVersion));
			return;
		}
		if (version < kFormatVersion) {
			ar.SetError("scene format version " + std::to_string(version) +
				" is older than supported " + std::to_string(kFormatVersion) +
				"; engine-wide settings moved to the scene's config file");
			return;
		}
		ar.SetVersion(version);
		Clear();
		m_HasPhysicsSettings = false;
		m_PhysicsGravity = Vector4(0.0f, -981.0f, 0.0f, 0.0f);
	}
	Entity::SerializeFields(ar);

	if (ar.IsLoading() && !AssetStreamingRuntime::Enabled()) PrefetchSceneTextures(ar);
	SerializeSceneAssets<Texture>(ar, "textures", ArchiveFieldPolicy::Optional, m_EntityManager);
	SerializeSceneAssets<Material>(ar, "materials", ArchiveFieldPolicy::Required, m_EntityManager);
	SerializeSceneAssets<Mesh>(ar, "meshes", ArchiveFieldPolicy::Required, m_EntityManager);
	SerializeSceneAssets<AnimationClip>(ar, "animations", ArchiveFieldPolicy::Optional, m_EntityManager);
	SerializeSceneAssets<ParticleSystem>(ar, "particleSystems", ArchiveFieldPolicy::Optional, m_EntityManager);
	SerializeSceneAssets<Heightmap>(ar, "heightmaps", ArchiveFieldPolicy::Optional, m_EntityManager);
	if (!ar.IsValid()) return;

	if (ar.EnterObject("nodes")) {
		m_RootNode->Serialize(ar);
		ar.LeaveObject();
	}
	if (!ar.IsValid()) return;

	if (ar.EnterObject("renderSettings", ArchiveFieldPolicy::Optional)) {
		m_RenderSettings->Serialize(ar);
		ar.LeaveObject();
	}
	if (!ar.IsValid()) return;
	if (ar.EnterObject("physics", ar.IsLoading() ? ArchiveFieldPolicy::Optional : ArchiveFieldPolicy::Conditional, m_HasPhysicsSettings)) {
		if (ar.IsLoading()) m_HasPhysicsSettings = true;
		ar << Required("gravity", m_PhysicsGravity);
		ar.LeaveObject();
	}
	if (!ar.IsLoading()) return;

	std::unordered_map<std::string, std::shared_ptr<SceneNode>> nodesByUUID, nodesByName;
	std::function<void(const std::shared_ptr<SceneNode>&)> collectNodes =
		[&](const std::shared_ptr<SceneNode>& n) {
		if (!n) return;
		nodesByUUID.emplace(n->GetUUID(), n);
		nodesByName.emplace(n->GetName(), n);
		for (unsigned int i = 0; i < n->GetChildCount(); ++i)
			collectNodes(n->GetChildAt(i));
	};
	collectNodes(m_RootNode);

	m_EntityManager->ForEach<Mesh>([&](const Mesh::Ptr& mesh) -> bool {
		unsigned int jcount = mesh->GetJointCount();
		for (unsigned int i = 0; i < jcount; ++i) {
			auto joint = mesh->GetJointAt(i);
			if (!joint || joint->GetSceneNode()) continue;
			const auto &uuid = joint->GetSceneNodeUUID();
			std::shared_ptr<SceneNode> node;
			if (!uuid.empty()) {
				auto it = nodesByUUID.find(uuid);
				if (it != nodesByUUID.end()) node = it->second;
			}
			if (!node) {
				auto it = nodesByName.find(joint->GetName());
				if (it != nodesByName.end()) node = it->second;
			}
			if (node) joint->SetSceneNode(node);
		}
		return true;
	});

	DdcStore cluster_ddc(DdcStore::ResolveRoot(m_ClusterDdcRoot));
	m_EntityManager->ForEach<Mesh>([&](const Mesh::Ptr& mesh) -> bool {
		const ClusterLodDescriptor *descriptor = mesh->GetClusterLodDescriptor();
		if (!descriptor) {
#if !PLATFORM_EMSCRIPTEN
			if (IsClusterLodEligibleMesh(*mesh) && !m_AllowMissingClusterLodForMigration) {
				ar.SetError("missing mandatory cluster descriptor for mesh '" + mesh->GetName() + "'");
				return false;
			}
#endif
			return true;
		}
		const uint64_t sourceHash = mesh->IsStreamed() ? mesh->GetStreamSourceContentHash() : MeshContentHash(mesh.get());
		if (descriptor->content_hash != sourceHash) {
			ar.SetError("stale cluster descriptor for mesh '" + mesh->GetName() + "'");
			return false;
		}
		const uint32_t sourceVertexCount = mesh->IsStreamed() ? mesh->GetStreamVertexCount()
			: static_cast<uint32_t>(mesh->Positions.Data.size() / 3);
		std::string error;
		ClusterLodPayloadResult payload = LoadClusterLodPayload(*descriptor,
			sourceVertexCount, cluster_ddc, error);
		if (!payload) {
			ar.SetError("mesh '" + mesh->GetName() + "': " + error);
			return false;
		}
		mesh->SetClusterLodAsset(payload.asset);
		return true;
	});
	if (!ar.IsValid()) return;

	m_EntityManager->ForEach<Material>([&](const Material::Ptr& mat) -> bool {
		for (const auto& kv : mat->GetTextures())
			if (kv.second) m_EntityManager->Add(kv.second);
		return true;
	});
	m_SceneManager->AddSceneNodeRecursively(m_RootNode);

	if (PhysicsWorld::Exists())
		PhysicsWorld::Instance()->SetGravity(m_PhysicsGravity);
}



std::shared_ptr<SceneNode> Scene::GetRootNode() const {
	return m_RootNode;
}

std::shared_ptr<SceneManager> Scene::GetSceneManager() const {
	return m_SceneManager;
}

std::shared_ptr<EntityManager> Scene::GetEntityManager() const {
	return m_EntityManager;
}

std::string Scene::GetWorkingDir() const {
	return m_WorkingDir;
}

void Scene::SetWorkingDir(const std::string& path) {
	m_WorkingDir = path;
}

std::shared_ptr<RenderSettings> Scene::GetRenderSettings() const {
	return m_RenderSettings;
}

std::string Scene::ConfigPathFor(const std::string& scenePath) {
	const std::size_t slash = scenePath.find_last_of("/\\");
	const std::size_t dot = scenePath.find_last_of('.');
	const bool hasExtension = dot != std::string::npos && (slash == std::string::npos || dot > slash);
	return scenePath.substr(0, hasExtension ? dot : scenePath.size()) + ".config.json";
}

ConfigVariables Scene::ReadConfigFile(const std::string& scenePath) {
	const std::string path = ConfigPathFor(scenePath);
	std::vector<std::string> warnings;
	ConfigVariables variables = ConfigLayers::ReadLooseOrPacked(path, warnings);
	for (const std::string& warning : warnings) FURYW << "scene config '" << path << "': " << warning;
	return variables;
}

void Scene::ApplyConfigLayers(const Ptr& scene) {
	auto& layers = ConfigLayers::Instance();
	layers.ReloadFiles();
	layers.Rebuild(scene ? &scene->GetConfig() : nullptr,
		scene ? scene->GetFilePath() : std::string());
}

bool Scene::GetConfig(const std::string& name, std::string& value) const {
	auto found = m_Config.find(ConsoleManager::CanonicalName(name));
	if (found == m_Config.end()) return false;
	value = found->second;
	return true;
}

std::vector<std::string> Scene::GetConfigNames() const {
	std::vector<std::string> names;
	names.reserve(m_Config.size());
	for (const auto& pair : m_Config) names.push_back(pair.first);
	return names;
}

bool Scene::SetConfig(const std::string& name, const std::string& value, std::string& error) {
	auto entry = ConsoleManager::Instance().Find(name);
	if (!entry || entry->Descriptor().kind != ConsoleKind::Variable) {
		error = "unknown console variable '" + name + "'";
		return false;
	}
	std::string canonical;
	if (!entry->ValidateValue(value, canonical, error)) return false;
	m_Config[entry->Descriptor().name] = canonical;
	if (Scene::Active.get() != this || HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly)) return true;
	std::string applyError;
	if (!ConfigLayers::Instance().ApplyStored(entry->Descriptor().name, canonical, applyError))
		FURYW << "scene config '" << m_Name << "': " << applyError;
	return true;
}

bool Scene::LoadConfig(const std::string& scenePath) {
	m_FilePath = scenePath;
	m_Config = ReadConfigFile(scenePath);
	++m_ConfigRevision;
	return true;
}

bool Scene::SaveConfig(std::string& error) const {
	if (m_FilePath.empty()) {
		error = "the scene has no file path";
		return false;
	}
	const std::string path = ConfigPathFor(m_FilePath);
	if (m_Config.empty()) {
		std::error_code filesystemError;
		std::filesystem::remove(path, filesystemError);
		if (filesystemError) {
			error = "cannot remove '" + path + "': " + filesystemError.message();
			return false;
		}
		return true;
	}
	return ConfigLayers::WriteLooseFile(path, m_Config, error);
}

void Scene::AdoptConfig(const Scene& other) {
	m_Config = other.m_Config;
	m_FilePath = other.m_FilePath;
	++m_ConfigRevision;
	if (Scene::Active.get() == this) Scene::ApplyConfigLayers(Scene::Active);
}

void Scene::SetPhysicsGravity(const Vector4 &gravity) {
	m_PhysicsGravity = gravity;
	m_HasPhysicsSettings = true;
	if (PhysicsWorld::Exists())
		PhysicsWorld::Instance()->SetGravity(gravity);
}
} // namespace fury
