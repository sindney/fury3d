#include "Fury/ProbeVolumeAsset.h"

#include "Fury/AssetBackend.h"
#include "Fury/EntityManager.h"
#include "Fury/EntityUtil.h"
#include "Fury/Log.h"
#include "Fury/Scene.h"

namespace fury
{
	ProbeVolumeAsset::Ptr ProbeVolumeAsset::Create(const std::string &path)
	{
		return std::make_shared<ProbeVolumeAsset>(path);
	}

	ProbeVolumeAsset::Ptr ProbeVolumeAsset::Resolve(const std::string &path)
	{
		if (path.empty() || Scene::Active == nullptr)
			return nullptr;
		auto manager = Scene::Active->GetEntityManager();
		if (manager == nullptr)
			return nullptr;
		if (auto existing = manager->Get<ProbeVolumeAsset>(path))
		{
			if (existing->IsValid() || existing->Load())
				return existing;
			return nullptr;
		}
		auto asset = Create(path);
		if (!asset->Load())
			return nullptr;
		if (!manager->Add(asset))
			return manager->Get<ProbeVolumeAsset>(path);
		return asset;
	}

	ProbeVolumeAsset::ProbeVolumeAsset(const std::string &path) : Entity(PathBasename(path)), m_FilePath(path)
	{
		m_TypeIndex = typeid(ProbeVolumeAsset);
	}

	void ProbeVolumeAsset::SetPath(const std::string &path)
	{
		m_FilePath = path;
		m_Name = PathBasename(path);
		m_Valid = false;
		m_Status = "unloaded";
		m_ContentHash.clear();
		m_Data = ProbeVolumeData{};
		m_GPUState.reset();
	}

	bool ProbeVolumeAsset::Load()
	{
		m_Valid = false;
		if (m_FilePath.empty())
		{
			m_Status = "no probe asset path";
			return false;
		}
		std::vector<unsigned char> bytes;
		const std::string resolved = Scene::ResolveAsset(m_FilePath);
		if (!AssetBackend::ReadAssetBytes(resolved, bytes))
		{
			m_Status = "probe asset not found: " + m_FilePath;
			FURYW << m_Status;
			return false;
		}
		return LoadFromBytes(bytes);
	}

	bool ProbeVolumeAsset::LoadFromBytes(const std::vector<unsigned char> &bytes)
	{
		ProbeVolumeData decoded;
		std::string error;
		if (!DecodeProbeVolume(bytes, decoded, error))
		{
			m_Valid = false;
			m_Status = "invalid probe asset " + m_FilePath + ": " + error;
			FURYW << m_Status;
			return false;
		}
		m_Data = std::move(decoded);
		m_GPUState.reset();
		m_ContentHash = m_Data.ContentHash;
		m_Valid = true;
		m_Status = "current";
		return true;
	}

	std::shared_ptr<ProbeVolumeGPUState> ProbeVolumeAsset::GetGPUState()
	{
		if (m_GPUState == nullptr)
		{
			m_GPUState = std::make_shared<ProbeVolumeGPUState>();
			m_GPUState->Data = std::make_shared<ProbeVolumeData>(m_Data);
		}
		return m_GPUState;
	}

	void ProbeVolumeAsset::SetData(ProbeVolumeData &&data)
	{
		std::vector<unsigned char> encoded;
		std::string error;
		if (!EncodeProbeVolume(data, encoded, error))
		{
			m_Valid = false;
			m_Status = "invalid probe bake: " + error;
			FURYW << m_Status;
			return;
		}
		m_ContentHash = data.ContentHash;
		m_Data = std::move(data);
		m_GPUState.reset();
		m_Valid = true;
		m_Status = "current";
	}
}
