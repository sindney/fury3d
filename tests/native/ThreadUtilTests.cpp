#include "Fury/ThreadUtil.h"

#include <functional>
#include <iostream>
#include <memory>
#include <thread>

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
}

int main()
{
	fury::ThreadUtil pool(0);
	pool.SetMainThread();
	CHECK(pool.GetWorkerCount() == 0);

	bool voidRan = false;
	bool voidCallback = false;
	const std::thread::id mainThread = std::this_thread::get_id();
	std::thread::id taskThread;
	pool.Enqueue(std::function<void(int&)>([&](int& progress)
	{
		progress = 50;
		voidRan = true;
		taskThread = std::this_thread::get_id();
	}), [&]() { voidCallback = true; });
	CHECK(voidRan);
	CHECK(taskThread == mainThread);
	CHECK(!voidCallback);
	pool.Update();
	CHECK(voidCallback);

	bool valueCallback = false;
	pool.Enqueue<int>(std::function<std::shared_ptr<int>(int&)>([](int&)
	{
		return std::make_shared<int>(42);
	}), [&](std::shared_ptr<int> value)
	{
		valueCallback = value && *value == 42;
	});
	CHECK(!valueCallback);
	pool.Update();
	CHECK(valueCallback);

	if (failures != 0) return 1;
	std::cout << "ThreadUtil tests passed" << std::endl;
	return 0;
}
