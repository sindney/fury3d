#ifndef _FURY_D3D12_UNIFORM_STATE_H_
#define _FURY_D3D12_UNIFORM_STATE_H_

#include "Fury/RHI/RHIBackend.h"

#if FURY_RHI_D3D12

#include "Fury/RHI/D3D12/D3D12ShaderModules.h"
#include "Fury/RHI/D3D12/D3D12UploadArena.h"

namespace fury
{
	struct D3D12GlobalUpload
	{
		uint32_t ResourceIndex = 0;
		int32_t RootParameterIndex = -1;
		D3D12_GPU_VIRTUAL_ADDRESS Gpu = 0;
	};

	class FURY_API D3D12UniformState final
	{
	public:
		void Reset(const D3D12ShaderModuleRef &module);
		void Write(RHIUniformHandle handle, const void *data, size_t size);
		void Write(const std::string &name, const void *data, size_t size);
		std::vector<D3D12GlobalUpload> Upload(D3D12UploadArena &arena) const;

	private:
		struct Shadow
		{
			uint32_t ResourceIndex = 0;
			int32_t RootParameterIndex = -1;
			std::vector<unsigned char> Bytes;
		};

		D3D12ShaderModuleRef m_Module;
		std::vector<Shadow> m_Shadows;
	};
}

#endif // FURY_RHI_D3D12

#endif // _FURY_D3D12_UNIFORM_STATE_H_
