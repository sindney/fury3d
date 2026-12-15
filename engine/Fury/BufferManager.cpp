#include "Fury/BufferManager.h"

namespace fury
{
	void BufferManager::Remove(size_t id)
	{
		auto it = m_Buffers.find(id);
		if (it != m_Buffers.end())
			m_Buffers.erase(it);
	}

	void BufferManager::Release(size_t id)
	{
		auto it = m_Buffers.find(id);
		if (it != m_Buffers.end())
		{
			if (!it->second.expired())
				it->second.lock()->DeleteBuffer();

			m_Buffers.erase(it);
		}
	}

	void BufferManager::RemoveAll()
	{
		m_Buffers.clear();
	}

	void BufferManager::ReleaseAll()
	{
		for (auto pair : m_Buffers)
		{
			if (!pair.second.expired())
				pair.second.lock()->DeleteBuffer();
		}

		m_Buffers.clear();
	}

	void BufferManager::IncreaseMemory(unsigned int byte, bool gpu)
	{
		if (gpu)
			m_GPUMemories.fetch_add(byte, std::memory_order_relaxed);
		else
			m_CPUMemories.fetch_add(byte, std::memory_order_relaxed);
	}

	void BufferManager::DecreaseMemory(unsigned int byte, bool gpu)
	{
		if (gpu)
			m_GPUMemories.fetch_sub(byte, std::memory_order_relaxed);
		else
			m_CPUMemories.fetch_sub(byte, std::memory_order_relaxed);
	}

	unsigned int BufferManager::GetMemoryInMegaByte(bool gpu)
	{
		if (gpu)
			return static_cast<unsigned int>(m_GPUMemories.load(std::memory_order_relaxed) / 1000000);
		else
			return static_cast<unsigned int>(m_CPUMemories.load(std::memory_order_relaxed) / 1000000);
	}

	std::uint64_t BufferManager::GetMemoryInBytes(bool gpu)
	{
		return gpu ? m_GPUMemories.load(std::memory_order_relaxed) : m_CPUMemories.load(std::memory_order_relaxed);
	}
}
