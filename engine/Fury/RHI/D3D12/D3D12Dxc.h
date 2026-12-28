#ifndef _FURY_RHI_D3D12_DXC_H_
#define _FURY_RHI_D3D12_DXC_H_

#include <cstdint>
#include <string>
#include <vector>

namespace fury
{
	struct D3D12DxcRequest
	{
		std::string shader;
		std::string stage;
		std::string permutation;
		std::string entryPoint;
		std::string profile;
		std::string hlsl;
	};

	struct D3D12DxcOutput
	{
		std::vector<unsigned char> dxil;
	};

	bool CompileD3d12Hlsl(const D3D12DxcRequest &request, D3D12DxcOutput &out, std::string &error);

	bool ValidateD3d12Dxil(const std::vector<unsigned char> &dxil, const std::string &shader,
		const std::string &stage, const std::string &permutation, const std::string &profile,
		std::string &error);
}

#endif
