#ifndef _FURY_RHI_D3D12_INDIRECT_CONVERSION_H_
#define _FURY_RHI_D3D12_INDIRECT_CONVERSION_H_

#include <cstdint>
#include <string>
#include <vector>

namespace fury
{
	inline constexpr std::uint32_t D3D12IndirectConversionVersion = 1;
	extern const char *const D3D12IndirectConversionSource;

	std::string D3D12IndirectConversionCacheKey();
	bool LoadD3d12IndirectConversion(std::vector<unsigned char> &dxil, const std::string &ddcRoot,
		bool *cacheHit, std::string &error);
}

#endif // _FURY_RHI_D3D12_INDIRECT_CONVERSION_H_
