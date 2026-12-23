#include "Fury/AssetBackend.h"
#include "Fury/AssetLoader.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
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

	struct ReadGate
	{
		std::mutex mutex;
		std::condition_variable cv;
		bool hold = true;
		int entered = 0;
		std::vector<std::string> reads;

		void Release()
		{
			std::lock_guard<std::mutex> lock(mutex);
			hold = false;
			cv.notify_all();
		}

		bool WaitForReads(int count)
		{
			std::unique_lock<std::mutex> lock(mutex);
			return cv.wait_for(lock, 2s, [&] { return (int)reads.size() >= count; });
		}
	};

	class GatedSession final : public AssetBackendSession
	{
	public:

		explicit GatedSession(std::shared_ptr<ReadGate> gate)
			: m_Gate(std::move(gate))
		{
		}

		bool ReadAssetBytes(const std::string& path, std::vector<unsigned char>& out, std::string& error) override
		{
			return Read(path, 8, out, error);
		}

		bool ReadAssetRange(const std::string& path, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error) override
		{
			(void)offset;
			return Read(path, count, out, error);
		}

		bool ReadPackedBytes(const std::string& key, std::vector<unsigned char>& out, std::string& error) override
		{
			return Read(key, 8, out, error);
		}

		bool ReadPackedRange(const std::string& key, uint64_t offset, size_t count,
			std::vector<unsigned char>& out, std::string& error) override
		{
			(void)offset;
			return Read(key, count, out, error);
		}

	private:

		bool Read(const std::string& path, size_t count, std::vector<unsigned char>& out, std::string& error)
		{
			std::unique_lock<std::mutex> lock(m_Gate->mutex);
			m_Gate->reads.push_back(path);
			++m_Gate->entered;
			m_Gate->cv.notify_all();
			m_Gate->cv.wait(lock, [&] { return !m_Gate->hold; });
			out.assign(count, (unsigned char)(path.empty() ? 0 : path[0]));
			error.clear();
			return true;
		}

		std::shared_ptr<ReadGate> m_Gate;
	};

	AssetLoader::ReadRequest Request(const std::string& path, int priority = 0,
		uint64_t key = 1, uint64_t generation = 1, uint64_t bytes = 8)
	{
		AssetLoader::ReadRequest request;
		request.path = path;
		request.priority = priority;
		request.key = key;
		request.generation = generation;
		request.estimatedBytes = bytes;
		return request;
	}

	std::unique_ptr<AssetLoader> MakeLoader(const std::shared_ptr<ReadGate>& gate)
	{
		return std::make_unique<AssetLoader>([gate]()
		{
			return std::make_unique<GatedSession>(gate);
		});
	}

	bool WaitForCompleted(AssetLoader& loader, size_t count)
	{
		auto deadline = std::chrono::steady_clock::now() + 2s;
		while (std::chrono::steady_clock::now() < deadline)
		{
			if (loader.GetStats().completedRequests >= count)
				return true;
			std::this_thread::sleep_for(1ms);
		}
		return false;
	}

	void TestPriorityAndCoalescing()
	{
		auto gate = std::make_shared<ReadGate>();
		auto loader = MakeLoader(gate);
		loader->Initialize();
		CHECK(loader->SubmitRead(Request("block")));
		CHECK(gate->WaitForReads(1));
		CHECK(loader->SubmitRead(Request("low", 1)));
		CHECK(loader->SubmitRead(Request("high", 10)));
		CHECK(loader->SubmitRead(Request("medium", 5)));
		CHECK(!loader->SubmitRead(Request("high", 10)));
		gate->Release();
		loader->Flush();
		CHECK(gate->reads.size() == 4);
		CHECK(gate->reads[0] == "block");
		CHECK(gate->reads[1] == "high");
		CHECK(gate->reads[2] == "medium");
		CHECK(gate->reads[3] == "low");
		CHECK(loader->GetStats().duplicateRequests == 1);
		CHECK(std::count(gate->reads.begin(), gate->reads.end(), "high") == 1);
		std::vector<AssetLoader::ReadResult> results;
		CHECK(loader->TakeResults(results) == 4);
		CHECK(results[0].request.path == "high");
		CHECK(results[1].request.path == "medium");
		CHECK(results[2].request.path == "low");
		CHECK(results[3].request.path == "block");
		CHECK(loader->PendingCount() == 0);
	}

	void TestActiveFlushAndCompletedPump()
	{
		auto gate = std::make_shared<ReadGate>();
		auto loader = MakeLoader(gate);
		loader->Initialize();
		std::atomic<int> callbacks{ 0 };
		auto first = Request("block");
		first.cacheResult = true;
		first.callback = [&](const std::string&, bool ok) { if (ok) ++callbacks; };
		CHECK(loader->SubmitRead(std::move(first)));
		CHECK(gate->WaitForReads(1));
		auto second = Request("second");
		second.cacheResult = true;
		second.callback = [&](const std::string&, bool ok) { if (ok) ++callbacks; };
		CHECK(loader->SubmitRead(std::move(second)));
		auto flush = std::async(std::launch::async, [&] { loader->Flush(); });
		std::this_thread::sleep_for(20ms);
		CHECK(flush.wait_for(0s) == std::future_status::timeout);
		gate->Release();
		CHECK(flush.wait_for(2s) == std::future_status::ready);
		CHECK(callbacks == 2);
		CHECK(loader->PendingCount() == 0);

		auto completedGate = std::make_shared<ReadGate>();
		completedGate->hold = false;
		auto completedLoader = MakeLoader(completedGate);
		completedLoader->Initialize();
		std::atomic<int> completedCallbacks{ 0 };
		auto request = Request("done");
		request.cacheResult = true;
		request.callback = [&](const std::string&, bool) { ++completedCallbacks; };
		CHECK(completedLoader->SubmitRead(std::move(request)));
		CHECK(WaitForCompleted(*completedLoader, 1));
		CHECK(completedCallbacks == 0);
		CHECK(completedLoader->PendingCount() == 1);
		completedLoader->Flush();
		CHECK(completedCallbacks == 1);
		CHECK(completedLoader->PendingCount() == 0);
	}

	void TestQueueLimits()
	{
		auto gate = std::make_shared<ReadGate>();
		auto loader = MakeLoader(gate);
		AssetLoader::Limits limits;
		limits.maxRequests = 2;
		limits.maxPendingBytes = 16;
		limits.maxCacheBytes = 8;
		loader->Initialize(limits);
		auto active = Request("a");
		active.cacheResult = true;
		CHECK(loader->SubmitRead(std::move(active)));
		CHECK(gate->WaitForReads(1));
		auto queued = Request("b");
		queued.cacheResult = true;
		CHECK(loader->SubmitRead(std::move(queued)));
		CHECK(!loader->SubmitRead(Request("count")));
		CHECK(!loader->SubmitRead(Request("bytes", 0, 1, 1, 17)));
		CHECK(!loader->SubmitRead(Request("b")));
		CHECK(loader->GetStats().rejectedRequests == 2);
		CHECK(loader->GetStats().duplicateRequests == 1);
		CHECK(loader->GetStats().pendingBytes == 16);
		gate->Release();
		loader->Flush();
		CHECK(loader->PendingCount() == 0);
		CHECK(loader->GetStats().cachedBytes == 8);
		std::vector<unsigned char> bytes;
		CHECK(!loader->TakePrefetched("a", bytes));
		CHECK(loader->TakePrefetched("b", bytes));
		CHECK(loader->GetStats().cachedBytes == 0);
	}

	void TestCancellation()
	{
		auto gate = std::make_shared<ReadGate>();
		auto loader = MakeLoader(gate);
		loader->Initialize();
		CHECK(loader->SubmitRead(Request("active", 0, 1, 7)));
		CHECK(gate->WaitForReads(1));
		CHECK(loader->SubmitRead(Request("queued", 0, 2, 7)));
		CHECK(loader->SubmitRead(Request("other", 0, 3, 8)));
		loader->CancelGeneration(7);
		CHECK(loader->GetStats().cancelledRequests == 2);
		gate->Release();
		loader->Flush();
		CHECK(std::find(gate->reads.begin(), gate->reads.end(), "queued") == gate->reads.end());
		std::vector<AssetLoader::ReadResult> results;
		CHECK(loader->TakeResults(results) == 3);
		size_t cancelled = 0;
		for (const auto& result : results)
			if (result.cancelled)
				++cancelled;
		CHECK(cancelled == 2);
		CHECK(loader->PendingCount() == 0);
		CHECK(loader->GetStats().pendingBytes == 0);
	}

	void TestShutdownWithActiveRead()
	{
		auto gate = std::make_shared<ReadGate>();
		auto loader = MakeLoader(gate);
		loader->Initialize();
		CHECK(loader->SubmitRead(Request("active")));
		CHECK(gate->WaitForReads(1));
		auto shutdown = std::async(std::launch::async, [&] { loader->Shutdown(); });
		std::this_thread::sleep_for(20ms);
		CHECK(shutdown.wait_for(0s) == std::future_status::timeout);
		gate->Release();
		CHECK(shutdown.wait_for(2s) == std::future_status::ready);
		CHECK(!loader->IsUp());
		CHECK(loader->PendingCount() == 0);
	}
	void TestInlinePumpAndFlush()
	{
		auto gate = std::make_shared<ReadGate>();
		gate->hold = false;
		auto loader = MakeLoader(gate);
		AssetLoader::Limits limits;
		loader->Initialize(limits, AssetLoader::Mode::Inline);
		CHECK(loader->IsUp());
		CHECK(loader->GetMode() == AssetLoader::Mode::Inline);
		CHECK(loader->SubmitRead(Request("low", 1)));
		CHECK(loader->SubmitRead(Request("high", 10)));
		CHECK(loader->SubmitRead(Request("medium", 5)));
		CHECK(gate->reads.empty());

		loader->Pump(2, 8);
		CHECK(gate->reads.size() == 1);
		CHECK(gate->reads[0] == "high");
		std::vector<AssetLoader::ReadResult> results;
		CHECK(loader->TakeResults(results) == 1);
		CHECK(results[0].request.path == "high");
		CHECK(loader->PendingCount() == 2);

		loader->Flush();
		CHECK(gate->reads.size() == 3);
		CHECK(loader->TakeResults(results) == 2);
		CHECK(loader->PendingCount() == 0);

		auto ranged = Request("range");
		ranged.offset = 3;
		ranged.size = 4;
		ranged.estimatedBytes = 4;
		CHECK(loader->SubmitRead(std::move(ranged)));
		loader->Flush();
		CHECK(loader->TakeResults(results) == 1);
		CHECK(results.back().bytes.size() == 4);
		loader->Shutdown();
		CHECK(!loader->IsUp());
	}
}

int main()
{
	static_assert(!std::is_copy_constructible_v<AssetLoader::ReadRequest>);
	static_assert(std::is_move_constructible_v<AssetLoader::ReadRequest>);
	static_assert(!std::is_copy_constructible_v<AssetLoader::ReadResult>);
	TestPriorityAndCoalescing();
	TestActiveFlushAndCompletedPump();
	TestQueueLimits();
	TestCancellation();
	TestShutdownWithActiveRead();
	TestInlinePumpAndFlush();
	if (failures != 0)
	{
		std::cerr << failures << " asset loader checks failed" << std::endl;
		return 1;
	}
	std::cout << "Asset loader tests passed" << std::endl;
	return 0;
}
