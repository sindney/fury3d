#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>
#include <dxcapi.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace
{
	using Microsoft::WRL::ComPtr;

#pragma pack(push, 1)
	struct DxilPartHeader
	{
		uint32_t PartFourCC;
		uint32_t PartSize;
	};

	struct DxilContainerHeader
	{
		uint32_t HeaderFourCC;
		uint8_t HashDigest[16];
		uint16_t VersionMajor;
		uint16_t VersionMinor;
		uint32_t ContainerSizeInBytes;
		uint32_t PartCount;
	};
#pragma pack(pop)

	static_assert(sizeof(DxilPartHeader) == 8, "DXIL part header layout");
	static_assert(sizeof(DxilContainerHeader) == 32, "DXIL container header layout");
	static_assert(offsetof(DxilContainerHeader, VersionMajor) == 20, "DXIL hash offset");

	struct ModuleGuard
	{
		HMODULE Handle = nullptr;
		~ModuleGuard() { if (Handle) FreeLibrary(Handle); }
	};

	std::string Sanitize(std::string text, size_t maxLen = 512)
	{
		for (char& c : text)
			if (c == '=' || c == '\r' || c == '\n' || c == '\t')
				c = ' ';
		if (text.size() > maxLen)
			text.resize(maxLen);
		return text;
	}

	std::string Narrow(const wchar_t* text)
	{
		if (!text || !*text)
			return "";
		int len = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
		if (len <= 1)
			return "";
		std::string out(static_cast<size_t>(len), '\0');
		WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), len, nullptr, nullptr);
		out.resize(static_cast<size_t>(len - 1));
		return Sanitize(out);
	}

	const char* BoolName(bool v) { return v ? "true" : "false"; }

	void PrintHr(const char* key, HRESULT hr)
	{
		printf("%s=0x%08X\n", key, static_cast<unsigned int>(hr));
	}

	std::wstring ModuleFileName(HMODULE module)
	{
		std::vector<wchar_t> buf(512);
		for (;;)
		{
			DWORD len = GetModuleFileNameW(module, buf.data(), static_cast<DWORD>(buf.size()));
			if (len == 0)
				return L"";
			if (len < buf.size() - 1)
				return std::wstring(buf.data(), len);
			buf.resize(buf.size() * 2);
		}
	}

	std::wstring DirectoryOf(const std::wstring& path)
	{
		size_t pos = path.find_last_of(L"\\/");
		return pos == std::wstring::npos ? L"" : path.substr(0, pos);
	}

	template <typename T>
	HRESULT CreateDxc(DxcCreateInstanceProc fn, REFCLSID clsid, ComPtr<T>& out)
	{
		out.Reset();
		return fn(clsid, __uuidof(T), reinterpret_cast<void**>(out.GetAddressOf()));
	}

	std::string ReadErrors(IDxcOperationResult* result, IDxcUtils* utils)
	{
		ComPtr<IDxcBlobEncoding> errors;
		HRESULT hr = result->GetErrorBuffer(errors.GetAddressOf());
		if (FAILED(hr) || !errors)
			return "";
		ComPtr<IDxcBlobUtf8> utf8;
		if (SUCCEEDED(utils->GetBlobAsUtf8(errors.Get(), utf8.GetAddressOf())) && utf8)
			return Sanitize(std::string(utf8->GetStringPointer(), utf8->GetStringLength()));
		return Sanitize(std::string(
			static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize()));
	}

	struct ContainerInfo
	{
		bool Valid = false;
		bool DxilPartPresent = false;
		bool DxilPartApiOk = false;
		uint32_t DxilPartSize = 0;
		uint32_t PartCount = 0;
		const char* HashState = "unreadable";
		bool Signed = false;
		std::string HashHex;
	};

	ContainerInfo InspectContainer(IDxcBlob* blob, IDxcUtils* utils)
	{
		ContainerInfo info;
		if (!blob || !utils)
			return info;
		size_t size = blob->GetBufferSize();
		const uint8_t* bytes = static_cast<const uint8_t*>(blob->GetBufferPointer());
		if (!bytes || size < sizeof(DxilContainerHeader) || size > 0x80000000u)
			return info;

		const DxilContainerHeader* hdr = reinterpret_cast<const DxilContainerHeader*>(bytes);
		if (hdr->HeaderFourCC != DXC_FOURCC('D', 'X', 'B', 'C') ||
			hdr->VersionMajor != 1 || hdr->VersionMinor != 0 ||
			hdr->ContainerSizeInBytes != size || hdr->PartCount == 0 || hdr->PartCount > 1024)
			return info;

		size_t tableBytes = sizeof(DxilContainerHeader) + sizeof(uint32_t) * hdr->PartCount;
		if (tableBytes > size)
			return info;
		const uint32_t* offsets = reinterpret_cast<const uint32_t*>(bytes + sizeof(DxilContainerHeader));
		uint32_t dxilPartSize = 0;
		for (uint32_t i = 0; i < hdr->PartCount; ++i)
		{
			uint32_t off = offsets[i];
			if (off < tableBytes || static_cast<size_t>(off) + sizeof(DxilPartHeader) > size)
				return info;
			const DxilPartHeader* part = reinterpret_cast<const DxilPartHeader*>(bytes + off);
			if (static_cast<uint64_t>(off) + sizeof(DxilPartHeader) + part->PartSize > size)
				return info;
			if (part->PartFourCC == DXC_PART_DXIL && part->PartSize > 0)
			{
				info.DxilPartPresent = true;
				dxilPartSize = part->PartSize;
			}
		}
		if (!info.DxilPartPresent)
			return info;

		DxcBuffer partBuffer = { bytes, size, DXC_CP_ACP };
		void* partData = nullptr;
		uint32_t partSize = 0;
		info.DxilPartApiOk = SUCCEEDED(utils->GetDxilContainerPart(
			&partBuffer, DXC_PART_DXIL, &partData, &partSize)) && partData != nullptr && partSize == dxilPartSize;

		bool allZero = true;
		bool allBypass = true;
		for (int i = 0; i < 16; ++i)
		{
			if (hdr->HashDigest[i] != 0x00) allZero = false;
			if (hdr->HashDigest[i] != 0x02) allBypass = false;
			char hexByte[3];
			snprintf(hexByte, sizeof(hexByte), "%02x", hdr->HashDigest[i]);
			info.HashHex += hexByte;
		}
		info.HashState = allZero ? "zero" : (allBypass ? "preview_bypass" : "retail_hash");
		info.Signed = !allZero && !allBypass;
		info.PartCount = hdr->PartCount;
		info.DxilPartSize = dxilPartSize;
		info.Valid = true;
		return info;
	}

	struct CompileResult
	{
		HRESULT CallHr = E_FAIL;
		HRESULT Status = E_FAIL;
		ComPtr<IDxcResult> Result;
		ComPtr<IDxcBlob> Object;
	};

	CompileResult CompileHlsl(IDxcCompiler3* compiler, const std::string& source,
		const std::vector<LPCWSTR>& args)
	{
		CompileResult out;
		DxcBuffer buf = { source.data(), source.size(), DXC_CP_UTF8 };
		std::vector<LPCWSTR> mutableArgs = args;
		out.CallHr = compiler->Compile(&buf, mutableArgs.data(), static_cast<UINT32>(mutableArgs.size()),
			nullptr, __uuidof(IDxcResult), reinterpret_cast<void**>(out.Result.GetAddressOf()));
		if (FAILED(out.CallHr) || !out.Result)
			return out;
		out.Result->GetStatus(&out.Status);
		if (out.Result->HasOutput(DXC_OUT_OBJECT))
			out.Result->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob),
				reinterpret_cast<void**>(out.Object.GetAddressOf()), nullptr);
		return out;
	}

	bool CheckCompilerVersion(IDxcCompiler3* compiler)
	{
		ComPtr<IDxcVersionInfo> versionInfo;
		HRESULT hr = compiler->QueryInterface(__uuidof(IDxcVersionInfo),
			reinterpret_cast<void**>(versionInfo.GetAddressOf()));
		UINT32 major = 0, minor = 0, flags = 0;
		if (SUCCEEDED(hr) && versionInfo)
		{
			versionInfo->GetVersion(&major, &minor);
			versionInfo->GetFlags(&flags);
		}
		printf("compiler_version=%u.%u\n", major, minor);
		printf("compiler_flags=0x%X\n", flags);

		ComPtr<IDxcVersionInfo3> versionInfo3;
		if (SUCCEEDED(compiler->QueryInterface(__uuidof(IDxcVersionInfo3),
			reinterpret_cast<void**>(versionInfo3.GetAddressOf()))) && versionInfo3)
		{
			char* custom = nullptr;
			if (SUCCEEDED(versionInfo3->GetCustomVersionString(&custom)) && custom)
			{
				printf("compiler_version_string=%s\n", Sanitize(custom).c_str());
				CoTaskMemFree(custom);
			}
		}
		return SUCCEEDED(hr) && versionInfo != nullptr && major > 0;
	}

	int RunProbe(HMODULE hDxil)
	{
		const std::string profile = "cs_6_0";
		const std::string entry = "main";
		printf("profile=%s\n", profile.c_str());
		printf("entry_point=%s\n", entry.c_str());

		std::wstring exeDir = DirectoryOf(ModuleFileName(nullptr));
		wchar_t compilerModulePath[MAX_PATH] = {};
		HMODULE hCompilerModule = GetModuleHandleW(L"dxcompiler.dll");
		DWORD compilerPathLen = hCompilerModule ?
			GetModuleFileNameW(hCompilerModule, compilerModulePath, MAX_PATH) : 0;
		bool dxcompilerBesideExe = compilerPathLen > 0 && compilerPathLen < MAX_PATH &&
			_wcsicmp(DirectoryOf(compilerModulePath).c_str(), exeDir.c_str()) == 0;

		bool dxilBesideExe = _wcsicmp(DirectoryOf(ModuleFileName(hDxil)).c_str(), exeDir.c_str()) == 0;
		printf("dxcompiler_beside_exe=%s\n", BoolName(dxcompilerBesideExe));
		printf("dxil_beside_exe=%s\n", BoolName(dxilBesideExe));
		printf("dxil_module_path=%s\n", Narrow(ModuleFileName(hDxil).c_str()).c_str());

		DxcCreateInstanceProc dxilCreate = reinterpret_cast<DxcCreateInstanceProc>(
			GetProcAddress(hDxil, "DxcCreateInstance"));
		bool ok = hCompilerModule != nullptr && dxcompilerBesideExe && dxilBesideExe && dxilCreate != nullptr;
		if (!dxilCreate)
			printf("dxil_getproc_hr=0x%08X\n", static_cast<unsigned int>(GetLastError()));

		ComPtr<IDxcCompiler3> compiler;
		HRESULT hr = DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3),
			reinterpret_cast<void**>(compiler.GetAddressOf()));
		PrintHr("compiler_create_hr", hr);
		ok = ok && SUCCEEDED(hr) && compiler != nullptr;

		ComPtr<IDxcUtils> utils;
		hr = DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils),
			reinterpret_cast<void**>(utils.GetAddressOf()));
		PrintHr("utils_create_hr", hr);
		ok = ok && SUCCEEDED(hr) && utils != nullptr;

		ComPtr<IDxcValidator> validator;
		hr = dxilCreate ? dxilCreate(CLSID_DxcValidator, __uuidof(IDxcValidator),
			reinterpret_cast<void**>(validator.GetAddressOf())) : E_NOINTERFACE;
		PrintHr("validator_create_hr", hr);
		ok = ok && SUCCEEDED(hr) && validator != nullptr;

		UINT32 validatorVersionMajor = 0, validatorVersionMinor = 0, validatorFlags = 0xFFFFFFFF;
		ComPtr<IDxcVersionInfo> validatorVersionInfo;
		if (validator)
		{
			HRESULT vhr = validator->QueryInterface(__uuidof(IDxcVersionInfo),
				reinterpret_cast<void**>(validatorVersionInfo.GetAddressOf()));
			if (SUCCEEDED(vhr) && validatorVersionInfo)
			{
				validatorVersionInfo->GetVersion(&validatorVersionMajor, &validatorVersionMinor);
				validatorVersionInfo->GetFlags(&validatorFlags);
			}
		}
		printf("validator_version=%u.%u\n", validatorVersionMajor, validatorVersionMinor);
		printf("validator_flags=0x%X\n", validatorFlags);
		bool externalSigningValidator = validatorVersionInfo != nullptr &&
			(validatorFlags & DxcVersionInfoFlags_Internal) == 0;
		printf("validator_external_signing=%s\n", BoolName(externalSigningValidator));
		ok = ok && externalSigningValidator;

		if (compiler)
			ok = CheckCompilerVersion(compiler.Get()) && ok;

		const std::string goodSource =
			"RWStructuredBuffer<uint> gOutput : register(u0);\n"
			"[numthreads(64, 1, 1)]\n"
			"void main(uint3 dispatchThreadId : SV_DispatchThreadID)\n"
			"{\n"
			"    gOutput[dispatchThreadId.x] = dispatchThreadId.x * 2u;\n"
			"}\n";

		CompileResult positive;
		bool positiveOk = false;
		if (compiler && utils && validator)
		{
			positive = CompileHlsl(compiler.Get(), goodSource, { L"-T", L"cs_6_0", L"-E", L"main" });
			PrintHr("positive_compile_hr", positive.CallHr);
			PrintHr("positive_status", positive.Status);
			size_t objectSize = positive.Object ? positive.Object->GetBufferSize() : 0;
			printf("object_size=%llu\n", static_cast<unsigned long long>(objectSize));
			bool dxilPartApiOk = false;
			if (positive.Object)
			{
				ContainerInfo pre = InspectContainer(positive.Object.Get(), utils.Get());
				printf("compile_container_valid=%s\n", BoolName(pre.Valid));
				printf("compile_hash_state=%s\n", pre.HashState);
				dxilPartApiOk = pre.DxilPartApiOk;
			}
			printf("dxil_part_api_ok=%s\n", BoolName(dxilPartApiOk));

			if (SUCCEEDED(positive.CallHr) && SUCCEEDED(positive.Status) && positive.Object)
			{
				size_t copySize = positive.Object->GetBufferSize();
				std::vector<uint8_t> toSign(static_cast<const uint8_t*>(positive.Object->GetBufferPointer()),
					static_cast<const uint8_t*>(positive.Object->GetBufferPointer()) + copySize);
				DxilContainerHeader* hdr = reinterpret_cast<DxilContainerHeader*>(toSign.data());
				memset(hdr->HashDigest, 0, sizeof(hdr->HashDigest));

				ComPtr<IDxcBlobEncoding> toSignBlob;
				hr = utils->CreateBlob(toSign.data(), static_cast<UINT32>(toSign.size()),
					DXC_CP_ACP, toSignBlob.GetAddressOf());
				PrintHr("presign_blob_hr", hr);

				ComPtr<IDxcOperationResult> valResult;
				HRESULT valCallHr = FAILED(hr) ? hr :
					validator->Validate(toSignBlob.Get(), DxcValidatorFlags_InPlaceEdit, valResult.GetAddressOf());
				PrintHr("validation_invoke_hr", valCallHr);
				HRESULT valStatus = E_FAIL;
				if (valResult)
					valResult->GetStatus(&valStatus);
				PrintHr("validation_status", valStatus);
				std::string valDiag = valResult ? ReadErrors(valResult.Get(), utils.Get()) : "";
				printf("validation_diagnostics=%s\n", valDiag.c_str());

				ComPtr<IDxcBlob> signedBlob;
				if (valResult)
					valResult->GetResult(signedBlob.GetAddressOf());
				size_t signedSize = signedBlob ? signedBlob->GetBufferSize() : 0;
				printf("signed_object_size=%llu\n", static_cast<unsigned long long>(signedSize));

				ContainerInfo post = InspectContainer(signedBlob.Get(), utils.Get());
				printf("signed_container_valid=%s\n", BoolName(post.Valid));
				printf("signature_present=%s\n", BoolName(post.Signed));
				printf("signature_status=%s\n", post.Signed ? "signed" : post.HashState);
				printf("signature_hash=%s\n", post.HashHex.c_str());
				printf("dxil_part_size=%u\n", post.DxilPartSize);

				positiveOk = SUCCEEDED(valCallHr) && SUCCEEDED(valStatus) &&
					signedBlob != nullptr && post.Valid && post.DxilPartApiOk && post.Signed;
			}
		}
		printf("positive_ok=%s\n", BoolName(positiveOk));
		ok = ok && positiveOk;

		// Compiling with -Vd leaves the container hash zero; signature detection must reject it.
		CompileResult unsignedControl;
		bool unsignedControlOk = false;
		if (compiler && utils)
		{
			unsignedControl = CompileHlsl(compiler.Get(), goodSource,
				{ L"-T", L"cs_6_0", L"-E", L"main", DXC_ARG_SKIP_VALIDATION });
			PrintHr("unsigned_control_compile_hr", unsignedControl.CallHr);
			PrintHr("unsigned_control_status", unsignedControl.Status);
			bool rejected = false;
			if (SUCCEEDED(unsignedControl.CallHr) && SUCCEEDED(unsignedControl.Status) && unsignedControl.Object)
			{
				ContainerInfo info = InspectContainer(unsignedControl.Object.Get(), utils.Get());
				rejected = info.Valid && !info.Signed;
				printf("unsigned_control_hash_state=%s\n", info.HashState);
			}
			printf("unsigned_control_rejected=%s\n", BoolName(rejected));
			unsignedControlOk = rejected;
		}
		ok = ok && unsignedControlOk;

		const std::string badSource =
			"RWStructuredBuffer<uint> gOutput : register(u0);\n"
			"[numthreads(1, 1, 1)]\n"
			"void main()\n"
			"{\n"
			"    gOutput[0] = undeclared_symbol_for_negative_test;\n"
			"}\n";
		CompileResult negative;
		bool negativeOk = false;
		if (compiler)
		{
			negative = CompileHlsl(compiler.Get(), badSource, { L"-T", L"cs_6_0", L"-E", L"main" });
			PrintHr("negative_compile_hr", negative.CallHr);
			PrintHr("negative_status", negative.Status);
			bool hasErrors = negative.Result && negative.Result->HasOutput(DXC_OUT_ERRORS) != FALSE;
			std::string diag = negative.Result ? ReadErrors(negative.Result.Get(), utils.Get()) : "";
			size_t negObjectSize = negative.Object ? negative.Object->GetBufferSize() : 0;
			printf("negative_object_size=%llu\n", static_cast<unsigned long long>(negObjectSize));
			printf("negative_diagnostics_present=%s\n", BoolName(!diag.empty()));
			printf("negative_diagnostics=%s\n", diag.c_str());
			negativeOk = SUCCEEDED(negative.CallHr) && FAILED(negative.Status) &&
				hasErrors && !diag.empty() && negObjectSize == 0;
		}
		printf("negative_ok=%s\n", BoolName(negativeOk));
		ok = ok && negativeOk;

		bool gpuModulesLoaded = GetModuleHandleW(L"d3d12.dll") != nullptr ||
			GetModuleHandleW(L"dxgi.dll") != nullptr;
		printf("gpu_modules_loaded=%s\n", BoolName(gpuModulesLoaded));
		printf("gpu_device_created=false\n");
		ok = ok && !gpuModulesLoaded;

		return ok ? 0 : 1;
	}
}

int main()
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	bool ok = false;
	{
		ModuleGuard dxil;
		std::wstring exeDir = DirectoryOf(ModuleFileName(nullptr));
		std::wstring dxilPath = exeDir + L"\\dxil.dll";
		dxil.Handle = LoadLibraryExW(dxilPath.c_str(), nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
		if (!dxil.Handle)
			dxil.Handle = LoadLibraryW(dxilPath.c_str());
		PrintHr("dxil_load_hr", dxil.Handle ? S_OK : HRESULT_FROM_WIN32(GetLastError()));
		if (dxil.Handle)
			ok = RunProbe(dxil.Handle) == 0;
	}
	printf("result=%s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}
