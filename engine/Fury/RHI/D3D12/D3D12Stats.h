#ifndef _FURY_D3D12_STATS_H_
#define _FURY_D3D12_STATS_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include <chrono>
#include <cstdlib>
#include <cstdint>
#include <iostream>

namespace fury
{
	namespace D3D12Stats
	{
		inline bool Enabled()
		{
			static const bool enabled = std::getenv("FURY_D3D12_STATS") != nullptr;
			return enabled;
		}

		inline std::chrono::steady_clock::time_point Now()
		{
			return std::chrono::steady_clock::now();
		}

		inline uint64_t Microseconds(std::chrono::steady_clock::time_point start)
		{
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
				std::chrono::steady_clock::now() - start).count());
		}
	}
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_STATS_H_
