#ifndef _FURY_SCENE_H_
#define _FURY_SCENE_H_

#include <memory>
#include <string>
#include <vector>

#include "Fury/ConfigLayers.h"
#include "Fury/Entity.h"
#include "Fury/Vector4.h"

namespace fury
{
	class EntityManager;

	class SceneNode;

	class SceneManager;

	class Material;

	class Mesh;

	class RenderSettings;

	class FURY_API Scene : public Entity
	{
	public:

		typedef std::shared_ptr<Scene> Ptr;

		static Ptr Active;

		// Scene file format version; absent in files = 1.
		static constexpr int kFormatVersion = 4;

		// Sibling config path of a scene document: <stem>.config.json.
		static std::string ConfigPathFor(const std::string &scenePath);

		// Variables of a scene's sibling config without loading the scene.
		// A loose file wins over a packed copy.
		static ConfigVariables ReadConfigFile(const std::string &scenePath);

		// Rebuilds the config layers with the scene's config applied.
		static void ApplyConfigLayers(const Ptr &scene);

		// Resolves a relative asset path. "Engine/..." -> cwd/Resource/...
		// (engine-shared); anything else -> scene's working_dir (project).
		static std::string ResolveAsset(const std::string &path);

		// Legacy path resolver: prepends the active scene's working_dir
		// to non-absolute paths. No prefix awareness. New callers
		// should use ResolveAsset instead.
		static std::string Path(const std::string &path);

		static std::shared_ptr<EntityManager> Manager();

		static Ptr Create(const std::string &name, const std::string &workingDir, const std::shared_ptr<SceneManager> &sceneManager = nullptr);

	protected:

		std::shared_ptr<SceneNode> m_RootNode;

		std::shared_ptr<SceneManager> m_SceneManager;

		std::shared_ptr<EntityManager> m_EntityManager;

		std::string m_WorkingDir;

		std::string m_ClusterDdcRoot;

		bool m_AllowMissingClusterLodForMigration = false;

		// Per-scene render settings (pipeline path, HDR, CSM,
		// postprocess chain). Always non-null.
		std::shared_ptr<RenderSettings> m_RenderSettings;

		// Console variable values the scene was authored with; written
		// verbatim to the sibling config file.
		ConfigVariables m_Config;
		uint64_t m_ConfigRevision = 0;

		// Path of the scene document this scene was loaded from or saved
		// to; empty for a scene without a file.
		std::string m_FilePath;

		// Optional per-scene physics settings ("physics" block). Only
		// serialized when the block was present at load or set at runtime.
		Vector4 m_PhysicsGravity = Vector4(0.0f, -981.0f, 0.0f, 0.0f);

		bool m_HasPhysicsSettings = false;

	public:

		Scene(const std::string &name, const std::string &workingDir, const std::shared_ptr<SceneManager> &sceneManager = nullptr);

		~Scene();

		void Clear();

		void Serialize(Archive& ar) override;

		std::shared_ptr<SceneNode> GetRootNode() const;

		std::shared_ptr<SceneManager> GetSceneManager() const;

		std::shared_ptr<EntityManager> GetEntityManager() const;

		// extra resources prepends this to filepath when loading.
		std::string GetWorkingDir() const;

		void SetWorkingDir(const std::string &path);

		void SetClusterDdcRoot(const std::string &path) { m_ClusterDdcRoot = path; }

		const std::string &GetClusterDdcRoot() const { return m_ClusterDdcRoot; }

		void SetAllowMissingClusterLodForMigration(bool allow) { m_AllowMissingClusterLodForMigration = allow; }

		// Per-scene render settings; the editor writes through this.
		// Mark the scene dirty after edits.
		std::shared_ptr<RenderSettings> GetRenderSettings() const;

		const std::string &GetFilePath() const { return m_FilePath; }

		void SetFilePath(const std::string &path) { m_FilePath = path; }

		const ConfigVariables &GetConfig() const { return m_Config; }
		uint64_t GetConfigRevision() const { return m_ConfigRevision; }

		void SetConfigMap(ConfigVariables config) { m_Config = std::move(config); }

		bool GetConfig(const std::string &name, std::string &value) const;

		std::vector<std::string> GetConfigNames() const;

		// Validates and stores a config entry, then applies it to the
		// running session when the variable is runtime-capable. A
		// startup-read-only entry is stored and applies at the next launch.
		bool SetConfig(const std::string &name, const std::string &value, std::string &error);

		// Replaces the config with the sibling config of `scenePath`.
		bool LoadConfig(const std::string &scenePath);

		// Writes the config to the sibling file of the scene's path.
		bool SaveConfig(std::string &error) const;

		// Takes another scene's config and rebuilds the layers with it.
		void AdoptConfig(const Scene &other);

		// Per-scene physics gravity (cm/s^2, default (0,-981,0)). Setting it
		// marks the physics block for serialization and applies it to the
		// PhysicsWorld when one exists.
		Vector4 GetPhysicsGravity() const { return m_PhysicsGravity; }
		void SetPhysicsGravity(const Vector4 &gravity);
		bool HasPhysicsSettings() const { return m_HasPhysicsSettings; }
	};
}

#endif // _FURY_SCENE_H_
