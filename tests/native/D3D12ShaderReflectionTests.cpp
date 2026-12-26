#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"
#include "Fury/Macros.h"

#include <windows.h>
#include <d3d12.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#if (!defined(FURY_D3D12_REFLECTION_HOST) || FURY_D3D12_REFLECTION_HOST) && PLATFORM_WINDOWS
#define FURY_SIDE_CAR_TEST_DXC 1
#else
#define FURY_SIDE_CAR_TEST_DXC 0
#endif

#if FURY_SIDE_CAR_TEST_DXC
#include <objbase.h>
#include <wrl/client.h>
#include <dxcapi.h>
#include <d3d12shader.h>
#endif

namespace
{
	using namespace fury;

	int g_passed = 0;
	int g_failed = 0;

	void Expect(bool cond, const std::string &label, const std::string &detail = "")
	{
		if (cond)
		{
			++g_passed;
			std::printf("[PASS] %s%s%s\n", label.c_str(), detail.empty() ? "" : " :: ", detail.c_str());
		}
		else
		{
			++g_failed;
			std::printf("[FAIL] %s%s%s\n", label.c_str(), detail.empty() ? "" : " :: ", detail.c_str());
		}
	}

	bool Contains(const std::string &hay, const std::string &needle)
	{
		return hay.find(needle) != std::string::npos;
	}

	std::vector<uint8_t> FloatBytes(std::initializer_list<float> vals)
	{
		std::vector<uint8_t> out(vals.size() * 4);
		size_t i = 0;
		for (float v : vals) std::memcpy(out.data() + (i++) * 4, &v, 4);
		return out;
	}

	bool SerializeRootLayoutToD3d12(const D3D12RootLayout &layout, std::string &error)
	{
		size_t rangeTotal = 0;
		for (const auto &p : layout.parameters) rangeTotal += p.ranges.size();
		std::vector<D3D12_DESCRIPTOR_RANGE> ranges;
		ranges.reserve(rangeTotal);
		std::vector<D3D12_ROOT_PARAMETER> params;
		params.reserve(layout.parameters.size());
		for (const auto &p : layout.parameters)
		{
			D3D12_ROOT_PARAMETER rp = {};
			rp.ParameterType = static_cast<D3D12_ROOT_PARAMETER_TYPE>(p.type);
			rp.ShaderVisibility = static_cast<D3D12_SHADER_VISIBILITY>(p.shaderVisibility);
			if (p.type == D3D12_SIDECAR_ROOT_PARAM_TABLE)
			{
				const size_t start = ranges.size();
				for (const auto &r : p.ranges)
				{
					D3D12_DESCRIPTOR_RANGE dr = {};
					dr.RangeType = static_cast<D3D12_DESCRIPTOR_RANGE_TYPE>(r.rangeType);
					dr.NumDescriptors = r.numDescriptors;
					dr.BaseShaderRegister = r.baseShaderRegister;
					dr.RegisterSpace = r.registerSpace;
					dr.OffsetInDescriptorsFromTableStart = r.offsetInDescriptorsFromTableStart;
					ranges.push_back(dr);
				}
				rp.DescriptorTable.NumDescriptorRanges = static_cast<UINT>(p.ranges.size());
				rp.DescriptorTable.pDescriptorRanges = ranges.data() + start;
			}
			else if (p.type == D3D12_SIDECAR_ROOT_PARAM_CONSTANTS)
			{
				rp.Constants.ShaderRegister = p.shaderRegister;
				rp.Constants.RegisterSpace = p.registerSpace;
				rp.Constants.Num32BitValues = p.num32BitValues;
			}
			else
			{
				rp.Descriptor.ShaderRegister = p.shaderRegister;
				rp.Descriptor.RegisterSpace = p.registerSpace;
			}
			params.push_back(rp);
		}
		D3D12_ROOT_SIGNATURE_DESC desc = {};
		desc.NumParameters = static_cast<UINT>(params.size());
		desc.pParameters = params.empty() ? nullptr : params.data();
		desc.NumStaticSamplers = 0;
		desc.pStaticSamplers = nullptr;
		desc.Flags = static_cast<D3D12_ROOT_SIGNATURE_FLAGS>(layout.rootSignatureFlags);

		ID3DBlob *blob = nullptr;
		ID3DBlob *errors = nullptr;
		HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0, &blob, &errors);
		if (FAILED(hr))
		{
			error = "D3D12SerializeRootSignature failed hr=0x" + [&]() {
				char b[16]; std::snprintf(b, sizeof(b), "%08x", static_cast<unsigned int>(hr)); return std::string(b); }() +
				(errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize()) : "");
		}
		if (blob) blob->Release();
		if (errors) errors->Release();
		return SUCCEEDED(hr);
	}

	void CheckCpuShadowSeeding(const D3D12SidecarResource &cbv, const std::string &label)
	{
		std::vector<uint8_t> shadow(cbv.cbvSize, 0xCD);
		std::string err;
		bool ok = SeedD3D12ConstantBufferDefaults(cbv, shadow, err) && shadow.size() == cbv.cbvSize;
		for (const auto &m : cbv.members)
		{
			for (size_t b = 0; ok && b < m.defaultBytes.size(); ++b)
				if (shadow[m.offset + b] != m.defaultBytes[b]) ok = false;
		}
		// Bytes outside any seeded default range must remain at the pre-existing fill value.
		std::vector<uint8_t> expected(cbv.cbvSize, 0xCD);
		for (const auto &m : cbv.members)
			if (!m.defaultBytes.empty())
				std::memcpy(expected.data() + m.offset, m.defaultBytes.data(), m.defaultBytes.size());
		ok = ok && shadow == expected;
		Expect(ok, label, ok ? ("cbvSize=" + std::to_string(cbv.cbvSize)) : err);
	}

	void RunPureNegativeTests(const D3D12ShaderSidecar &valid)
	{
		std::string err;
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				for (auto &r : s.resources)
					if (r.ns == 'b' && !r.members.empty()) { r.members[0].offset = r.cbvSize; mutated = true; break; }
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err) && Contains(err, "exceeds CBV"),
				"negative: CBV member offset out of range rejected", err);
		}
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				for (auto &r : s.resources)
					if (r.ns == 'b' && r.members.size() >= 2)
					{
						r.members[1].offset = r.members[0].offset;
						mutated = true;
						break;
					}
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err) && Contains(err, "overlapping"),
				"negative: overlapping CBV members rejected", err);
		}
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				for (auto &r : s.resources)
					if (r.ns == 'b' && !r.members.empty()) { r.cbvSize = 0; mutated = true; break; }
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err),
				"negative: zero CBV size rejected", err);
		}
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				for (auto &r : s.resources)
					if (r.ns == 'b' && !r.members.empty())
					{
						r.members[0].defaultBytes.resize(r.members[0].size + 4, 1);
						mutated = true;
						break;
					}
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err) && Contains(err, "default"),
				"negative: default bytes larger than member rejected", err);
		}
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				D3D12SidecarResource *first = nullptr;
				for (auto &r : s.resources)
					if (r.ns == 't')
					{
						if (!first) first = &r;
						else { r.bindPoint = first->bindPoint; mutated = true; break; }
					}
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err) && Contains(err, "collision"),
				"negative: same-stage register collision rejected", err);
		}
		{
			D3D12ShaderSidecar bad = valid;
			bool mutated = false;
			for (auto &s : bad.stages)
			{
				for (auto &p : s.samplerPairs)
					if (!p.samplerless) { p.samplerRegister += 500; mutated = true; break; }
				if (mutated) break;
			}
			Expect(mutated && !ValidateD3D12Sidecar(bad, err) && Contains(err, "unreflected sampler"),
				"negative: sampler pair naming inactive sampler rejected", err);
		}
		{
			D3D12SidecarLimits tight = D3D12SidecarLimits();
			tight.maxRootDwords = 1;
			D3D12RootLayout layout;
			std::string lerr;
			Expect(!BuildD3D12RootLayout(valid, layout, lerr, tight) && Contains(lerr, "root DWORD overflow"),
				"negative: custom root DWORD budget enforced on BuildD3D12RootLayout", lerr);
		}

		const std::vector<unsigned char> json = SerializeD3D12Sidecar(valid);
		{
			D3D12ShaderSidecar round;
			std::string rerr;
			bool ok = DeserializeD3D12Sidecar(json, round, rerr);
			D3D12RootLayout layout;
			std::string lerr;
			ok = ok && ValidateD3D12Sidecar(round, rerr) && BuildD3D12RootLayout(round, layout, lerr);
			ok = ok && SerializeRootLayoutToD3d12(layout, lerr);
			Expect(ok, "runtime: round-trip sidecar validates and serializes native root signature", rerr + lerr);
		}
		{
			D3D12ShaderSidecar out;
			std::vector<unsigned char> bad(json.size() / 2, ' ');
			for (size_t i = 0; i < bad.size(); ++i) bad[i] = json[i];
			Expect(!DeserializeD3D12Sidecar(bad, out, err), "negative: truncated sidecar JSON rejected", err);
		}
		{
			const std::string s(json.begin(), json.end());
			const std::string from = "\"version\":1";
			const std::string to = "\"version\":99";
			const size_t pos = s.find(from);
			std::string tampered = s;
			if (pos != std::string::npos) tampered.replace(pos, from.size(), to);
			D3D12ShaderSidecar out;
			std::vector<unsigned char> b(tampered.begin(), tampered.end());
			Expect(pos != std::string::npos && !DeserializeD3D12Sidecar(b, out, err) && Contains(err, "version"),
				"negative: unsupported schema version in JSON rejected", err);
		}
		{
			const std::string s(json.begin(), json.end());
			const std::string tag = "\"cbvSize\":";
			const size_t pos = s.find(tag);
			std::string tampered = s;
			size_t replacedAt = std::string::npos;
			if (pos != std::string::npos)
			{
				size_t end = pos + tag.size();
				while (end < s.size() && std::isdigit(static_cast<unsigned char>(s[end]))) ++end;
				tampered.replace(pos + tag.size(), end - (pos + tag.size()), "4");
				replacedAt = pos;
			}
			D3D12ShaderSidecar out;
			std::vector<unsigned char> b(tampered.begin(), tampered.end());
			Expect(replacedAt != std::string::npos && !DeserializeD3D12Sidecar(b, out, err) &&
				(Contains(err, "CBV") || Contains(err, "member")),
				"negative: JSON CBV size tamper fails member range validation", err);
		}
	}

