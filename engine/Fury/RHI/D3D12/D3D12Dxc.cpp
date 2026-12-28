#include "Fury/RHI/D3D12/D3D12Dxc.h"
#include "Fury/Macros.h"

#if defined(FURY_WITH_DXC) && FURY_WITH_DXC && defined(PLATFORM_WINDOWS) && PLATFORM_WINDOWS

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>
#include <dxcapi.h>

#include <cstdio>
#include <cstring>

namespace fury
{
	namespace
	{
		using Microsoft::WRL::ComPtr;

#pragma pack(push, 1)
		struct DxilPartHeader
		{
			uint32_t fourCc;
			uint32_t size;
		};

		struct DxilContainerHeader
		{
			uint32_t fourCc;
			uint8_t hash[16];
			uint16_t major;
			uint16_t minor;
			uint32_t size;
			uint32_t partCount;
		};
#pragma pack(pop)

		static_assert(sizeof(DxilContainerHeader) == 32, "DXIL container header size");

		struct ModuleGuard
		{
			HMODULE handle = nullptr;
			~ModuleGuard() { if (handle) FreeLibrary(handle); }
		};

		std::string Context(const std::string &shader, const std::string &stage,
			const std::string &permutation, const std::string &profile)
		{
			return "shader=" + shader + " stage=" + stage + " permutation=" + permutation + " profile=" + profile;
		}

