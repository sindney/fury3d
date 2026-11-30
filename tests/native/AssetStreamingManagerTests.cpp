#include "Fury/AssetBackend.h"
#include "Fury/AssetStreamingManager.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace
{
	using namespace fury;
	using namespace std::chrono_literals;

	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	struct BackendState
	{
		std::mutex mutex;
		std::condition_variable cv;
		bool hold = false;
		bool failAll = false;
		std::vector<uint64_t> reads;

		void Release()
		{
			std::lock_guard<std::mutex> lock(mutex);
			hold = false;
			cv.notify_all();
		}

		bool WaitForReads(size_t count)
		{
			std::unique_lock<std::mutex> lock(mutex);
			return cv.wait_for(lock, 2s, [&] { return reads.size() >= count; });
		}

		size_t ReadCount()
		{
			std::lock_guard<std::mutex> lock(mutex);
			return reads.size();
		}
	};

	class StreamSession final : public AssetBackendSession
	{
	public:

		explicit StreamSession(std::shared_ptr<BackendState> state)
			: m_State(std::move(state))
		{
		}

		bool ReadAssetRange(const std::string& path, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error) override
		{
			std::unique_lock<std::mutex> lock(m_State->mutex);
			m_State->reads.push_back(offset);
			m_State->cv.notify_all();
			m_State->cv.wait(lock, [&] { return !m_State->hold; });
			if (m_State->failAll)
			{
				error = "read failed for " + path;
				return false;
			}
			out.assign(count, (unsigned char)(offset & 0xff));
			error.clear();
			return true;
		}

	private:

		std::shared_ptr<BackendState> m_State;
	};

	AssetStreamDescriptor Descriptor(AssetStreamKind kind, const std::string& path)
	{
		AssetStreamDescriptor descriptor;
		descriptor.canonicalPath = path;
		descriptor.kind = kind;
		descriptor.baseLevel = 2;
		const uint64_t costs[] = { 800000, 400000, 150000, 50000 };
		for (size_t i = 0; i < 4; ++i)
		{
			AssetStreamLevel level;
			level.sourceOffset = i * 100;
			level.sourceSize = 100;
			level.cpuBytes = costs[i] / 10;
			level.rhiBytes = costs[i] - level.cpuBytes;
			descriptor.levels.push_back(level);
		}
		return descriptor;
	}

	struct Fixture
	{
		Fixture()
			: state(std::make_shared<BackendState>()),
			loader([state = state]() { return std::make_unique<StreamSession>(state); }),
			manager(loader)
		{
			config.pool_mib = 64;
			config.texture_pool_mib = 64;
			config.mesh_pool_mib = 64;
			config.dwell_seconds = 0.0f;
			config.hidden_grace_seconds = 0.0f;
			config.queue_requests = 64;
			config.completion_requests = 64;
			config.upload_requests = 64;
			manager.Configure(config);
			manager.SetUploadHandler([this](AssetStreamUpload&& upload)
			{
				AssetStreamUploadAck ack;
				ack.registration = upload.registration;
				ack.detail = upload.detail;
				ack.actualRhiBytes = upload.descriptor->levels[upload.detail].rhiBytes;
				ack.success = !(failHighUploads && upload.detail < upload.descriptor->baseLevel);
				if (!ack.success)
					ack.error = "injected upload failure";
				manager.AcknowledgeUpload(ack);
			});
			loader.Initialize();
		}

		std::shared_ptr<BackendState> state;
		AssetStreamingConfig config;
		AssetLoader loader;
		AssetStreamingManager manager;
		bool failHighUploads = false;
	};

	void TestBasePromotionAndAccounting()
	{
		Fixture fixture;
		auto association = std::make_shared<int>(7);
		auto registration = fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "a.ktx"), association);
		CHECK(registration.generation != 0);
		CHECK(fixture.manager.Residency(registration.key).state == AssetResidencyState::Empty);
		fixture.manager.FlushStreaming();
		AssetResidency residency = fixture.manager.Residency(registration.key);
		CHECK(residency.baseReady);
		CHECK(residency.state == AssetResidencyState::Ready);
		CHECK(residency.residentFinest == 2);
		CHECK(residency.residentLevels[2] && residency.residentLevels[3]);
		CHECK(!residency.residentLevels[0] && !residency.residentLevels[1]);
		CHECK(residency.committedCpuBytes + residency.committedRhiBytes == 200000);
		CHECK(fixture.manager.PoolStats(AssetStreamKind::Texture).baseBytes == 200000);
		CHECK(fixture.manager.ReconcileAccounting());

		fixture.manager.RecordDemand(registration, 0, 1.0f, true, 1, 1.0f);
		fixture.manager.FlushStreaming();
		residency = fixture.manager.Residency(registration.key);
		CHECK(residency.state == AssetResidencyState::Ready);
		CHECK(residency.residentFinest == 0);
		CHECK(residency.committedCpuBytes + residency.committedRhiBytes == 1400000);
		CHECK(fixture.manager.Counters().promotions == 2);
		CHECK(fixture.manager.Counters().requests == 4);
		CHECK(fixture.state->ReadCount() == 4);
		fixture.manager.Pump(1.0f);
		CHECK(fixture.state->ReadCount() == 4);
		CHECK(fixture.manager.ReconcileAccounting());

		fixture.manager.ResizePools(false, 0, 0, 0);
		residency = fixture.manager.Residency(registration.key);
		CHECK(residency.baseReady);
		CHECK(residency.state == AssetResidencyState::Evicted);
		CHECK(residency.residentFinest == 2);
		CHECK(fixture.manager.Counters().evictions == 2);
		CHECK(fixture.manager.PoolStats(AssetStreamKind::Texture).overBudget);
		CHECK(fixture.manager.PoolStats(AssetStreamKind::Texture).residentBytes == 200000);
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.IsIdle());
		CHECK(fixture.manager.ReconcileAccounting());
	}

	void TestCrossAssetEvictionAndSeparatePools()
	{
		Fixture fixture;
		auto a = fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "a.ktx"));
		auto b = fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "b.ktx"));
		fixture.manager.FlushStreaming();
		fixture.manager.RecordDemand(b, 0, 1.0f, true, 1, 1.0f);
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Residency(b.key).residentFinest == 0);

		fixture.config.pool_mib = 1;
		fixture.manager.Configure(fixture.config);
		fixture.manager.RecordDemand(b, 2, 0.0f, false, 2, 2.0f);
		fixture.manager.RecordDemand(a, 0, 1.0f, true, 2, 2.0f);
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Counters().evictions >= 2);
		CHECK(fixture.manager.Residency(b.key).residentFinest == 2);
		CHECK(fixture.manager.Residency(a.key).residentLevels[1]);
		CHECK(!fixture.manager.Residency(a.key).residentLevels[0]);
		CHECK(fixture.manager.ReconcileAccounting());

		fixture.manager.RecordDemand(a, 2, 0.0f, false, 3, 3.0f);
		fixture.manager.RecordDemand(b, 0, 1.0f, true, 3, 3.0f);
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Residency(b.key).residentLevels[1]);
		CHECK(!fixture.manager.Residency(a.key).residentLevels[1]);
		CHECK(fixture.manager.Counters().evictions >= 3);
		CHECK(fixture.manager.ReconcileAccounting());

		Fixture separate;
		separate.config.separate_pools = true;
		separate.config.texture_pool_mib = 1;
		separate.config.mesh_pool_mib = 0;
		separate.manager.Configure(separate.config);
		auto texture = separate.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "texture.ktx"));
		auto mesh = separate.manager.RegisterAsset(Descriptor(AssetStreamKind::Mesh, "mesh.mstr"));
		separate.manager.FlushStreaming();
		CHECK(separate.manager.PoolStats(AssetStreamKind::Mesh).overBudget);
		CHECK(!separate.manager.PoolStats(AssetStreamKind::Texture).overBudget);
		separate.manager.RecordDemand(texture, 0, 1.0f, true, 1, 1.0f);
		separate.manager.FlushStreaming();
		CHECK(separate.manager.Residency(texture.key).residentLevels[1]);
		CHECK(!separate.manager.Residency(mesh.key).residentLevels[1]);
		CHECK(separate.manager.ReconcileAccounting());

		Fixture overBudget;
		overBudget.config.pool_mib = 0;
		overBudget.manager.Configure(overBudget.config);
		auto base = overBudget.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "base.ktx"));
		overBudget.manager.FlushStreaming();
		overBudget.manager.RecordDemand(base, 0, 1.0f, true, 1, 1.0f);
		overBudget.manager.FlushStreaming();
		CHECK(overBudget.manager.Residency(base.key).baseReady);
		CHECK(!overBudget.manager.Residency(base.key).residentLevels[1]);
		CHECK(overBudget.manager.PoolStats(AssetStreamKind::Texture).overBudget);
	}

	void TestTexturePrefixPreservedUnderPressure()
	{
		Fixture fixture;
		fixture.config.pool_mib = 1;
		fixture.manager.Configure(fixture.config);
		auto registration = fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "prefix.ktx"));
		fixture.manager.FlushStreaming();
		fixture.manager.RecordDemand(registration, 1, 0.8f, true, 1, 1.0f);
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Residency(registration.key).residentFinest == 1);
		uint64_t requests = fixture.manager.Counters().requests;
		fixture.manager.RecordDemand(registration, 0, 1.0f, true, 2, 2.0f);
		fixture.manager.Pump(2.0f);
		AssetResidency residency = fixture.manager.Residency(registration.key);
		CHECK(residency.baseReady);
		CHECK(residency.residentFinest == 1);
		CHECK(!residency.residentLevels[0]);
		CHECK(residency.residentLevels[1] && residency.residentLevels[2] && residency.residentLevels[3]);
		CHECK(fixture.manager.Counters().requests == requests);
		CHECK(fixture.manager.Counters().evictions == 0);
		CHECK(fixture.manager.Counters().uploadFailures == 0);
		CHECK(fixture.manager.ReconcileAccounting());
	}

	void TestFailureBackoffAndUploadFallback()
	{
		Fixture fixture;
		fixture.state->failAll = true;
		auto registration = fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "bad.ktx"));
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Residency(registration.key).state == AssetResidencyState::Failed);
		size_t reads = fixture.state->ReadCount();
		CHECK(reads == 2);
		fixture.manager.Pump(0.1f);
		CHECK(fixture.state->ReadCount() == reads);
		fixture.manager.Pump(1.0f);
		CHECK(fixture.state->WaitForReads(reads * 2));
		fixture.manager.Pump(1.05f);
		CHECK(fixture.manager.Counters().failures == 4);

		Fixture upload;
		upload.failHighUploads = true;
		auto fallback = upload.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "fallback.ktx"));
		upload.manager.FlushStreaming();
		upload.manager.RecordDemand(fallback, 0, 1.0f, true, 1, 1.0f);
		upload.manager.FlushStreaming();
		AssetResidency residency = upload.manager.Residency(fallback.key);
		CHECK(residency.baseReady);
		CHECK(residency.residentFinest == 2);
		CHECK(residency.state == AssetResidencyState::Failed);
		CHECK(upload.manager.Counters().uploadFailures == 1);
		CHECK(upload.manager.ReconcileAccounting());
	}

	void TestStaleGenerationAndControls()
	{
		Fixture fixture;
		fixture.state->hold = true;
		auto descriptor = Descriptor(AssetStreamKind::Texture, "reuse.ktx");
		auto oldRegistration = fixture.manager.RegisterAsset(descriptor);
		fixture.manager.Pump(0.0f);
		CHECK(fixture.state->WaitForReads(1));
		fixture.manager.UnregisterAsset(oldRegistration.key);
		auto current = fixture.manager.RegisterAsset(descriptor);
		CHECK(current.generation != oldRegistration.generation);
		fixture.state->Release();
		fixture.manager.FlushStreaming();
		CHECK(fixture.manager.Residency(current.key).baseReady);
		CHECK(fixture.manager.Counters().staleResults >= 2);
		fixture.manager.RecordDemand(oldRegistration, 0, 1.0f, true, 4, 4.0f);
		CHECK(fixture.manager.Residency(current.key).desiredLevel == 2);

		Fixture controls;
		auto mesh = controls.manager.RegisterAsset(Descriptor(AssetStreamKind::Mesh, "mesh.mstr"));
		controls.manager.Pause();
		controls.manager.Pump(0.0f);
		CHECK(controls.state->ReadCount() == 0);
		controls.manager.Resume();
		controls.manager.FlushStreaming();
		CHECK(controls.manager.Residency(mesh.key).baseReady);
		controls.manager.ForceFullDetail(true);
		controls.manager.FlushStreaming(true);
		CHECK(controls.manager.Residency(mesh.key).residentLevels[0]);
		CHECK(controls.manager.Residency(mesh.key).state == AssetResidencyState::Ready);
	}

	void TestShutdownWithActiveRead()
	{
		Fixture fixture;
		fixture.state->hold = true;
		fixture.manager.RegisterAsset(Descriptor(AssetStreamKind::Texture, "pending.ktx"));
		fixture.manager.Pump(0.0f);
		CHECK(fixture.state->WaitForReads(1));
		auto shutdown = std::async(std::launch::async, [&] { fixture.manager.Shutdown(); });
		std::this_thread::sleep_for(20ms);
		CHECK(shutdown.wait_for(0s) == std::future_status::timeout);
		fixture.state->Release();
		CHECK(shutdown.wait_for(2s) == std::future_status::ready);
		CHECK(fixture.state->ReadCount() == 1);
	}
}

int main()
{
	TestBasePromotionAndAccounting();
	TestCrossAssetEvictionAndSeparatePools();
	TestTexturePrefixPreservedUnderPressure();
	TestFailureBackoffAndUploadFallback();
	TestStaleGenerationAndControls();
	TestShutdownWithActiveRead();
	if (failures != 0)
	{
		std::cerr << failures << " asset streaming manager checks failed" << std::endl;
		return 1;
	}
	std::cout << "Asset streaming manager tests passed" << std::endl;
	return 0;
}