#if FURY_SIDE_CAR_TEST_DXC
	using Microsoft::WRL::ComPtr;

	#pragma pack(push, 1)
	struct PartHeader
	{
		uint32_t FourCC;
		uint32_t Size;
	};
	struct ContainerHeader
	{
		uint32_t FourCC;
		uint8_t Hash[16];
		uint16_t VerMajor;
		uint16_t VerMinor;
		uint32_t Size;
		uint32_t PartCount;
	};
	#pragma pack(pop)

	struct ModuleGuard
	{
		HMODULE Handle = nullptr;
		~ModuleGuard() { if (Handle) FreeLibrary(Handle); }
	};

	std::wstring ExeDir()
	{
		wchar_t buf[MAX_PATH] = {};
		GetModuleFileNameW(nullptr, buf, MAX_PATH);
		std::wstring s(buf);
		const size_t pos = s.find_last_of(L"\\/");
		return pos == std::wstring::npos ? L"" : s.substr(0, pos);
	}

	struct DxcContext
	{
		ModuleGuard dxilDll;
		ComPtr<IDxcCompiler3> compiler;
		ComPtr<IDxcUtils> utils;
		ComPtr<IDxcValidator> validator;

		bool Init(std::string &error)
		{
			std::wstring dir = ExeDir();
			std::wstring dxilPath = dir + L"\\dxil.dll";
			dxilDll.Handle = LoadLibraryExW(dxilPath.c_str(), nullptr,
				LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
			if (!dxilDll.Handle) dxilDll.Handle = LoadLibraryW(dxilPath.c_str());
			if (!dxilDll.Handle) { error = "LoadLibrary dxil.dll failed"; return false; }
			auto dxilCreate = reinterpret_cast<DxcCreateInstanceProc>(
				GetProcAddress(dxilDll.Handle, "DxcCreateInstance"));
			if (!dxilCreate) { error = "dxil.dll DxcCreateInstance export missing"; return false; }
			if (FAILED(dxilCreate(CLSID_DxcValidator, __uuidof(IDxcValidator),
				reinterpret_cast<void **>(validator.GetAddressOf()))) || !validator)
			{
				error = "external dxil.dll IDxcValidator create failed";
				return false;
			}
			ComPtr<IDxcVersionInfo> vi;
			UINT32 flags = 0xFFFFFFFF, maj = 0, minv = 0;
			if (SUCCEEDED(validator->QueryInterface(__uuidof(IDxcVersionInfo), reinterpret_cast<void **>(vi.GetAddressOf()))) && vi)
			{
				vi->GetVersion(&maj, &minv);
				vi->GetFlags(&flags);
			}
			if ((flags & DxcVersionInfoFlags_Internal) != 0)
			{
				error = "validator is internal non-signing validator";
				return false;
			}
			if (FAILED(DxcCreateInstance(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), reinterpret_cast<void **>(compiler.GetAddressOf()))) || !compiler)
			{
				error = "IDxcCompiler3 create failed";
				return false;
			}
			if (FAILED(DxcCreateInstance(CLSID_DxcUtils, __uuidof(IDxcUtils), reinterpret_cast<void **>(utils.GetAddressOf()))) || !utils)
			{
				error = "IDxcUtils create failed";
				return false;
			}
			std::printf("DXC compiler=%p external validator version=%u.%u flags=0x%X\n",
				reinterpret_cast<void *>(compiler.Get()), maj, minv, flags);
			return true;
		}
	};

	std::string ReadDiag(IDxcResult *res, IDxcUtils *utils)
	{
		if (!res || !utils) return "";
		ComPtr<IDxcBlobEncoding> errBlob;
		if (FAILED(res->GetErrorBuffer(errBlob.GetAddressOf())) || !errBlob) return "";
		ComPtr<IDxcBlobUtf8> utf8;
		if (SUCCEEDED(utils->GetBlobAsUtf8(errBlob.Get(), utf8.GetAddressOf())) && utf8)
			return std::string(utf8->GetStringPointer(), utf8->GetStringLength());
		return "";
	}

	bool CompileSigned(DxcContext &ctx, const std::string &hlsl, const std::wstring &profile,
		const std::wstring &entry, std::vector<uint8_t> &outBytes, std::string &error,
		bool skipValidation = false)
	{
		DxcBuffer src = { hlsl.data(), hlsl.size(), DXC_CP_UTF8 };
		std::wstring prof = profile, ent = entry;
		LPCWSTR args[] = { L"-T", prof.c_str(), L"-E", ent.c_str(), L"-WX", L"-DTEST_DEFINE=1" };
		LPCWSTR argsSkip[] = { L"-T", prof.c_str(), L"-E", ent.c_str(), L"-WX", DXC_ARG_SKIP_VALIDATION };
		ComPtr<IDxcResult> res;
		HRESULT hr = ctx.compiler->Compile(&src, skipValidation ? argsSkip : args, skipValidation ? 5 : 6,
			nullptr, __uuidof(IDxcResult), reinterpret_cast<void **>(res.GetAddressOf()));
		HRESULT status = E_FAIL;
		if (res) res->GetStatus(&status);
		if (FAILED(hr) || !res || FAILED(status))
		{
			error = "HLSL compile failed: " + ReadDiag(res.Get(), ctx.utils.Get());
			return false;
		}
		ComPtr<IDxcBlob> obj;
		if (!res->HasOutput(DXC_OUT_OBJECT) ||
			FAILED(res->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob), reinterpret_cast<void **>(obj.GetAddressOf()), nullptr)) || !obj)
		{
			error = "HLSL compile produced no DXIL object";
			return false;
		}
		if (skipValidation)
		{
			outBytes.assign(static_cast<const uint8_t *>(obj->GetBufferPointer()),
				static_cast<const uint8_t *>(obj->GetBufferPointer()) + obj->GetBufferSize());
			return true;
		}
		std::vector<uint8_t> toSign(static_cast<const uint8_t *>(obj->GetBufferPointer()),
			static_cast<const uint8_t *>(obj->GetBufferPointer()) + obj->GetBufferSize());
		if (toSign.size() < sizeof(ContainerHeader)) { error = "object smaller than container header"; return false; }
		std::memset(reinterpret_cast<ContainerHeader *>(toSign.data())->Hash, 0, 16);
		ComPtr<IDxcBlobEncoding> toSignBlob;
		if (FAILED(ctx.utils->CreateBlob(toSign.data(), static_cast<UINT32>(toSign.size()), DXC_CP_ACP, toSignBlob.GetAddressOf())))
		{
			error = "CreateBlob for signing failed";
			return false;
		}
		ComPtr<IDxcOperationResult> valRes;
		hr = ctx.validator->Validate(toSignBlob.Get(), DxcValidatorFlags_InPlaceEdit, valRes.GetAddressOf());
		HRESULT valStatus = E_FAIL;
		if (valRes) valRes->GetStatus(&valStatus);
		if (FAILED(hr) || !valRes || FAILED(valStatus))
		{
					error = "external signing validation failed (valStatus)";
			ComPtr<IDxcBlobEncoding> errBlob;
			if (valRes && SUCCEEDED(valRes->GetErrorBuffer(errBlob.GetAddressOf())) && errBlob && errBlob->GetBufferSize())
				error += ": " + std::string(static_cast<const char *>(errBlob->GetBufferPointer()), errBlob->GetBufferSize());
			return false;
		}
		ComPtr<IDxcBlob> signedBlob;
		valRes->GetResult(signedBlob.GetAddressOf());
		if (!signedBlob || signedBlob->GetBufferSize() == 0) { error = "signing produced empty blob"; return false; }
		outBytes.assign(static_cast<const uint8_t *>(signedBlob->GetBufferPointer()),
			static_cast<const uint8_t *>(signedBlob->GetBufferPointer()) + signedBlob->GetBufferSize());

		// Independent revalidation with default flags verifies retail signature.
		ComPtr<IDxcOperationResult> recheck;
		HRESULT rhr = ctx.validator->Validate(signedBlob.Get(), DxcValidatorFlags_Default, recheck.GetAddressOf());
		HRESULT rstatus = E_FAIL;
		if (recheck) recheck->GetStatus(&rstatus);
		if (FAILED(rhr) || FAILED(rstatus))
		{
			error = "signed container failed default-flag validator recheck";
			return false;
		}
		const auto *hdr = reinterpret_cast<const ContainerHeader *>(outBytes.data());
		bool zero = true, bypass = true;
		for (int i = 0; i < 16; ++i)
		{
			if (hdr->Hash[i] != 0) zero = false;
			if (hdr->Hash[i] != 2) bypass = false;
		}
		if (zero || bypass) { error = "signed container digest is zero or preview-bypass"; return false; }
		return true;
	}

	const D3D12SidecarResource *FindSidecarResource(const D3D12ShaderStageSidecar &s,
		char ns, uint32_t reg, uint32_t space)
	{
		for (const auto &r : s.resources)
			if (r.ns == ns && r.bindPoint == reg && r.space == space) return &r;
		return nullptr;
	}

	const D3D12SidecarResource *FindSidecarResourceByName(const D3D12ShaderStageSidecar &s, const std::string &name)
	{
		for (const auto &r : s.resources) if (r.name == name) return &r;
		return nullptr;
	}

	const D3D12SidecarMember *FindMemberByLogical(const D3D12SidecarResource &r, const std::string &logical)
	{
		for (const auto &m : r.members) if (m.logicalName == logical || m.name == logical) return &m;
		return nullptr;
	}

	// Independent final-binary reflection oracle built directly on ID3D12ShaderReflection.
	bool CompareStageAgainstOracle(const D3D12ShaderStageSidecar &stage, const std::vector<uint8_t> &dxil,
		DxcContext &ctx, std::string &err)
	{
		DxcBuffer buf = { dxil.data(), dxil.size(), DXC_CP_ACP };
		ComPtr<ID3D12ShaderReflection> r;
		if (FAILED(ctx.utils->CreateReflection(&buf, __uuidof(ID3D12ShaderReflection), reinterpret_cast<void **>(r.GetAddressOf()))) || !r)
		{
			err = "oracle CreateReflection failed";
			return false;
		}
		D3D12_SHADER_DESC d = {};
		if (FAILED(r->GetDesc(&d))) { err = "oracle GetDesc failed"; return false; }
		if (stage.shaderVersion != d.Version || stage.requiredFeatureFlags != r->GetRequiresFlags() ||
			stage.profile.size() < 4)
		{
			err = "profile/version/feature flags mismatch vs oracle";
			return false;
		}
		D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
		r->GetMinFeatureLevel(&fl);
		if (stage.minFeatureLevel != static_cast<uint32_t>(fl)) { err = "minFeatureLevel mismatch"; return false; }
		UINT tgx = 0, tgy = 0, tgz = 0;
		r->GetThreadGroupSize(&tgx, &tgy, &tgz);
		if (stage.threadGroupSize[0] != tgx || stage.threadGroupSize[1] != tgy || stage.threadGroupSize[2] != tgz)
		{
			err = "threadGroupSize mismatch";
			return false;
		}
		if (stage.resources.size() != d.BoundResources)
		{
			err = "sidecar resources count " + std::to_string(stage.resources.size()) +
				" != oracle BoundResources " + std::to_string(d.BoundResources);
			return false;
		}
		for (UINT i = 0; i < d.BoundResources; ++i)
		{
			D3D12_SHADER_INPUT_BIND_DESC b = {};
			if (FAILED(r->GetResourceBindingDesc(i, &b))) { err = "oracle GetResourceBindingDesc failed"; return false; }
			const D3D12SidecarResource *sr = FindSidecarResourceByName(stage, b.Name ? b.Name : "");
			if (!sr)
			{
				err = std::string("resource missing from sidecar: ") + (b.Name ? b.Name : "");
				return false;
			}
			if (sr->inputType != static_cast<uint32_t>(b.Type) || sr->bindPoint != b.BindPoint ||
				sr->bindCount != b.BindCount || sr->space != b.Space ||
				sr->dimension != static_cast<uint32_t>(b.Dimension) || sr->uFlags != b.uFlags ||
				sr->returnType != static_cast<uint32_t>(b.ReturnType) || sr->numSamples != b.NumSamples ||
				sr->uID != b.uID || sr->stageVisibility != stage.stage)
			{
				err = std::string("resource mismatch vs oracle for ") + sr->name;
				return false;
			}
		}
		size_t expectedCbCount = 0;
		for (UINT i = 0; i < d.ConstantBuffers; ++i)
		{
			ID3D12ShaderReflectionConstantBuffer *cb = r->GetConstantBufferByIndex(i);
			D3D12_SHADER_BUFFER_DESC bd = {};
			cb->GetDesc(&bd);
			if (bd.Type != D3D_CT_CBUFFER)
			{
				if (FindSidecarResourceByName(stage, bd.Name ? bd.Name : "") &&
					FindSidecarResourceByName(stage, bd.Name)->ns == 'b')
				{
					err = "resource-bind-info pseudo CBV leaked into sidecar CBV list";
					return false;
				}
				continue;
			}
			++expectedCbCount;
			const D3D12SidecarResource *scb = FindSidecarResourceByName(stage, bd.Name ? bd.Name : "");
			if (!scb || scb->ns != 'b' || scb->cbvSize != bd.Size || scb->members.size() != bd.Variables)
			{
				err = std::string("CBV size/member count mismatch for ") + (bd.Name ? bd.Name : "");
				return false;
			}
			for (UINT v = 0; v < bd.Variables; ++v)
			{
				ID3D12ShaderReflectionVariable *var = cb->GetVariableByIndex(v);
				D3D12_SHADER_VARIABLE_DESC vd = {};
				var->GetDesc(&vd);
				const D3D12SidecarMember *sm = nullptr;
				for (const auto &m : scb->members) if (m.name == vd.Name) sm = &m;
				if (!sm || sm->offset != vd.StartOffset || sm->size != vd.Size)
				{
					err = std::string("CBV member offset/size mismatch for ") + vd.Name;
					return false;
				}
			}
		}
		size_t sidecarCbCount = 0;
		for (const auto &sr : stage.resources) if (sr.ns == 'b') ++sidecarCbCount;
		if (sidecarCbCount != expectedCbCount) { err = "CBV count mismatch"; return false; }

		if (stage.stage == D3D12_SIDECAR_STAGE_VERTEX)
		{
			if (stage.inputs.size() != d.InputParameters) { err = "vertex input count mismatch"; return false; }
			for (UINT i = 0; i < d.InputParameters; ++i)
			{
				D3D12_SIGNATURE_PARAMETER_DESC p = {};
				r->GetInputParameterDesc(i, &p);
				const auto &s = stage.inputs[i];
				if (s.name != p.SemanticName || s.index != p.SemanticIndex || s.reg != p.Register ||
					s.mask != p.Mask || s.componentType != static_cast<uint32_t>(p.ComponentType) ||
					s.systemValueType != static_cast<uint32_t>(p.SystemValueType))
				{
					err = "vertex semantic mismatch at index " + std::to_string(i);
					return false;
				}
			}
		}
		return true;
	}

	void CheckRootSignatureSerializes(const D3D12ShaderSidecar &sidecar, const std::string &label)
	{
		D3D12RootLayout layout;
		std::string err;
		bool ok = BuildD3D12RootLayout(sidecar, layout, err) && SerializeRootLayoutToD3d12(layout, err);
		std::string detail = ok ? ("params=" + std::to_string(layout.summary.rootParameterCount) +
			" dwords=" + std::to_string(layout.summary.rootDwords) +
			" csuDesc=" + std::to_string(layout.summary.cbvSrvUavDescriptors) +
			" sampDesc=" + std::to_string(layout.summary.samplerDescriptors)) : (err);
		Expect(ok, label, detail);
	}

	void WriteArtifacts(const std::filesystem::path &dir, const std::string &base,
		const std::string &hlsl, const std::vector<uint8_t> &dxil, const D3D12ShaderSidecar *sidecar)
	{
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);
		if (!hlsl.empty())
		{
			std::ofstream f((dir / (base + ".hlsl")).string(), std::ios::binary);
			f << hlsl;
		}
		if (!dxil.empty())
		{
			std::ofstream f((dir / (base + ".dxil")).string(), std::ios::binary);
			f.write(reinterpret_cast<const char *>(dxil.data()), static_cast<std::streamsize>(dxil.size()));
		}
		if (sidecar)
		{
			const auto bytes = SerializeD3D12Sidecar(*sidecar);
			std::ofstream f((dir / (base + ".refl")).string(), std::ios::binary);
			f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
	}

	const std::string kVsHLSL = R"HLSL(