		std::string Narrow(const wchar_t *text)
		{
			if (!text || !*text) return "";
			const int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
			if (len <= 1) return "";
			std::string out(static_cast<size_t>(len), '\0');
			WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), len, nullptr, nullptr);
			out.resize(static_cast<size_t>(len - 1));
			return out;
		}

		std::wstring ModuleFileName(HMODULE module)
		{
			std::vector<wchar_t> buffer(512);
			for (;;)
			{
				const DWORD len = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
				if (len == 0) return L"";
				if (len < buffer.size() - 1) return std::wstring(buffer.data(), len);
				buffer.resize(buffer.size() * 2);
			}
		}

		std::wstring DirectoryOf(const std::wstring &path)
		{
			const size_t pos = path.find_last_of(L"\\/");
			return pos == std::wstring::npos ? L"" : path.substr(0, pos);
		}

		std::string OneLine(std::string text)
		{
			for (char &c : text)
				if (c == '\r' || c == '\n' || c == '\t') c = ' ';
			return text;
		}

		struct DxcApis
		{
			ModuleGuard dxil;
			ComPtr<IDxcCompiler3> compiler;
			ComPtr<IDxcUtils> utils;
			ComPtr<IDxcValidator> validator;
		};

		bool CreateApis(DxcApis &apis, std::string &error)
		{
			const std::wstring exeDir = DirectoryOf(ModuleFileName(nullptr));
			HMODULE compilerModule = GetModuleHandleW(L"dxcompiler.dll");
			if (!compilerModule || _wcsicmp(DirectoryOf(ModuleFileName(compilerModule)).c_str(), exeDir.c_str()) != 0)
			{
				error = "dxcompiler.dll is not loaded from the executable directory";
				return false;
			}
			apis.dxil.handle = LoadLibraryExW((exeDir + L"\\dxil.dll").c_str(), nullptr,
				LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			if (!apis.dxil.handle)
			{
				error = "cannot load dxil.dll from the executable directory";
				return false;
			}
			auto create = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(apis.dxil.handle, "DxcCreateInstance"));
			if (!create)
			{
				error = "dxil.dll has no DxcCreateInstance export";
				return false;
			}
			HRESULT hr = DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3),
				reinterpret_cast<void **>(apis.compiler.GetAddressOf()));
			if (FAILED(hr) || !apis.compiler)
			{
				error = "cannot create IDxcCompiler3";
				return false;
			}
			hr = DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils),
				reinterpret_cast<void **>(apis.utils.GetAddressOf()));
			if (FAILED(hr) || !apis.utils)
			{
				error = "cannot create IDxcUtils";
				return false;
			}
			hr = create(CLSID_DxcValidator, __uuidof(IDxcValidator),
				reinterpret_cast<void **>(apis.validator.GetAddressOf()));
			if (FAILED(hr) || !apis.validator)
			{
				error = "cannot create the external DXIL validator";
				return false;
			}
			ComPtr<IDxcVersionInfo> version;
			hr = apis.validator->QueryInterface(__uuidof(IDxcVersionInfo),
				reinterpret_cast<void **>(version.GetAddressOf()));
			UINT32 flags = DxcVersionInfoFlags_Internal;
			if (SUCCEEDED(hr) && version) version->GetFlags(&flags);
			if (!version || (flags & DxcVersionInfoFlags_Internal) != 0)
			{
				error = "DXIL validator is not the external signing validator";
				return false;
			}
			return true;
		}

		std::string ReadErrors(IDxcOperationResult *result, IDxcUtils *utils)
		{
			if (!result || !utils) return "";
			ComPtr<IDxcBlobEncoding> errors;
			if (FAILED(result->GetErrorBuffer(errors.GetAddressOf())) || !errors) return "";
			ComPtr<IDxcBlobUtf8> utf8;
			if (SUCCEEDED(utils->GetBlobAsUtf8(errors.Get(), utf8.GetAddressOf())) && utf8)
				return std::string(utf8->GetStringPointer(), utf8->GetStringLength());
			return std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize());
		}

		struct ContainerInfo
		{
			bool valid = false;
			bool dxilPart = false;
			bool signedHash = false;
		};

		ContainerInfo InspectContainer(const void *data, size_t size, IDxcUtils *utils)
		{
			ContainerInfo info;
			if (!data || !utils || size < sizeof(DxilContainerHeader) || size > 0x80000000u) return info;
			const auto *bytes = static_cast<const uint8_t *>(data);
			const auto *header = reinterpret_cast<const DxilContainerHeader *>(bytes);
			if (header->fourCc != DXC_FOURCC('D', 'X', 'B', 'C') || header->major != 1 ||
				header->minor != 0 || header->size != size || header->partCount == 0 || header->partCount > 1024)
				return info;
			const size_t tableBytes = sizeof(DxilContainerHeader) + header->partCount * sizeof(uint32_t);
			if (tableBytes > size) return info;
			const auto *offsets = reinterpret_cast<const uint32_t *>(bytes + sizeof(DxilContainerHeader));
			uint32_t dxilPartSize = 0;
			for (uint32_t i = 0; i < header->partCount; ++i)
			{
				const uint32_t offset = offsets[i];
				if (offset < tableBytes || static_cast<size_t>(offset) + sizeof(DxilPartHeader) > size) return info;
				const auto *part = reinterpret_cast<const DxilPartHeader *>(bytes + offset);
				if (static_cast<uint64_t>(offset) + sizeof(DxilPartHeader) + part->size > size) return info;
				if (part->fourCc == DXC_PART_DXIL && part->size > 0)
				{
					info.dxilPart = true;
					dxilPartSize = part->size;
				}
			}
			if (!info.dxilPart) return info;
			DxcBuffer buffer = { bytes, size, DXC_CP_ACP };
			void *partData = nullptr;
			uint32_t partSize = 0;
			if (FAILED(utils->GetDxilContainerPart(&buffer, DXC_PART_DXIL, &partData, &partSize)) ||
				!partData || partSize != dxilPartSize) return info;
			bool zero = true;
			bool bypass = true;
			for (uint8_t value : header->hash)
			{
				zero = zero && value == 0;
				bypass = bypass && value == 2;
			}
			info.signedHash = !zero && !bypass;
			info.valid = true;
			return info;
		}

		bool ValidateBlob(IDxcBlob *blob, DxcApis &apis, bool editInPlace, std::string &error)
		{
			if (!blob)
			{
				error = "missing DXIL blob";
				return false;
			}
			ComPtr<IDxcOperationResult> result;
			const UINT32 flags = editInPlace ? DxcValidatorFlags_InPlaceEdit : DxcValidatorFlags_Default;
			HRESULT hr = apis.validator->Validate(blob, flags, result.GetAddressOf());
			HRESULT status = E_FAIL;
			if (result) result->GetStatus(&status);
			if (FAILED(hr) || !result || FAILED(status))
			{
				error = "DXIL validation failed: " + OneLine(ReadErrors(result.Get(), apis.utils.Get()));
				return false;
			}
			return true;
		}
	}

	bool ValidateD3d12Dxil(const std::vector<unsigned char> &dxil, const std::string &shader,
		const std::string &stage, const std::string &permutation, const std::string &profile,
		std::string &error)
	{
		const std::string context = Context(shader, stage, permutation, profile);
		DxcApis apis;
		if (!CreateApis(apis, error))
		{
			error = context + ": " + error;
			return false;
		}
		ContainerInfo info = InspectContainer(dxil.data(), dxil.size(), apis.utils.Get());
		if (!info.valid || !info.dxilPart || !info.signedHash)
		{
			error = context + ": invalid or unsigned DXIL container";
			return false;
		}
		ComPtr<IDxcBlobEncoding> blob;
		HRESULT hr = apis.utils->CreateBlob(dxil.data(), static_cast<UINT32>(dxil.size()), DXC_CP_ACP,
			blob.GetAddressOf());
		if (FAILED(hr) || !blob)
		{
			error = context + ": cannot create DXIL validation blob";
			return false;
		}
		if (!ValidateBlob(blob.Get(), apis, false, error))
		{
			error = context + ": " + error;
			return false;
		}
		return true;
	}

	bool CompileD3d12Hlsl(const D3D12DxcRequest &request, D3D12DxcOutput &out, std::string &error)
	{
		const std::string context = Context(request.shader, request.stage, request.permutation, request.profile);
		if (request.hlsl.empty() || request.entryPoint.empty() || request.profile.empty())
		{
			error = context + ": HLSL, entry point, and profile are required";
			return false;
		}
		DxcApis apis;
		if (!CreateApis(apis, error))
		{
			error = context + ": " + error;
			return false;
		}
		DxcBuffer source = { request.hlsl.data(), request.hlsl.size(), DXC_CP_UTF8 };
		const std::wstring profile(request.profile.begin(), request.profile.end());
		const std::wstring entry(request.entryPoint.begin(), request.entryPoint.end());
		LPCWSTR args[] = { L"-T", profile.c_str(), L"-E", entry.c_str() };
		ComPtr<IDxcResult> result;
		HRESULT hr = apis.compiler->Compile(&source, args, 4, nullptr, __uuidof(IDxcResult),
			reinterpret_cast<void **>(result.GetAddressOf()));
		HRESULT status = E_FAIL;
		if (result) result->GetStatus(&status);
		if (FAILED(hr) || !result || FAILED(status))
		{
			error = context + ": DXC compile failed: " + OneLine(ReadErrors(result.Get(), apis.utils.Get()));
			return false;
		}
		ComPtr<IDxcBlob> object;
		if (!result->HasOutput(DXC_OUT_OBJECT) || FAILED(result->GetOutput(DXC_OUT_OBJECT,
			__uuidof(IDxcBlob), reinterpret_cast<void **>(object.GetAddressOf()), nullptr)) || !object)
		{
			error = context + ": DXC produced no object";
			return false;
		}
		ContainerInfo pre = InspectContainer(object->GetBufferPointer(), object->GetBufferSize(), apis.utils.Get());
		if (!pre.valid || !pre.dxilPart)
		{
			error = context + ": invalid DXIL container from DXC";
			return false;
		}
		std::vector<unsigned char> toSign(static_cast<const uint8_t *>(object->GetBufferPointer()),
			static_cast<const uint8_t *>(object->GetBufferPointer()) + object->GetBufferSize());
		std::memset(reinterpret_cast<DxilContainerHeader *>(toSign.data())->hash, 0, 16);
		ComPtr<IDxcBlobEncoding> signBlob;
		hr = apis.utils->CreateBlob(toSign.data(), static_cast<UINT32>(toSign.size()), DXC_CP_ACP,
			signBlob.GetAddressOf());
		if (FAILED(hr) || !signBlob)
		{
			error = context + ": cannot create DXIL signing blob";
			return false;
		}
		ComPtr<IDxcOperationResult> validation;
		hr = apis.validator->Validate(signBlob.Get(), DxcValidatorFlags_InPlaceEdit, validation.GetAddressOf());
		HRESULT validationStatus = E_FAIL;
		if (validation) validation->GetStatus(&validationStatus);
		if (FAILED(hr) || !validation || FAILED(validationStatus))
		{
			error = context + ": DXIL validation/signing failed: " + OneLine(ReadErrors(validation.Get(), apis.utils.Get()));
			return false;
		}
		ComPtr<IDxcBlob> signedBlob;
		validation->GetResult(signedBlob.GetAddressOf());
		if (!signedBlob)
		{
			error = context + ": external validator produced no signed object";
			return false;
		}
		ContainerInfo post = InspectContainer(signedBlob->GetBufferPointer(), signedBlob->GetBufferSize(), apis.utils.Get());
		if (!post.valid || !post.dxilPart || !post.signedHash)
		{
			error = context + ": external validator did not sign the DXIL container";
			return false;
		}
		if (!ValidateBlob(signedBlob.Get(), apis, false, error))
		{
			error = context + ": " + error;
			return false;
		}
		out.dxil.assign(static_cast<const uint8_t *>(signedBlob->GetBufferPointer()),
			static_cast<const uint8_t *>(signedBlob->GetBufferPointer()) + signedBlob->GetBufferSize());
		return true;
	}
}

#else

namespace fury
{
	bool ValidateD3d12Dxil(const std::vector<unsigned char> &, const std::string &shader,
		const std::string &stage, const std::string &permutation, const std::string &profile,
		std::string &error)
	{
		error = "shader=" + shader + " stage=" + stage + " permutation=" + permutation + " profile=" + profile
			+ ": built without DXC";
		return false;
	}

	bool CompileD3d12Hlsl(const D3D12DxcRequest &request, D3D12DxcOutput &, std::string &error)
	{
		error = "shader=" + request.shader + " stage=" + request.stage + " permutation=" + request.permutation
			+ " profile=" + request.profile + ": built without DXC";
		return false;
	}
}

#endif
