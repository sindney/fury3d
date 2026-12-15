#include "Fury/Editor/EditorLog.h"
#include "Fury/Log.h"

#include <atomic>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	void TestNamedFanout()
	{
		fury::LogFormatter formatter = [](std::ostream&, const fury::Record&) {};
		fury::Log<0>::Initialize(fury::LogLevel::DBUG, nullptr, false, formatter, false);
		auto log = fury::Log<0>::Instance();
		std::atomic<int> first{0};
		std::atomic<int> second{0};
		log->AddSink("first", [&](const fury::Record&) { ++first; });
		log->AddSink("second", [&](const fury::Record&) { ++second; });
		FURYI << "fanout";
		CHECK(first == 1);
		CHECK(second == 1);

		log->AddSink("first", [&](const fury::Record&) { first += 10; });
		FURYI << "replace";
		CHECK(first == 11);
		CHECK(second == 2);
		log->RemoveSink("second");
		FURYI << "removed";
		CHECK(second == 2);

		int selfRemoved = 0;
		log->AddSink("self-remove", [&](const fury::Record&) {
			++selfRemoved;
			log->RemoveSink("self-remove");
		});
		FURYI << "remove inside callback";
		FURYI << "not received twice";
		CHECK(selfRemoved == 1);

		std::atomic<int> threaded{0};
		log->AddSink("threaded", [&](const fury::Record&) { ++threaded; });
		std::vector<std::thread> workers;
		for (int thread = 0; thread < 4; ++thread)
			workers.emplace_back([&]() { for (int i = 0; i < 100; ++i) FURYI << "threaded log"; });
		for (auto& worker : workers) worker.join();
		CHECK(threaded == 400);
		log->RemoveSink("threaded");
		log->RemoveSink("first");
		fury::Log<0>::Instance().reset();
	}

	void TestEditorBufferBounds()
	{
		auto& buffer = fury::Editor::GlobalLogBuffer();
		buffer.Clear();
		for (std::size_t i = 0; i < fury::Editor::LogBuffer::Capacity + 5; ++i)
			buffer.Push(fury::Editor::LogLevel::Info, "line " + std::to_string(i));
		auto entries = buffer.Snapshot();
		CHECK(entries.size() == fury::Editor::LogBuffer::Capacity + 1);
		CHECK(entries.front().text.find("5 earlier log lines dropped") != std::string::npos);
		CHECK(entries.back().text == "line " + std::to_string(fury::Editor::LogBuffer::Capacity + 4));
		buffer.Clear();
		CHECK(buffer.Snapshot().empty());
	}
}

int main()
{
	TestNamedFanout();
	TestEditorBufferBounds();
	if (failures != 0)
	{
		std::cerr << failures << " log fan-out checks failed" << std::endl;
		return 1;
	}
	std::cout << "Log fan-out tests passed" << std::endl;
	return 0;
}