cbuffer GlobalParams_std140 : register(b0, space0)
{
	row_major float4x4 globalParams_bone_matrices[64];
	row_major float4x4 globalParams_world_matrix;
	row_major float4x4 globalParams_projection_matrix;
	float4 globalParams_tint;
	float globalParams_ambient_factor;
};
cbuffer DrawRootConsts : register(b4, space0)
{
	uint globalParams_draw_id;
	float4 globalParams_draw_color;
};
Texture2D<float> shadow_tex : register(t1, space0);
SamplerComparisonState shadow_sampler : register(s2, space0);

struct VsIn
{
	float3 position : POSITION;
	float3 normal : NORMAL;
	float2 uv0 : TEXCOORD0;
	float2 uv1 : TEXCOORD1;
};
struct VsOut
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
	float2 uv1 : TEXCOORD1;
	float3 tintOut : TEXCOORD2;
};
VsOut vertexMain(VsIn input)
{
	float4 shadowLit = float4(1, 1, 1, 1);
	float lit = shadow_tex.SampleCmpLevelZero(shadow_sampler, input.uv0, 0.5);
	VsOut o;
	o.pos = mul(float4(input.position, 1.0), globalParams_world_matrix);
	o.pos = mul(o.pos, globalParams_projection_matrix);
	o.uv = input.uv0;
	o.uv1 = input.uv1;
	o.tintOut = globalParams_tint.rgb * (globalParams_ambient_factor + lit + globalParams_bone_matrices[0][0][0] * 0.001)
		+ globalParams_draw_color.rgb + float3(globalParams_draw_id & 1u, 0, 0);
	return o;
}
)HLSL";

	const std::string kPsHLSL = R"HLSL(
cbuffer GlobalParams_std140 : register(b0, space1)
{
	float4 globalParams_albedo_tint;
	float globalParams_ambient_factor;
	float globalParams_roughness;
	float globalParams_padding0;
};
Texture2D<float4> diffuse_texture : register(t0, space1);
SamplerState diffuse_sampler : register(s0, space1);
Texture2D<float> shadow_depth : register(t1, space1);
SamplerComparisonState cmp_sampler : register(s1, space1);
Texture2D<float4> point_shadow[6] : register(t4, space1);
SamplerState point_sampler[6] : register(s4, space1);
Texture3D<float4> u_ambient_sh : register(t13, space1);
Texture2D<float4> u_spot_shadow : register(t14, space1);
Texture2D<float4> spot_shadow_other : register(t15, space1);
SamplerState spot_sampler_other : register(s12, space1);
StructuredBuffer<float4> ClusterLightBuffer : register(t20, space1);

struct PsIn
{
	float4 pos : SV_Position;
	float2 uv : TEXCOORD0;
	float2 uv1 : TEXCOORD1;
	float3 tintOut : TEXCOORD2;
};
struct PsOut
{
	float4 target0 : SV_Target0;
	float4 target1 : SV_Target1;
};
PsOut fragmentMain(PsIn input)
{
	uint idx = uint(input.uv.x * 5.99);
	float4 base = diffuse_texture.Sample(diffuse_sampler, input.uv);
	float cmp = shadow_depth.SampleCmp(cmp_sampler, input.uv, 0.5);
	float4 sh = point_shadow[idx].Sample(point_sampler[idx], input.uv);
	float4 amb = u_ambient_sh.Load(int4(int3(input.uv * 4.0, 0), 0));
	float4 sp = u_spot_shadow.Load(int3(int2(input.uv * 16.0), 0), 0);
	float4 spOther = spot_shadow_other.Sample(spot_sampler_other, input.uv);
	float4 cl = ClusterLightBuffer[uint(input.pos.x) & 3u];
	PsOut o;
	o.target0 = base * globalParams_albedo_tint + sh * 0.01 + float4(cmp, cmp, cmp, 0) + amb * 0.02 + sp * 0.01 + spOther * 0.01 + cl * 0.001;
	o.target1 = float4(globalParams_ambient_factor, globalParams_roughness, input.tintOut.x, 1.0);
	return o;
}
)HLSL";

	const std::string kCsHLSL = R"HLSL(
struct Item { float4 pos; uint flags; float pad0; float pad1; };
StructuredBuffer<Item> roItems : register(t0, space0);
RWStructuredBuffer<Item> rwItems : register(u1, space0);
RWByteAddressBuffer counterBuf : register(u2, space0);
Texture3D<float4> shFetchOnly : register(t3, space0);
cbuffer VisibleRecordRoot : register(b5, space0)
{
	uint visibleRecordId;
};
[numthreads(64, 1, 1)]
void cs_main(uint3 dtid : SV_DispatchThreadID)
{
	uint id = dtid.x + (visibleRecordId & 7u);
	Item it = roItems[id & 3u];
	float wave = float(WaveActiveSum(1u));
	float4 sh = shFetchOnly.Load(int4(int3(id & 1u, 0, 0), 0));
	it.pos.x += wave * 0.001 + sh.x * 0.001;
	rwItems[id & 3u] = it;
	counterBuf.Store(0, id);
	uint32_t cnt = 1u;
	counterBuf.InterlockedAdd(4, cnt, cnt);
}
)HLSL";

	bool RunDxcSuite(const std::filesystem::path &artifactDir, D3D12ShaderSidecar &outValidMerged)
	{
		std::string err;
		DxcContext ctx;
		bool initOk = ctx.Init(err);
		Expect(initOk, "host: pinned DXC compiler and external dxil.dll signing validator ready", err);
		if (!initOk) return false;

		// --- Positive fixture 1: GBuffer-like VS + PS with independent layouts and semantics. ---
		std::vector<uint8_t> vsBytes, psBytes;
		bool compiled = CompileSigned(ctx, kVsHLSL, L"vs_6_0", L"vertexMain", vsBytes, err);
		compiled = compiled && CompileSigned(ctx, kPsHLSL, L"ps_6_0", L"fragmentMain", psBytes, err);
		Expect(compiled, "positive: GBuffer-like VS and PS compile, externally sign, and pass recheck", err);

		D3D12StageSidecarInput vsIn;
		vsIn.dxil = vsBytes.data();
		vsIn.dxilSize = vsBytes.size();
		vsIn.stage = D3D12_SIDECAR_STAGE_VERTEX;
		vsIn.profile = "vs_6_0";
		vsIn.entryPoint = "vertexMain";
		vsIn.expectedSpace = 0;
		vsIn.enforceStageSpace = true;
		vsIn.strictConstantBuffers = true;
		vsIn.allowedExtraCbNames.push_back("DrawRootConsts");
		vsIn.globals.present = true;
		vsIn.globals.bindPoint = 0;
		vsIn.globals.space = 0;
		vsIn.globals.hlslBlockName = "GlobalParams_std140";
		vsIn.globals.logicalBlockName = "globalParams";
		vsIn.sourceDefaults.push_back({ "world_matrix", FloatBytes({ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1 }) });
		vsIn.sourceDefaults.push_back({ "ambient_factor", FloatBytes({ 0.75f }) });
		// 12-byte vec3 default for float4 slot: must seed 12 bytes and leave tail bytes untouched.
		vsIn.sourceDefaults.push_back({ "tint", FloatBytes({ 0.1f, 0.2f, 0.3f }) });
		vsIn.sourceDefaults.push_back({ "optimized_out_uniform", FloatBytes({ 9, 9, 9, 9 }) });
		vsIn.storageHints = {};

		D3D12StageSidecarInput psIn;
		psIn.dxil = psBytes.data();
		psIn.dxilSize = psBytes.size();
		psIn.stage = D3D12_SIDECAR_STAGE_FRAGMENT;
		psIn.profile = "ps_6_0";
		psIn.entryPoint = "fragmentMain";
		psIn.expectedSpace = 1;
		psIn.enforceStageSpace = true;
		psIn.strictConstantBuffers = true;
		psIn.globals.present = true;
		psIn.globals.bindPoint = 0;
		psIn.globals.space = 1;
		psIn.globals.hlslBlockName = "GlobalParams_std140";
		psIn.globals.logicalBlockName = "globalParams";
		psIn.sourceDefaults.push_back({ "albedo_tint", FloatBytes({ 0.5f, 0.25f, 0.125f, 1.0f }) });
		psIn.sourceDefaults.push_back({ "ambient_factor", FloatBytes({ 0.25f }) });
		psIn.sourceDefaults.push_back({ "roughness", FloatBytes({ 0.5f }) });
		psIn.sourceDefaults.push_back({ "fully_optimized_out_default", FloatBytes({ 7, 7, 7, 7 }) });
		psIn.samplerHints.push_back({ "u_ambient_sh", "u_ambient_sh_source_smp", 11, 1 });
		psIn.samplerHints.push_back({ "u_spot_shadow", "diffuse_sampler", 0, 1 });
		psIn.storageHints.push_back({ "ClusterLightBuffer", 7 });

		D3D12ShaderStageSidecar vsStage, psStage;
		bool vsOk = vsStage.resources.empty() && ReflectD3D12StageSidecar(vsIn, vsStage, err);
		Expect(vsOk, "positive: VS sidecar reflection from final signed DXIL", vsOk ? "" : err);
		bool psOk = psStage.resources.empty() && ReflectD3D12StageSidecar(psIn, psStage, err);
		Expect(psOk, "positive: PS sidecar reflection from final signed DXIL", psOk ? "" : err);
		if (!vsOk || !psOk) return false;

		std::string oracleErr;
		Expect(CompareStageAgainstOracle(vsStage, vsBytes, ctx, oracleErr),
			"oracle: VS sidecar matches independent ID3D12ShaderReflection field-by-field", oracleErr);
		Expect(CompareStageAgainstOracle(psStage, psBytes, ctx, oracleErr),
			"oracle: PS sidecar matches independent ID3D12ShaderReflection field-by-field", oracleErr);

		const D3D12SidecarResource *vsCb = FindSidecarResource(vsStage, 'b', 0, 0);
		const D3D12SidecarResource *psCb = FindSidecarResource(psStage, 'b', 0, 1);
		Expect(vsCb && psCb && vsCb->isGlobals && psCb->isGlobals && vsCb->cbvSize != psCb->cbvSize,
			"positive: stage globals keep independent layouts and sizes",
			(vsCb && psCb) ? ("vsCbvSize=" + std::to_string(vsCb->cbvSize) + " psCbvSize=" + std::to_string(psCb->cbvSize)) : "missing");
		if (vsCb)
		{
			const auto *m = FindMemberByLogical(*vsCb, "world_matrix");
			const auto *t = FindMemberByLogical(*vsCb, "tint");
			const auto *amb = FindMemberByLogical(*vsCb, "ambient_factor");
			Expect(m && t && amb && m->offset + 64 <= vsCb->cbvSize && m->defaultBytes.size() == 64 &&
				amb->defaultBytes.size() == 4 && t->defaultBytes.size() == 12,
				"positive: final HLSL CBV member offsets/sizes and logical default seeding",
				m && amb && t ? ("worldOff=" + std::to_string(m->offset) + " tintSize=" + std::to_string(t->size)) : "missing");
			CheckCpuShadowSeeding(*vsCb, "positive: VS CPU shadow seeds defaults and ignores optimized-out default");
		}
		if (psCb) CheckCpuShadowSeeding(*psCb, "positive: PS CPU shadow seeds defaults and ignores optimized-out default");

		// Independent b/t/u/s namespaces and array counts.
		const D3D12SidecarResource *pointShadow = FindSidecarResourceByName(psStage, "point_shadow");
		const D3D12SidecarResource *pointSampler = FindSidecarResourceByName(psStage, "point_sampler");
		const D3D12SidecarResource *clBuf = FindSidecarResourceByName(psStage, "ClusterLightBuffer");
		Expect(FindSidecarResource(psStage, 'b', 0, 1) && FindSidecarResource(psStage, 't', 0, 1) &&
			FindSidecarResource(psStage, 's', 0, 1) && pointShadow && pointShadow->bindCount == 6 &&
			pointSampler && pointSampler->bindCount == 6,
			"positive: independent namespaces at overlapping register numbers and 6-element array counts preserved");

		// TexelFetch-only resources must have no invented samplers and carry fallback metadata.
		const D3D12SidecarResource *ambSh = FindSidecarResourceByName(psStage, "u_ambient_sh");
		const D3D12SidecarResource *spotSh = FindSidecarResourceByName(psStage, "u_spot_shadow");
		bool ambSamplerless = false, spotSourceHint = false, noExtraSamplers = true;
		int sidecarSamplerCount = 0;
		for (const auto &r : psStage.resources) if (r.ns == 's') ++sidecarSamplerCount;
		for (const auto &p : psStage.samplerPairs)
		{
			if (p.textureName == "u_ambient_sh" && p.samplerless && p.samplerName.empty() &&
				p.hasSourceSamplerFallback && p.sourceSamplerRegister == 11) ambSamplerless = true;
			if (p.textureName == "u_spot_shadow" && !p.samplerless && p.pairSource == "source_hint" &&
				p.samplerName == "diffuse_sampler" && p.samplerRegister == 0) spotSourceHint = true;
			if (!p.samplerless && p.samplerRegister == 11) noExtraSamplers = false;
		}
		Expect(ambSh && spotSh && ambSamplerless && noExtraSamplers && sidecarSamplerCount == 4,
			"positive: texelFetch-only texture is samplerless with source fallback metadata and no invented samplers",
			"activeSamplers=" + std::to_string(sidecarSamplerCount) +
				" ambSamplerless=" + std::to_string(ambSamplerless) +
				" noExtra=" + std::to_string(noExtraSamplers));
		Expect(spotSourceHint, "positive: source-hint pair binds an active reflected sampler when available");

		// Comparison sampler flag and storage identity.
		const D3D12SidecarResource *cmpSamp = FindSidecarResourceByName(psStage, "cmp_sampler");
		Expect(cmpSamp && cmpSamp->comparison, "positive: comparison sampler flagged via D3D_SIF_COMPARISON_SAMPLER");
		Expect(clBuf && clBuf->ns == 't' && clBuf->storageBinding == 7 && clBuf->bindPoint == 20,
			"positive: storage buffer carries both name and numeric storage identity");

		// Vertex semantics exact set.
		bool semOk = vsStage.inputs.size() == 4;
		auto hasSem = [&](const char *n, uint32_t idx) {
			for (const auto &s : vsStage.inputs) if (s.name == n && s.index == idx) return true;
			return false;
		};
		semOk = semOk && hasSem("POSITION", 0) && hasSem("NORMAL", 0) && hasSem("TEXCOORD", 0) && hasSem("TEXCOORD", 1);
		Expect(semOk, "positive: vertex semantic names and indices preserved");

		// Merge graphics stages with a VS-visible root constant contract at b4 space0.
		D3D12SidecarMergeInput mergeIn;
		mergeIn.shaderName = "Lambert/GBufferSidecarFixture";
		mergeIn.permutation = "TEST_DEFINE=1";
		mergeIn.dxcRevision = "pinned-test";
		mergeIn.rootConstants.enabled = true;
		mergeIn.rootConstants.name = "draw_id";
		mergeIn.rootConstants.bindPoint = 4;
		mergeIn.rootConstants.space = 0;
		mergeIn.rootConstants.num32BitValues = 1;
		mergeIn.rootConstants.stageVisibility = D3D12_SIDECAR_STAGE_VERTEX;
		mergeIn.stages = { psStage, vsStage }; // intentionally unsorted to verify deterministic merge
		D3D12ShaderSidecar merged;
		bool mergedOk = MergeD3D12StageSidecars(mergeIn, merged, err);
		Expect(mergedOk && ValidateD3D12Sidecar(merged, err), "positive: graphics stages merge cleanly", err);
		Expect(mergedOk && merged.vertexSemantics.size() == 4 && merged.stages.size() == 2 &&
			merged.stages[0].stage == D3D12_SIDECAR_STAGE_VERTEX && merged.rootConstants.enabled,
			"positive: merged sidecar orders stages and carries vertex semantics");
		CheckRootSignatureSerializes(merged, "positive: merged root layout serializes through D3D12SerializeRootSignature");
		{
			D3D12RootLayout layout;
			std::string lerr;
			BuildD3D12RootLayout(merged, layout, lerr);
			bool param0Ok = !layout.parameters.empty() && layout.parameters[0].type == D3D12_SIDECAR_ROOT_PARAM_CONSTANTS &&
				layout.parameters[0].shaderRegister == 4 && layout.parameters[0].registerSpace == 0 &&
				layout.parameters[0].num32BitValues == 1 && layout.parameters[0].shaderVisibility == kD3D12SidecarVisVertex;
			const D3D12SidecarResource *rootCb = nullptr;
			int rootCbCountInTables = 0;
			for (const auto &r : merged.resources) if (r.isRootConstants) rootCb = &r;
			for (const auto &p : layout.parameters)
				if (p.type == D3D12_SIDECAR_ROOT_PARAM_TABLE)
					for (const auto &rng : p.ranges)
						if (rng.rangeType == D3D12_SIDECAR_RANGE_CBV && rootCb && rng.baseShaderRegister <= 4 &&
							rng.baseShaderRegister + rng.numDescriptors > 4 && rng.registerSpace == 0)
							++rootCbCountInTables;
			Expect(param0Ok && rootCb && merged.rootLayout.rootConstantDwords == 1 &&
				merged.rootLayout.rootCbvCount == 2 && rootCbCountInTables == 0,
				"positive: declared root-constant contract maps to dedicated 32BIT_CONSTANTS root parameter");
		}

		WriteArtifacts(artifactDir, "gbuffer_vs", kVsHLSL, vsBytes, nullptr);
		WriteArtifacts(artifactDir, "gbuffer_ps", kPsHLSL, psBytes, nullptr);
		{
			std::string ioerr = "";
			std::ofstream vf((artifactDir / "vs.stage.refl.json").string(), std::ios::binary);
			const auto vb = SerializeD3D12Sidecar([&] {
				D3D12SidecarMergeInput singleIn;
				singleIn.stages = { vsStage };
				singleIn.rootConstants = mergeIn.rootConstants;
				D3D12ShaderSidecar s;
				MergeD3D12StageSidecars(singleIn, s, ioerr);
				return s;
			}());
			vf.write(reinterpret_cast<const char *>(vb.data()), static_cast<std::streamsize>(vb.size()));
		}

		// Write the merged .refl for the DXC-less runtime executable.
		{
			const auto bytes = SerializeD3D12Sidecar(merged);
			std::ofstream f((artifactDir / "gbuffer_merged.refl").string(), std::ios::binary);
			f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
		outValidMerged = merged;

		// --- Positive fixture 2: SM6.6 compute with SSBOs, $Element bind info, atomics, root constant. ---
		std::vector<uint8_t> csBytes;
		bool csCompiled = CompileSigned(ctx, kCsHLSL, L"cs_6_6", L"cs_main", csBytes, err);
		Expect(csCompiled, "positive: SM6.6 compute with SSBOs compiles and signs", err);
		D3D12StageSidecarInput csIn;
		csIn.dxil = csBytes.data();
		csIn.dxilSize = csBytes.size();
		csIn.stage = D3D12_SIDECAR_STAGE_COMPUTE;
		csIn.profile = "cs_6_6";
		csIn.entryPoint = "cs_main";
		csIn.expectedSpace = 0;
		csIn.enforceStageSpace = true;
		csIn.strictConstantBuffers = true;
		csIn.rootConstants = MakeD3D12IndirectRootConstantContract(5, 0, D3D12_SIDECAR_STAGE_COMPUTE);
		csIn.storageHints.push_back({ "roItems", 2 });
		csIn.storageHints.push_back({ "rwItems", 1 });
		csIn.samplerHints.push_back({ "shFetchOnly", "sh_source_sampler", 4, 0 });
		D3D12ShaderStageSidecar csStage;
		bool csOk = csCompiled && ReflectD3D12StageSidecar(csIn, csStage, err);
		Expect(csOk, "positive: compute sidecar reflects with strictConstantBuffers and $Element pseudo-CBVs ignored", err);
		if (csOk)
		{
			std::string oErr;
			Expect(CompareStageAgainstOracle(csStage, csBytes, ctx, oErr),
				"oracle: compute sidecar matches independent ID3D12ShaderReflection", oErr);
			const auto *ro = FindSidecarResourceByName(csStage, "roItems");
			const auto *rw = FindSidecarResourceByName(csStage, "rwItems");
			bool hasShSamplerless = false;
			for (const auto &p : csStage.samplerPairs) if (p.textureName == "shFetchOnly" && p.samplerless) hasShSamplerless = true;
			bool cbOnlyRoot = true;
			int cbCount = 0;
			for (const auto &r : csStage.resources) if (r.ns == 'b') { ++cbCount; if (r.name != "VisibleRecordRoot") cbOnlyRoot = false; }
			Expect(ro && rw && ro->structureStride > 0 && rw->structureStride == ro->structureStride &&
				ro->storageBinding == 2 && rw->storageBinding == 1 && cbOnlyRoot && cbCount == 1 && hasShSamplerless,
				"positive: structured buffer strides/storage identities, $Element exclusion, compute samplerless pair");
			Expect((csStage.requiredFeatureFlags & 0x00004000ULL) != 0 || csStage.shaderVersion == 0x50066,
				"positive: SM6.6 profile version reflected from final binary",
				"requiredFeatureFlags=0x" + [&]() { char b[20]; snprintf(b, sizeof(b), "%llx", (unsigned long long)csStage.requiredFeatureFlags); return std::string(b); }());
		}
		D3D12SidecarMergeInput csMergeIn;
		csMergeIn.shaderName = "ComputeSidecarFixture";
		csMergeIn.rootConstants = MakeD3D12IndirectRootConstantContract(5, 0, D3D12_SIDECAR_STAGE_COMPUTE);
		csMergeIn.stages = { csStage };
		D3D12ShaderSidecar csMerged;
		bool csMergeOk = csMergeIn.stages.size() == 1 && MergeD3D12StageSidecars(csMergeIn, csMerged, err);
		Expect(csMergeOk, "positive: indirect root-constant contract merges on compute sidecar", err);
		if (csMergeOk)
		{
			D3D12RootLayout layout;
			std::string lerr;
			BuildD3D12RootLayout(csMerged, layout, lerr);
			bool p0 = !layout.parameters.empty() && layout.parameters[0].type == D3D12_SIDECAR_ROOT_PARAM_CONSTANTS &&
				layout.parameters[0].shaderRegister == 5 && layout.parameters[0].num32BitValues == 1 &&
				layout.parameters[0].shaderVisibility == kD3D12SidecarVisAll && layout.rootSignatureFlags == 0;
			Expect(p0 && SerializeRootLayoutToD3d12(layout, lerr),
				"positive: compute root layout uses ALL visibility, flags=0, and serializes natively", lerr);
			WriteArtifacts(artifactDir, "compute_cs", kCsHLSL, csBytes, &csMerged);
		}

		// --- Negative compiled fixtures. ---
		// N1: unexpected constant buffer block (and positive control with strictConstantBuffers=false).
		const std::string extraBlockHlsl =
			"cbuffer GlobalParams_std140 : register(b0, space1) { float4 baseColor; };\n"
			"cbuffer UnexpectedBlock : register(b7, space1) { float4 extraVal; };\n"
			"float4 main(float2 uv : TEXCOORD0) : SV_Target0 { return baseColor + extraVal; }\n";
		std::vector<uint8_t> extraBytes;
		bool extraComp = CompileSigned(ctx, extraBlockHlsl, L"ps_6_0", L"main", extraBytes, err);
		D3D12StageSidecarInput extraIn;
		extraIn.dxil = extraBytes.data();
		extraIn.dxilSize = extraBytes.size();
		extraIn.stage = D3D12_SIDECAR_STAGE_FRAGMENT;
		extraIn.profile = "ps_6_0";
		extraIn.entryPoint = "main";
		extraIn.expectedSpace = 1;
		extraIn.strictConstantBuffers = true;
		extraIn.globals.present = true;
		extraIn.globals.bindPoint = 0;
		extraIn.globals.space = 1;
		extraIn.globals.hlslBlockName = "GlobalParams_std140";
		D3D12ShaderStageSidecar dummy;
		bool rejectedExtra = extraComp && !ReflectD3D12StageSidecar(extraIn, dummy, err) && Contains(err, "unexpected constant buffer");
		Expect(rejectedExtra, "negative: unexpected CBV block rejected under strictConstantBuffers", err);
		extraIn.strictConstantBuffers = false;
		bool acceptedExtra = extraComp && ReflectD3D12StageSidecar(extraIn, dummy, err);
		Expect(acceptedExtra, "negative control: same binary reflects when extra CBVs explicitly allowed", err);

		// N2: default byte size exceeding member size.
		D3D12StageSidecarInput badDefaultIn = psIn;
		badDefaultIn.sourceDefaults.clear();
		badDefaultIn.sourceDefaults.push_back({ "roughness", FloatBytes({ 1.0f, 2.0f }) });
		bool rejectedDefault = ReflectD3D12StageSidecar(badDefaultIn, dummy, err) == false && Contains(err, "default");
		Expect(rejectedDefault, "negative: source default exceeding final HLSL member size rejected", err);

		// N3: unsigned container with zero digest rejected by default, accepted when requireSigned=false.
		std::vector<uint8_t> unsignedBytes;
		bool unsignedComp = CompileSigned(ctx, kPsHLSL, L"ps_6_0", L"fragmentMain", unsignedBytes, err, true);
		std::vector<uint8_t> zeroHashBytes = unsignedBytes;
		if (zeroHashBytes.size() >= 20) std::memset(zeroHashBytes.data() + 4, 0, 16);
		D3D12StageSidecarInput unsignedIn = psIn;
		unsignedIn.dxil = zeroHashBytes.data();
		unsignedIn.dxilSize = zeroHashBytes.size();
		D3D12ShaderStageSidecar unsignedStage;
		bool rejectedUnsigned = unsignedComp && !ReflectD3D12StageSidecar(unsignedIn, unsignedStage, err) && Contains(err, "signature");
		Expect(rejectedUnsigned, "negative: zero-digest unsigned DXIL container rejected by default", err);
		unsignedIn.requireSigned = false;
		bool acceptedUnsignedOptOut = unsignedComp && ReflectD3D12StageSidecar(unsignedIn, unsignedStage, err);
		Expect(acceptedUnsignedOptOut, "negative control: requireSigned=false explicitly opts out of hash gate", err);
		std::vector<uint8_t> corrupt = vsBytes;
		if (corrupt.size() > 8) corrupt[20] ^= 0xFF; // break VersionMajor
		D3D12StageSidecarInput corruptIn = vsIn;
		corruptIn.dxil = corrupt.data();
		corruptIn.dxilSize = corrupt.size();
		Expect(!ReflectD3D12StageSidecar(corruptIn, dummy, err), "negative: corrupted DXBC container header rejected", err);

		// N4: profile/stage mismatch against final DXIL.
		D3D12StageSidecarInput wrongProf = vsIn;
		wrongProf.stage = D3D12_SIDECAR_STAGE_FRAGMENT;
		wrongProf.profile = "ps_6_0";
		Expect(!ReflectD3D12StageSidecar(wrongProf, dummy, err), "negative: stage/profile mismatch rejected", err);
		wrongProf = vsIn;
		wrongProf.profile = "vs_6_6";
		Expect(!ReflectD3D12StageSidecar(wrongProf, dummy, err), "negative: shader model version mismatch vs DXIL rejected", err);

		// N5: unsupported resource types and bindless descriptor-heap indexing.
		const std::string tbufHlsl =
			"Buffer<float4> tbuf : register(t3, space1);\n"
			"float4 main(uint i : TEXCOORD0) : SV_Target0 { return tbuf.Load(i); }\n";
		std::vector<uint8_t> tbufBytes;
		bool tbufComp = CompileSigned(ctx, tbufHlsl, L"ps_6_0", L"main", tbufBytes, err);
		D3D12StageSidecarInput tbufIn = psIn;
		tbufIn.dxil = tbufBytes.data();
		tbufIn.dxilSize = tbufBytes.size();
		tbufIn.entryPoint = "main";
		tbufIn.strictConstantBuffers = false;
		tbufIn.globals.present = false;
		tbufIn.samplerHints.clear();
		tbufIn.sourceDefaults.clear();
		Expect(tbufComp && !ReflectD3D12StageSidecar(tbufIn, dummy, err) && Contains(err, "unsupported resource"),
			"negative: Buffer<T> with BUFFER dimension rejected as unsupported", err);

		const std::string tbufferHlsl =
			"tbuffer RawTb : register(t4, space1) { float4 tbVals[4]; };\n"
			"float4 main(uint i : TEXCOORD0) : SV_Target0 { return tbVals[i]; }\n";
		std::vector<uint8_t> tbufferBytes;
		bool tbufferComp = CompileSigned(ctx, tbufferHlsl, L"ps_6_0", L"main", tbufferBytes, err);
		D3D12StageSidecarInput tbufferIn = tbufIn;
		tbufferIn.dxil = tbufferBytes.data();
		tbufferIn.dxilSize = tbufferBytes.size();
		Expect(tbufferComp && !ReflectD3D12StageSidecar(tbufferIn, dummy, err) && Contains(err, "unsupported"),
			"negative: D3D_SIT_TBUFFER tbuffer resource rejected as unsupported", err);

		const std::string appendHlsl =
			"AppendStructuredBuffer<uint> appBuf : register(u0, space0);\n"
			"[numthreads(1,1,1)] void main(uint i : SV_DispatchThreadID) { appBuf.Append(i); }\n";
		std::vector<uint8_t> appendBytes;
		bool appendComp = CompileSigned(ctx, appendHlsl, L"cs_6_0", L"main", appendBytes, err);
		D3D12StageSidecarInput appendIn;
		appendIn.dxil = appendBytes.data();
		appendIn.dxilSize = appendBytes.size();
		appendIn.stage = D3D12_SIDECAR_STAGE_COMPUTE;
		appendIn.profile = "cs_6_0";
		appendIn.entryPoint = "main";
		Expect(appendComp && !ReflectD3D12StageSidecar(appendIn, dummy, err) && Contains(err, "unsupported resource"),
			"negative: append/consume UAV buffer rejected as unsupported", err);

		const std::string heapHlsl =
			"SamplerState s0 : register(s0, space0);\n"
			"float4 main(uint i : TEXCOORD0) : SV_Target0 {\n"
			"    Texture2D<float4> t = ResourceDescriptorHeap[i];\n"
			"    return t.Sample(s0, float2(0.5, 0.5));\n"
			"}\n";
		std::vector<uint8_t> heapBytes;
		bool heapComp = CompileSigned(ctx, heapHlsl, L"ps_6_6", L"main", heapBytes, err);
		D3D12StageSidecarInput heapIn;
		heapIn.dxil = heapBytes.data();
		heapIn.dxilSize = heapBytes.size();
		heapIn.stage = D3D12_SIDECAR_STAGE_FRAGMENT;
		heapIn.profile = "ps_6_6";
		heapIn.entryPoint = "main";
		Expect(heapComp && !ReflectD3D12StageSidecar(heapIn, dummy, err) && Contains(err, "descriptor-heap"),
			"negative: bindless ResourceDescriptorHeap SM6.6 shader rejected", err);

		// N6: cross-stage register/name/default disagreements (each stage compiles individually).
		const std::string vshTex =
			"Texture2D<float4> shared_tex : register(t3, space1);\n"
			"struct O { float4 pos : SV_Position; };\n"
			"O vsmain(float2 uv : TEXCOORD0) { O o; o.pos = shared_tex.Load(int3(0,0,0)); return o; }\n";
		const std::string pshTexSame =
			"Texture2D<float4> shared_tex : register(t4, space1);\n"
			"float4 psmain() : SV_Target0 { return shared_tex.Load(int3(0,0,0)); }\n";
		const std::string pshOtherReg =
			"Texture2D<float4> other_tex : register(t3, space1);\n"
			"float4 psmain() : SV_Target0 { return other_tex.Load(int3(0,0,0)); }\n";
		std::vector<uint8_t> vb1, pb1, pb2;
		bool vc1 = CompileSigned(ctx, vshTex, L"vs_6_0", L"vsmain", vb1, err);
		bool pc1 = CompileSigned(ctx, pshTexSame, L"ps_6_0", L"psmain", pb1, err);
		bool pc2 = CompileSigned(ctx, pshOtherReg, L"ps_6_0", L"psmain", pb2, err);
		auto makeRawIn = [](const std::vector<uint8_t> &b, uint32_t stg, const std::string &prof, const std::string &entry) {
			D3D12StageSidecarInput i;
			i.dxil = b.data(); i.dxilSize = b.size(); i.stage = stg; i.profile = prof; i.entryPoint = entry;
			i.globals.present = false;
			return i;
		};
		D3D12ShaderStageSidecar vsT, psT1, psT2;
		bool refOk = vc1 && pc1 && pc2 &&
			ReflectD3D12StageSidecar(makeRawIn(vb1, D3D12_SIDECAR_STAGE_VERTEX, "vs_6_0", "vsmain"), vsT, err) &&
			ReflectD3D12StageSidecar(makeRawIn(pb1, D3D12_SIDECAR_STAGE_FRAGMENT, "ps_6_0", "psmain"), psT1, err) &&
			ReflectD3D12StageSidecar(makeRawIn(pb2, D3D12_SIDECAR_STAGE_FRAGMENT, "ps_6_0", "psmain"), psT2, err);
		Expect(refOk, "negative setup: cross-stage collision/disagreement stages reflect individually", err);
		if (refOk)
		{
			D3D12SidecarMergeInput mi;
			mi.stages = { vsT, psT1 };
			D3D12ShaderSidecar mOut;
			Expect(!MergeD3D12StageSidecars(mi, mOut, err) && Contains(err, "register"),
				"negative: same texture name at different registers across stages rejected in merge", err);
			mi.stages = { vsT, psT2 };
			Expect(!MergeD3D12StageSidecars(mi, mOut, err) && (Contains(err, "collision") || Contains(err, "overlap")),
				"negative: different textures overlapping same register across stages rejected in merge", err);
			D3D12SidecarMergeInput csMix = mergeIn;
			D3D12ShaderStageSidecar fakeCompute = vsT;
			fakeCompute.stage = D3D12_SIDECAR_STAGE_COMPUTE;
			fakeCompute.stageVisibility = D3D12_SIDECAR_STAGE_COMPUTE;
			fakeCompute.profile = "cs_6_0";
			fakeCompute.shaderVersion = 0x50060;
			for (auto &r : fakeCompute.resources) r.stageVisibility = D3D12_SIDECAR_STAGE_COMPUTE;
			for (auto &p : fakeCompute.samplerPairs) p.stageVisibility = D3D12_SIDECAR_STAGE_COMPUTE;
			csMix.stages = { vsT, fakeCompute };
			Expect(!MergeD3D12StageSidecars(csMix, mOut, err), "negative: compute mixed with graphics merge rejected", err);
		}

		// Root-constant backing disagreement and oversized root constants.
		{
			D3D12StageSidecarInput missingRcIn = csIn;
			missingRcIn.rootConstants = MakeD3D12IndirectRootConstantContract(19, 0, D3D12_SIDECAR_STAGE_COMPUTE);
			D3D12ShaderStageSidecar missStage;
			Expect(!ReflectD3D12StageSidecar(missingRcIn, missStage, err) && Contains(err, "root-constant backing CBV"),
				"negative: stage reflection rejects root-constant contract missing backing CBV", err);
		}
		D3D12SidecarMergeInput badRc = mergeIn;
		badRc.rootConstants.bindPoint = 42; // no backing cbuffer at b42
		D3D12ShaderSidecar badRcOut;
		Expect(!MergeD3D12StageSidecars(badRc, badRcOut, err) && Contains(err, "root-constant"),
			"negative: root-constant contract without backing CBV in final DXIL rejected", err);
		D3D12SidecarMergeInput tooManyRc = mergeIn;
		tooManyRc.rootConstants.num32BitValues = 65;
		Expect(!MergeD3D12StageSidecars(tooManyRc, badRcOut, err) && Contains(err, "64-DWORD"),
			"negative: root-constant contract num32BitValues exceeding root budget rejected", err);

		// N7: root DWORD overflow from 70 distinct register spaces in one compiled PS.
		{
			std::ostringstream hs;
			for (int i = 0; i < 70; ++i)
				hs << "Texture2D<float4> tex_" << i << " : register(t" << i << ", space" << i << ");\n";
			hs << "SamplerState smp : register(s0, space0);\n";
			hs << "float4 main(float2 uv : TEXCOORD0) : SV_Target0 { float4 acc = 0;\n";
			for (int i = 0; i < 70; ++i)
				hs << "  acc += tex_" << i << ".Sample(smp, uv);\n";
			hs << "  return acc; }\n";
			std::vector<uint8_t> manyBytes;
			bool manyComp = CompileSigned(ctx, hs.str(), L"ps_6_0", L"main", manyBytes, err);
			D3D12StageSidecarInput manyIn = makeRawIn(manyBytes, D3D12_SIDECAR_STAGE_FRAGMENT, "ps_6_0", "main");
			manyIn.expectedSpace = 1;
			D3D12ShaderStageSidecar manyStage;
			bool manyRef = manyComp && ReflectD3D12StageSidecar(manyIn, manyStage, err);
			Expect(manyRef, "negative setup: 70-space PS reflects cleanly", manyRef ? "" : err);
			if (manyRef)
			{
				D3D12SidecarMergeInput manyMerge;
				manyMerge.stages = { manyStage };
				D3D12ShaderSidecar manyOut;
				Expect(!MergeD3D12StageSidecars(manyMerge, manyOut, err) && Contains(err, "root DWORD overflow"),
					"negative: 70 descriptor tables exceed 64 root DWORD budget at merge", err);
			}
		}

		// N8: descriptor budget overflow (CBV_SRV_UAV and sampler budgets) on compiled PS.
		{
			std::ostringstream hs;
			hs << "cbuffer C : register(b0, space1) { float4 k; };\n";
			for (int i = 0; i < 24; ++i)
				hs << "Texture2D<float4> d_tex" << i << " : register(t" << i << ", space1);\n";
			for (int i = 0; i < 8; ++i)
				hs << "SamplerState d_smp" << i << " : register(s" << i << ", space1);\n";
			hs << "float4 main(float2 uv : TEXCOORD0) : SV_Target0 { float4 acc = k;\n";
			for (int i = 0; i < 24; ++i)
				hs << "  acc += d_tex" << i << ".Sample(d_smp" << (i % 8) << ", uv);\n";
			hs << "  return acc; }\n";
			std::vector<uint8_t> manyDescBytes;
			bool descComp = CompileSigned(ctx, hs.str(), L"ps_6_0", L"main", manyDescBytes, err);
			D3D12StageSidecarInput descIn = makeRawIn(manyDescBytes, D3D12_SIDECAR_STAGE_FRAGMENT, "ps_6_0", "main");
			D3D12ShaderStageSidecar descStage;
			bool descRef = descComp && ReflectD3D12StageSidecar(descIn, descStage, err);
			Expect(descRef, "negative setup: 24 SRV / 8 sampler PS reflects cleanly", descRef ? "" : err);
			if (descRef)
			{
				D3D12SidecarMergeInput baseM;
				baseM.stages = { descStage };
				D3D12ShaderSidecar okOut;
				Expect(MergeD3D12StageSidecars(baseM, okOut, err),
					"negative control: descriptor-heavy layout passes default hardware budgets", err);
				D3D12SidecarMergeInput tightCsu = baseM;
				tightCsu.limits.maxCbvSrvUavDescriptors = 16;
				Expect(!MergeD3D12StageSidecars(tightCsu, okOut, err) && Contains(err, "CBV/SRV/UAV descriptors"),
					"negative: CBV/SRV/UAV descriptor budget overflow rejected", err);
				D3D12SidecarMergeInput tightSmp = baseM;
				tightSmp.limits.maxSamplerDescriptors = 4;
				Expect(!MergeD3D12StageSidecars(tightSmp, okOut, err) && Contains(err, "sampler descriptors"),
					"negative: sampler descriptor budget overflow rejected", err);
			}
		}

		// Pure merge default-conflict rejection on shared CBV.
		{
			D3D12SidecarMergeInput dIn;
			D3D12ShaderStageSidecar a = vsStage, b = vsStage;
			b.stage = D3D12_SIDECAR_STAGE_FRAGMENT;
			b.stageVisibility = D3D12_SIDECAR_STAGE_FRAGMENT;
			b.profile = "ps_6_0";
			b.shaderVersion = 0x60;
			D3D12SidecarResource sharedCb;
			for (const auto &r : vsStage.resources) if (r.ns == 'b' && r.isGlobals) sharedCb = r;
			a.resources = { sharedCb };
			a.samplerPairs.clear();
			b.resources = { sharedCb };
			b.samplerPairs.clear();
			for (auto &r : b.resources) r.stageVisibility = D3D12_SIDECAR_STAGE_FRAGMENT;
			for (auto &r : a.resources) r.stageVisibility = D3D12_SIDECAR_STAGE_VERTEX;
			for (auto &m : b.resources[0].members) if (m.logicalName == "ambient_factor") m.defaultBytes = FloatBytes({ 2.0f });
			for (auto &m : a.resources[0].members) if (m.logicalName == "ambient_factor") m.defaultBytes = FloatBytes({ 0.25f });
			// Shared resource must share space to merge: put both at space0.
			b.resources[0].space = 0;
			dIn.stages = { a, b };
			D3D12ShaderSidecar outM;
			Expect(!MergeD3D12StageSidecars(dIn, outM, err) && Contains(err, "conflicting defaults"),
				"negative: conflicting source defaults for shared CBV member rejected", err);
		}

		return true;
	}
#endif

	bool RunRuntimeOnlySuite(const std::filesystem::path &reflPath)
	{
		const bool noCompilerLoaded = GetModuleHandleW(L"dxcompiler.dll") == nullptr &&
			GetModuleHandleW(L"dxil.dll") == nullptr;
		Expect(noCompilerLoaded, "packaged runtime: dxcompiler.dll and dxil.dll are not loaded at start");

		std::ifstream f(reflPath.string(), std::ios::binary | std::ios::ate);
		if (!f)
		{
			Expect(false, "runtime: open .refl produced by compiler suite", reflPath.string());
			return false;
		}
		const size_t size = static_cast<size_t>(f.tellg());
		f.seekg(0);
		std::vector<unsigned char> bytes(size);
		f.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));

		D3D12ShaderSidecar sidecar;
		std::string err;
		bool ok = DeserializeD3D12Sidecar(bytes, sidecar, err);
		Expect(ok, "runtime: DeserializeD3D12Sidecar validates final sidecar without DXC", err);
		if (ok)
		{
			D3D12RootLayout layout;
			std::string lerr;
			bool built = BuildD3D12RootLayout(sidecar, layout, lerr) &&
				SerializeRootLayoutToD3d12(layout, lerr) &&
				ValidateD3D12Sidecar(sidecar, err) &&
				SerializeD3D12Sidecar(sidecar) == bytes;
			Expect(built, "runtime: root layout validation, native root signature serialization, deterministic reserialize", lerr + err);
		}
		{
			D3D12StageSidecarInput in;
			D3D12ShaderStageSidecar s;
			Expect(!ReflectD3D12StageSidecar(in, s, err), "runtime: ReflectD3D12StageSidecar unavailable without FURY_WITH_DXC", err);
		}
		RunPureNegativeTests(sidecar);
		const bool stillNoCompiler = GetModuleHandleW(L"dxcompiler.dll") == nullptr &&
			GetModuleHandleW(L"dxil.dll") == nullptr;
		Expect(stillNoCompiler, "packaged runtime: DXC DLLs never loaded during sidecar validation/merge/seed");
		return g_failed == 0;
	}
}

int main(int argc, char **argv)
{
	std::filesystem::path artifactDir = std::filesystem::current_path() / "d3d12_sidecar_artifacts";
	std::filesystem::path reflPath;
	for (int i = 1; i < argc; ++i)
	{
		const std::string a = argv[i];
		if (a == "--artifact-dir" && i + 1 < argc) artifactDir = argv[++i];
		else if (a == "--refl" && i + 1 < argc) reflPath = argv[++i];
	}

#if FURY_SIDE_CAR_TEST_DXC
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	D3D12ShaderSidecar validMerged;
	RunDxcSuite(artifactDir, validMerged);
	if (validMerged.stages.empty())
	{
		++g_failed;
		std::printf("[FAIL] compiler suite produced no merged sidecar\n");
	}
	else
	{
		RunPureNegativeTests(validMerged);
	}
	CoUninitialize();
	std::printf("SUMMARY passed=%d failed=%d result=%s\n", g_passed, g_failed, g_failed == 0 ? "PASS" : "FAIL");
	return g_failed == 0 ? 0 : 1;
#else
	if (reflPath.empty()) reflPath = artifactDir / "gbuffer_merged.refl";
	return RunRuntimeOnlySuite(reflPath) ? 0 : 1;
#endif
}
