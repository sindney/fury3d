#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "Fury/Log.h"
#include "Fury/ClusterGrid.h"
#include "Fury/Shader.h"
#include "Fury/Platform/PlatformWindow.h"
#include "Fury/RHI/D3D12/D3D12CommandList.h"
#include "Fury/RHI/D3D12/D3D12Indirect.h"
#include "Fury/RHI/D3D12/D3D12Resources.h"
#include "Fury/RHI/D3D12/D3D12Textures.h"
#include "Fury/RHI/D3D12/RHID3D12Device.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/RHIDevice.h"

#if !FURY_RHI_D3D12
#error "D3D12CommandStateTests requires FURY_RHI_D3D12=1"
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace fury
{
	RHIDevice *CreateD3D12Device(const RHIWindowInfo &window);
}

namespace
{
	using Microsoft::WRL::ComPtr;
	using namespace fury;

	int g_Failures = 0;
	int g_Checks = 0;
	std::string g_Phase;
	std::ostringstream g_Evidence;

	void RecordEvidence(const std::string &line)
	{
		std::cout << line << std::endl;
		g_Evidence << line << "\n";
	}

	void CheckAt(bool condition, const char *expr, int line)
	{
		if (condition) { ++g_Checks; return; }
		++g_Failures;
		std::ostringstream os;
		os << "FAILED [" << g_Phase << "] (line " << line << "): " << expr;
		RecordEvidence(os.str());
	}

	void CheckMsg(bool condition, const std::string &msg)
	{
		if (condition) { ++g_Checks; return; }
		++g_Failures;
		RecordEvidence("FAILED [" + g_Phase + "]: " + msg);
	}

#define CHECK(expr) CheckAt((expr), #expr, __LINE__)

	void Phase(const std::string &name)
	{
		g_Phase = name;
		RecordEvidence("phase=" + name);
	}

	void Pump(PlatformWindow *window)
	{
		if (!window) return;
		PlatformEvent ev;
		while (window->PollEvent(ev)) {}
	}

	bool VerifyHardwareAdapter(RHID3D12Device *device)
	{
		ID3D12Device *native = device->GetNativeDevice();
		CHECK(native != nullptr);
		if (!native) return false;
		const LUID luid = native->GetAdapterLuid();
		ComPtr<IDXGIFactory1> factory;
		CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
		bool matched = false;
		DXGI_ADAPTER_DESC1 desc = {};
		if (factory)
		{
			for (UINT i = 0;; ++i)
			{
				ComPtr<IDXGIAdapter1> adapter;
				if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
				DXGI_ADAPTER_DESC1 candidate = {};
				adapter->GetDesc1(&candidate);
				if (candidate.AdapterLuid.LowPart == luid.LowPart
					&& candidate.AdapterLuid.HighPart == luid.HighPart)
				{
					matched = true;
					desc = candidate;
					break;
				}
			}
		}
		const bool software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0
			|| (desc.VendorId == 0x1414 && desc.DeviceId == 0x008C);
		CHECK(matched);
		CHECK(!software);
		CHECK(device->GetAdapterName().find("Microsoft Basic Render") == std::string::npos);
		RecordEvidence("adapter=" + device->GetAdapterName() + " vendor=0x" + [&] {
			char b[8]; snprintf(b, sizeof(b), "%04X", desc.VendorId); return std::string(b); }()
			+ " device_id=0x" + [&] {
			char b[8]; snprintf(b, sizeof(b), "%04X", desc.DeviceId); return std::string(b); }()
			+ " software=" + (software ? "true" : "false"));
		return matched && !software;
	}

	void CheckClean(RHID3D12Device *dev, size_t &baseErrors, size_t &baseMsgs, const std::string &label)
	{
		const size_t errors = dev->GetValidationErrorCount();
		if (errors != baseErrors)
		{
			const auto msgs = dev->GetValidationMessages();
			std::string dump;
			const size_t start = std::min(baseMsgs, msgs.size());
			for (size_t i = start; i < msgs.size() && i < start + 6; ++i) dump += "\n  " + msgs[i];
			CheckMsg(false, label + " D3D12 validation errors " + std::to_string(baseErrors) + " -> "
				+ std::to_string(errors) + dump);
		}
		else
		{
			CheckMsg(true, "");
		}
		CheckMsg(!dev->HasDeviceFailed(), label + " device not failed");
		baseErrors = errors;
		baseMsgs = dev->GetValidationMessages().size();
	}

	void BeginF(RHID3D12Device *dev)
	{
		dev->BeginFrame();
		CHECK(dev->IsFrameActive());
	}

	void EndF(RHID3D12Device *dev, PlatformWindow *win)
	{
		if (dev->IsFrameActive()) dev->EndFrame();
		CHECK(!dev->IsFrameActive());
		dev->Present();
		Pump(win);
	}

	RHIPixelData ReadTex(RHID3D12Device *dev, const RHITextureRef &tex, const std::string &label)
	{
		RHIPixelData px;
		const bool ok = dev->Readback(tex, px);
		CheckMsg(ok && px.Width > 0 && px.Height > 0
			&& px.Pixels.size() >= static_cast<size_t>(px.Width) * px.Height * std::max(1, px.Depth) * 4,
			label + " texture readback valid");
		return px;
	}

	bool MatchPixel(const RHIPixelData &px, int slice, int x, int y, int r, int g, int b, int tol)
	{
		if (x < 0 || y < 0 || x >= px.Width || y >= px.Height || slice < 0 || slice >= std::max(1, px.Depth))
			return false;
		const size_t idx = (static_cast<size_t>(slice) * px.Height * px.Width
			+ static_cast<size_t>(y) * px.Width + static_cast<size_t>(x)) * 4;
		if (idx + 3 >= px.Pixels.size()) return false;
		return std::abs(int(px.Pixels[idx]) - r) <= tol
			&& std::abs(int(px.Pixels[idx + 1]) - g) <= tol
			&& std::abs(int(px.Pixels[idx + 2]) - b) <= tol;
	}

	void CheckRect(const RHIPixelData &px, int slice, int x0, int y0, int x1, int y1,
		int r, int g, int b, const std::string &label, int tol = 2)
	{
		int bad = 0;
		int fx = -1, fy = -1, fr = 0, fg = 0, fb = 0;
		for (int y = y0; y < y1; ++y)
			for (int x = x0; x < x1; ++x)
			{
				if (!MatchPixel(px, slice, x, y, r, g, b, tol))
				{
					const size_t idx = (static_cast<size_t>(std::max(0, slice)) * px.Height * px.Width
						+ static_cast<size_t>(y) * px.Width + static_cast<size_t>(x)) * 4;
					if (bad == 0 && idx + 2 < px.Pixels.size())
					{
						fx = x; fy = y;
						fr = px.Pixels[idx]; fg = px.Pixels[idx + 1]; fb = px.Pixels[idx + 2];
					}
					++bad;
				}
			}
		if (bad > 0)
		{
			std::ostringstream os;
			os << label << ": " << bad << " mismatched px in rect (" << x0 << "," << y0 << "," << x1
				<< "," << y1 << ") slice " << slice << ", first (" << fx << "," << fy << ") got ("
				<< fr << "," << fg << "," << fb << ") want (" << r << "," << g << "," << b << ")";
			CheckMsg(false, os.str());
		}
		else CheckMsg(true, "");
	}

	void CheckPx(const RHIPixelData &px, int x, int y, int r, int g, int b, const std::string &label, int tol = 2)
	{
		CheckRect(px, 0, x, y, x + 1, y + 1, r, g, b, label, tol);
	}

	float PxNdc(float xPx, float width) { return 2.0f * xPx / width - 1.0f; }
	float PyNdc(float yRow, float height) { return 2.0f * yRow / height - 1.0f; }

	RHIVertexAttribute Attr(const std::string &name, RHIVertexFormat fmt, unsigned int stride,
		int location, unsigned int stream, unsigned int offset = 0, unsigned int divisor = 0,
		bool constantFill = false)
	{
		RHIVertexAttribute a;
		a.Name = name;
		a.Format = fmt;
		a.Offset = offset;
		a.Stride = stride;
		a.Divisor = divisor;
		a.Location = location;
		a.Stream = stream;
		a.ConstantFill = constantFill;
		return a;
	}

	RHIShaderBlob SourceBlob(const char *text)
	{
		RHIShaderBlob blob;
		blob.Data.assign(reinterpret_cast<const unsigned char *>(text),
			reinterpret_cast<const unsigned char *>(text) + std::strlen(text));
		blob.IsSource = true;
		return blob;
	}

	RHIShaderModuleRef MakeModule(RHID3D12Device *dev, const std::string &name,
		const char *vs, const char *fs)
	{
		auto m = dev->CreateShaderModule(name, SourceBlob(vs), SourceBlob(fs), RHIShaderBlob{});
		CheckMsg(m != nullptr && m->IsValid(), name + " shader module compiled and valid");
		return m;
	}

	RHIGraphicsPipelineRef MakePipe(RHID3D12Device *dev, const std::string &name,
		const RHIShaderModuleRef &mod, const std::vector<RHIVertexAttribute> &attrs,
		bool depthTest = false, bool depthWrite = false)
	{
		if (!mod) return nullptr;
		RHIGraphicsPipelineDesc desc;
		desc.Name = name;
		desc.DepthTest = depthTest;
		desc.DepthWrite = depthWrite;
		desc.DepthFunc = CompareMode::LESS;
		desc.Blend = BlendMode::REPLACE;
		desc.Cull = CullMode::NONE;
		desc.Primitive = RHIPrimitiveMode::TRIANGLES;
		desc.VertexAttributes = attrs;
		auto p = dev->CreateGraphicsPipeline(desc, mod);
		CheckMsg(p != nullptr, name + " graphics pipeline created");
		return p;
	}

	struct Target2D
	{
		RHITextureRef Color;
		RHITextureRef Depth;
		RHIRenderTargetSetRef Set;
	};

	RHITextureRef MakeColorTex(RHID3D12Device *dev, const std::string &name, int w, int h,
		int mips = 1, int layers = 1, TextureType type = TextureType::TEXTURE_2D, bool rt = true)
	{
		RHITextureDesc desc;
		desc.Name = name;
		desc.Type = type;
		desc.Format = TextureFormat::RGBA8;
		desc.Width = w;
		desc.Height = h;
		desc.Depth = layers;
		desc.MipLevels = mips;
		desc.RenderTarget = rt;
		desc.Sampler.Filter = FilterMode::NEAREST;
		desc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
		auto tex = dev->CreateTexture(desc);
		CheckMsg(tex != nullptr, name + " color texture created");
		return tex;
	}

	RHITextureRef MakeDepthTex(RHID3D12Device *dev, const std::string &name, int w, int h,
		int mips = 1, int layers = 1, TextureType type = TextureType::TEXTURE_2D)
	{
		RHITextureDesc desc;
		desc.Name = name;
		desc.Type = type;
		desc.Format = TextureFormat::DEPTH32F;
		desc.Width = w;
		desc.Height = h;
		desc.Depth = layers;
		desc.MipLevels = mips;
		desc.RenderTarget = true;
		desc.Sampler.Filter = FilterMode::NEAREST;
		desc.Sampler.Wrap = WrapMode::CLAMP_TO_EDGE;
		auto tex = dev->CreateTexture(desc);
		CheckMsg(tex != nullptr, name + " depth texture created");
		return tex;
	}

	Target2D MakeTarget2D(RHID3D12Device *dev, const std::string &name, int w, int h,
		int mips = 1, int mip = 0)
	{
		Target2D t;
		t.Color = MakeColorTex(dev, name + ".color", w, h, mips, 1, TextureType::TEXTURE_2D, true);
		t.Depth = MakeDepthTex(dev, name + ".depth", w, h, mips, 1, TextureType::TEXTURE_2D);
		RHIRenderTargetSetDesc td;
		td.Colors.resize(1);
		td.Colors[0].Texture = t.Color;
		td.Colors[0].MipLevel = mip;
		td.Colors[0].Layer = 0;
		td.HasDepth = true;
		td.Depth.Texture = t.Depth;
		td.Depth.MipLevel = mip;
		td.Depth.Layer = 0;
		t.Set = dev->CreateRenderTargetSet(td);
		CheckMsg(t.Set != nullptr, name + " render target set created");
		if (t.Set) CheckMsg(t.Set->GetWidth() == std::max(1, w >> mip)
			&& t.Set->GetHeight() == std::max(1, h >> mip), name + " target extent matches mip");
		return t;
	}

	RHITextureRef MakeSolidTex(RHID3D12Device *dev, const std::string &name, int r, int g, int b)
	{
		auto tex = MakeColorTex(dev, name, 1, 1, 1, 1, TextureType::TEXTURE_2D, false);
		const unsigned char px[4] = { static_cast<unsigned char>(r), static_cast<unsigned char>(g),
			static_cast<unsigned char>(b), 255 };
		if (tex) dev->UpdateTexture(tex, px, sizeof(px), 0, -1);
		return tex;
	}

	RHIBufferRef MakeBuf(RHID3D12Device *dev, const std::string &name, RHIBufferType type,
		size_t bytes, unsigned int stride, const void *data,
		RHIBufferUsage usage = RHIBufferUsage::STATIC)
	{
		RHIBufferDesc desc;
		desc.Name = name;
		desc.Type = type;
		desc.Usage = usage;
		desc.Size = static_cast<uint32_t>(bytes);
		desc.Stride = stride;
		auto b = dev->CreateBuffer(desc, data);
		CheckMsg(b != nullptr, name + " buffer created");
		return b;
	}

	void FillScissor(RHICommandList *cmd, const RHIBufferRef &quadVB, int x, int y, int w, int h)
	{
		cmd->SetVertexBuffer(quadVB, 0);
		cmd->SetScissor(true, x, y, w, h);
		cmd->Draw(6);
	}

	struct SimRGB { float r, g, b; };

	struct SimDraw
	{
		float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
		BlendMode blend = BlendMode::REPLACE;
		bool colorWrite = true;
		CompareMode depthFunc = CompareMode::LESS;
		bool depthTest = false, depthWrite = false;
		float z = 0.0f;
		bool scissor = false;
		int sx = 0, sy = 0, sw = 0, sh = 0;
	};

	// CPU reference for full-NDC quad draws on an offscreen target (viewport and scissor in D3D12 rows).
	struct SimCanvas
	{
		int W, H;
		int vx = 0, vy = 0, vw, vh;
		std::vector<SimRGB> C;
		std::vector<float> D;

		SimCanvas(int w, int h, SimRGB clear) : W(w), H(h), vw(w), vh(h), C(w * h, clear), D(w * h, 1.0f) {}

		static float Clamp01(float v) { return std::max(0.0f, std::min(1.0f, v)); }

		static bool DepthPass(CompareMode m, float z, float d)
		{
			switch (m)
			{
			case CompareMode::LESS: return z < d;
			case CompareMode::GREATER: return z > d;
			case CompareMode::ALWAYS: return true;
			case CompareMode::LEQUAL: return z <= d;
			default: return z == d;
			}
		}

		static float Blend(BlendMode m, float s, float d, float a)
		{
			if (m == BlendMode::REPLACE) return s;
			if (m == BlendMode::ALPHA) return s * a + d * (1.0f - a);
			if (m == BlendMode::ADD) return s + d;
			return s;
		}

		void Viewport(int x, int y, int w, int h) { vx = x; vy = y; vw = w; vh = h; }

		void Apply(const SimDraw &sd)
		{
			int x0 = std::max(0, vx), y0 = std::max(0, vy);
			int x1 = std::min(W, vx + vw), y1 = std::min(H, vy + vh);
			if (sd.scissor)
			{
				x0 = std::max(x0, sd.sx); y0 = std::max(y0, sd.sy);
				x1 = std::min(x1, sd.sx + sd.sw); y1 = std::min(y1, sd.sy + sd.sh);
			}
			for (int y = y0; y < y1; ++y)
				for (int x = x0; x < x1; ++x)
				{
					const size_t i = static_cast<size_t>(y) * W + x;
					if (sd.depthTest)
					{
						if (!DepthPass(sd.depthFunc, sd.z, D[i])) continue;
						if (sd.depthWrite) D[i] = sd.z;
					}
					if (!sd.colorWrite) continue;
					C[i].r = Clamp01(Blend(sd.blend, sd.r, C[i].r, sd.a));
					C[i].g = Clamp01(Blend(sd.blend, sd.g, C[i].g, sd.a));
					C[i].b = Clamp01(Blend(sd.blend, sd.b, C[i].b, sd.a));
				}
		}

		void Compare(const RHIPixelData &px, float tolBytes, const std::string &label) const
		{
			int bad = 0;
			std::string first;
			if (px.Width != W || px.Height != H
				|| px.Pixels.size() < static_cast<size_t>(W) * H * 4)
			{
				CheckMsg(false, label + " unexpected readback extent");
				return;
			}
			for (int y = 0; y < H; ++y)
				for (int x = 0; x < W; ++x)
				{
					const size_t i = (static_cast<size_t>(y) * W + x) * 4;
					const float want[3] = { C[y * W + x].r * 255.0f, C[y * W + x].g * 255.0f,
						C[y * W + x].b * 255.0f };
					bool ok = true;
					for (int c = 0; c < 3; ++c)
						if (std::abs(static_cast<float>(px.Pixels[i + c]) - want[c]) > tolBytes) ok = false;
					if (!ok)
					{
						if (bad == 0)
						{
							std::ostringstream os;
							os << "first mismatch at (" << x << "," << y << ") got ("
								<< int(px.Pixels[i]) << "," << int(px.Pixels[i + 1]) << ","
								<< int(px.Pixels[i + 2]) << ") want ~(" << want[0] << "," << want[1]
								<< "," << want[2] << ")";
							first = os.str();
						}
						++bad;
					}
				}
			CheckMsg(bad == 0, label + ": " + std::to_string(bad) + " px mismatched; " + first);
		}
	};

	const char *kVSPos = R"GLSL(#version 430 core
layout(location = 0) in vec3 vertex_position;
uniform float u_z = 0.0;
void main()
{
    gl_Position = vec4(vertex_position.xy, u_z, 1.0);
}
)GLSL";

	const char *kFSSolid = R"GLSL(#version 430 core
layout(location = 0) out vec4 fragment_output;
uniform vec4 u_color = vec4(0.25, 0.5, 0.75, 1.0);
uniform float u_optimized_out = 7.0;
void main()
{
    fragment_output = u_color;
}
)GLSL";

	const char *kFSFragDepth = R"GLSL(#version 430 core
layout(location = 0) out vec4 fragment_output;
uniform vec4 u_color = vec4(0.25, 0.5, 0.75, 1.0);
uniform float u_frag_depth = 0.5;
void main()
{
    fragment_output = u_color;
    gl_FragDepth = u_frag_depth;
}
)GLSL";

	const char *kFSAlt = R"GLSL(#version 430 core
layout(location = 0) out vec4 fragment_output;
uniform vec4 u_alt_color = vec4(0.0, 1.0, 0.0, 1.0);
void main()
{
    fragment_output = u_alt_color;
}
)GLSL";

	const char *kVSTex = R"GLSL(#version 430 core
layout(location = 0) in vec3 vertex_position;
layout(location = 0) out vec2 v_uv;
void main()
{
    v_uv = vertex_position.xy * 0.5 + 0.5;
    gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}
)GLSL";

	const char *kFSTex = R"GLSL(#version 430 core
uniform sampler2D u_mat;
uniform sampler2D u_fb;
uniform vec4 u_mul = vec4(1.0, 1.0, 1.0, 1.0);
uniform vec4 u_add = vec4(0.0, 0.0, 0.0, 0.0);
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragment_output;
void main()
{
    vec3 c = texture(u_mat, v_uv).rgb * u_mul.rgb + texture(u_fb, v_uv).rgb * u_add.rgb;
    fragment_output = vec4(c, 1.0);
}
)GLSL";

	const char *kVSBoth = R"GLSL(#version 430 core
layout(location = 0) in vec3 vertex_position;
uniform vec4 u_both = vec4(1.0, 1.0, 1.0, 1.0);
void main()
{
    gl_Position = vec4(vertex_position.x * u_both.w, vertex_position.y, 0.0, 1.0);
}
)GLSL";

	const char *kFSBoth = R"GLSL(#version 430 core
uniform vec4 u_both = vec4(1.0, 1.0, 1.0, 1.0);
layout(location = 0) out vec4 fragment_output;
void main()
{
    fragment_output = vec4(u_both.xyz, 1.0);
}
)GLSL";

	const char *kVSAttr = R"GLSL(#version 430 core
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 i_data;
layout(location = 2) in vec4 a_cf;
layout(location = 0) out vec3 v_rgb;
void main()
{
    gl_Position = vec4(a_pos.x * 0.3 + i_data.x, a_pos.y, 0.0, 1.0);
    v_rgb = vec3(i_data.y, i_data.z, a_cf.w) + a_cf.xyz;
}
)GLSL";

	const char *kVSIndirect = R"GLSL(#version 430 core
layout(location = 0) in vec3 vertex_position;
layout(push_constant) uniform VisibleRecordRoot { uint visible_record_id; };
layout(std430, binding = 0) readonly buffer VisibleRecords { vec4 colors[]; };
layout(location = 0) out vec3 v_rgb;
void main()
{
    vec2 p = vertex_position.xy * 0.45;
    p.x += visible_record_id == 2u ? 0.0 : (gl_VertexIndex < 3 ? -0.5 : 0.5);
    gl_Position = vec4(p, 0.0, 1.0);
    v_rgb = colors[visible_record_id].rgb;
}
)GLSL";

	const char *kVSSkinned = R"GLSL(#version 430 core
layout(location = 0) in vec3 vertex_position;
layout(location = 1) in uvec4 bone_ids;
layout(location = 2) in vec4 bone_weights;
uniform mat4 bone_matrices[2];
layout(location = 0) out vec3 v_rgb;
void main()
{
    mat4 skin = bone_matrices[bone_ids.x] * bone_weights.x
        + bone_matrices[bone_ids.y] * bone_weights.y;
    gl_Position = skin * vec4(vertex_position, 1.0);
    v_rgb = vec3(bone_weights.xy, 0.25);
}
)GLSL";

	const char *kFSAttr = R"GLSL(#version 430 core
layout(location = 0) in vec3 v_rgb;
layout(location = 0) out vec4 fragment_output;
void main()
{
    fragment_output = vec4(v_rgb, 1.0);
}
)GLSL";

	const char *kFSMip1 = R"GLSL(#version 430 core
uniform sampler2D uSrc;
layout(location = 0) out vec4 fragment_output;
void main()
{
    float u = (floor(gl_FragCoord.x) + 0.5) / 16.0;
    fragment_output = textureLod(uSrc, vec2(u, 0.5), 1.0);
}
)GLSL";

	const char *kCSCompute = R"GLSL(#version 430 core
#ifdef COMPUTE_SHADER
layout(local_size_x = 16, local_size_y = 1, local_size_z = 1) in;
layout(std430, binding = 0) readonly buffer InData { uint inVals[]; };
layout(std430, binding = 1) buffer OutData { uint outVals[]; };
uniform int uScale = 2;
uniform int uBias = 0;
void main()
{
    uint i = gl_GlobalInvocationID.x;
    if (i >= 32u) return;
    outVals[i] = inVals[i] * uint(uScale) + uint(uBias);
}
#endif
)GLSL";

	const char *kFSGfxStorage = R"GLSL(#version 430 core
layout(std430, binding = 0) readonly buffer GfxVals { uint gfxValues[]; };
layout(location = 0) out vec4 fragment_output;
void main()
{
    int idx = int(floor(gl_FragCoord.x));
    uint v = gfxValues[idx];
    fragment_output = vec4(float(v) / 255.0, 0.0, 0.0, 1.0);
}
)GLSL";

	struct Fixtures
	{
		RHIShaderModuleRef SolidMod;
		RHIShaderModuleRef AltMod;
		RHIShaderModuleRef TexMod;
		RHIShaderModuleRef BothMod;
		RHIShaderModuleRef AttrMod;
		RHIShaderModuleRef Mip1Mod;
		RHIShaderModuleRef GfxStorageMod;
		RHIShaderModuleRef ComputeMod;
		RHIGraphicsPipelineRef SolidPipe;
		RHIGraphicsPipelineRef DepthPipe;
		RHIGraphicsPipelineRef TexPipe;
		RHIGraphicsPipelineRef BothPipe;
		RHIGraphicsPipelineRef AttrPipe;
		RHIGraphicsPipelineRef Mip1Pipe;
		RHIGraphicsPipelineRef GfxStoragePipe;
		RHIBufferRef QuadVB;
		RHIBufferRef QuadIB;
		RHITextureRef RedTex;
		RHITextureRef GreenTex;
		RHITextureRef BlueTex;
		RHITextureRef CyanTex;
	};

	Fixtures MakeFixtures(RHID3D12Device *dev)
	{
		Fixtures f;
		f.SolidMod = MakeModule(dev, "CS_Solid", kVSPos, kFSSolid);
		f.AltMod = MakeModule(dev, "CS_Alt", kVSPos, kFSAlt);
		f.TexMod = MakeModule(dev, "CS_Tex", kVSTex, kFSTex);
		f.BothMod = MakeModule(dev, "CS_Both", kVSBoth, kFSBoth);
		f.AttrMod = MakeModule(dev, "CS_Attr", kVSAttr, kFSAttr);
		f.Mip1Mod = MakeModule(dev, "CS_Mip1", kVSTex, kFSMip1);
		f.GfxStorageMod = MakeModule(dev, "CS_GfxStorage", kVSPos, kFSGfxStorage);

		RHIShaderBlob csBlob = SourceBlob(kCSCompute);
		f.ComputeMod = dev->CreateComputeModule("CS_Compute", csBlob);
		CheckMsg(f.ComputeMod != nullptr && f.ComputeMod->IsValid(), "compute module compiled and valid");

		const auto posAttr = std::vector<RHIVertexAttribute>{
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0) };
		f.SolidPipe = MakePipe(dev, "CS_SolidPipe", f.SolidMod, posAttr);
		f.DepthPipe = MakePipe(dev, "CS_DepthPipe", f.SolidMod, posAttr, true, true);
		f.TexPipe = MakePipe(dev, "CS_TexPipe", f.TexMod, posAttr);
		f.BothPipe = MakePipe(dev, "CS_BothPipe", f.BothMod, posAttr);
		f.Mip1Pipe = MakePipe(dev, "CS_Mip1Pipe", f.Mip1Mod, posAttr);
		f.GfxStoragePipe = MakePipe(dev, "CS_GfxStoragePipe", f.GfxStorageMod, posAttr);
		f.AttrPipe = MakePipe(dev, "CS_AttrPipe", f.AttrMod, {
			Attr("a_pos", RHIVertexFormat::FLOAT3, 12, 0, 0),
			Attr("i_data", RHIVertexFormat::FLOAT4, 16, 1, 1, 0, 1),
			Attr("a_cf", RHIVertexFormat::FLOAT4, 16, 2, 2, 0, 0, true)
		});

		const float quad[18] = { -1, -1, 0, 1, -1, 0, 1, 1, 0, -1, -1, 0, 1, 1, 0, -1, 1, 0 };
		f.QuadVB = MakeBuf(dev, "CS_QuadVB", RHIBufferType::VERTEX, sizeof(quad), 12, quad);
		const uint32_t idx[6] = { 0, 1, 2, 3, 4, 5 };
		f.QuadIB = MakeBuf(dev, "CS_QuadIB", RHIBufferType::INDEX, sizeof(idx), 0, idx);
		f.RedTex = MakeSolidTex(dev, "CS_TexRed", 255, 0, 0);
		f.GreenTex = MakeSolidTex(dev, "CS_TexGreen", 0, 255, 0);
		f.BlueTex = MakeSolidTex(dev, "CS_TexBlue", 0, 0, 255);
		f.CyanTex = MakeSolidTex(dev, "CS_TexCyan", 0, 255, 255);
		return f;
	}

	// 1: per-draw CBVs, multi-frame descriptors, defaults, stage-shared uniform, fallbacks.
	void TestUniformsAndDescriptors(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("uniforms_descriptors_fallbacks");
		auto texDefMod = MakeModule(dev, "CS_TexDefaultSeed", kVSTex, kFSTex);
		auto texDefPipe = MakePipe(dev, "CS_TexDefaultPipe", texDefMod,
			{ Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0) });
		Target2D rt = MakeTarget2D(dev, "CS_CBV_RT", 64, 64);
		Target2D bothA = MakeTarget2D(dev, "CS_BothDefault", 64, 64);
		Target2D bothB = MakeTarget2D(dev, "CS_BothWritten", 64, 64);
		auto *cmd = dev->GetCommandList();
		CHECK(cmd != nullptr);

		BeginF(dev);
		SimCanvas sim(64, 64, { 0, 0, 0 });
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		// Default-seeded shadows on fresh module; u_fb never bound yet on this command list.
		cmd->SetPipeline(texDefPipe);
		cmd->SetTexture("u_mat", fx.CyanTex);
		FillScissor(cmd, fx.QuadVB, 32, 32, 32, 32);
		sim.Apply({ 0.0f, 1.0f, 1.0f, 1.0f, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0.0f, true, 32, 32, 32, 32 });

		// Same pipeline, u_fb still never bound: G channel comes only from fallback white texture.
		cmd->SetTexture("u_mat", fx.RedTex);
		cmd->SetUniformFloat("u_mul", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->SetUniformFloat("u_add", 0.0f, 0.5f, 0.0f, 0.0f);
		FillScissor(cmd, fx.QuadVB, 0, 0, 32, 32);
		sim.Apply({ 1.0f, 0.5f, 0.0f, 1.0f, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0.0f, true, 0, 0, 32, 32 });

		// Different pipeline/module: texture and uniform changes, handle-based write on mulHandle.
		cmd->SetPipeline(fx.TexPipe);
		const RHIUniformHandle mulHandle = cmd->ResolveUniform("u_mul");
		CHECK(mulHandle >= 0);
		cmd->SetTexture("u_mat", fx.BlueTex);
		cmd->SetTexture("u_fb", fx.GreenTex);
		cmd->SetUniformFloatAt(mulHandle, 0.0f, 0.0f, 1.0f, 1.0f);
		cmd->SetUniformFloat("u_add", 0.0f, 0.5f, 0.0f, 0.0f);
		FillScissor(cmd, fx.QuadVB, 32, 0, 32, 32);
		sim.Apply({ 0.0f, 0.5f, 1.0f, 1.0f, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0.0f, true, 32, 0, 32, 32 });

		// Null material texture -> white fallback, plus optimized-out and absent uniform no-ops.
		cmd->SetTexture("u_mat", nullptr);
		cmd->SetTexture("u_fb", fx.BlueTex);
		cmd->SetUniformFloat("u_mul", 0.5f, 0.0f, 0.0f, 1.0f);
		cmd->SetUniformFloat("u_add", 0.0f, 0.0f, 0.25f, 1.0f);
		cmd->SetUniformFloat("u_optimized_out", 123.0f);
		cmd->SetUniformFloatAt(cmd->ResolveUniform("u_optimized_out"), 9.0f);
		cmd->SetUniformFloatAt(-1, 55.0f);
		cmd->SetTexture("u_absent_sampler", fx.RedTex);
		FillScissor(cmd, fx.QuadVB, 0, 32, 32, 32);
		sim.Apply({ 0.5f, 0.0f, 0.25f, 1.0f, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0.0f, true, 0, 32, 32, 32 });
		cmd->EndRenderTargets();

		// Stage-shared uniform u_both: default draw then one SetUniformFloat updates VS and FS.
		cmd->BeginRenderTargets(bothA.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.BothPipe);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		cmd->EndRenderTargets();

		cmd->BeginRenderTargets(bothB.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.BothPipe);
		cmd->SetUniformFloat("u_both", 0.25f, 0.5f, 1.0f, 0.5f);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto px = ReadTex(dev, rt.Color, "cbv multi-draw");
		sim.Compare(px, 3.5f, "multi-draw unique CBVs and fallbacks");
		auto pbA = ReadTex(dev, bothA.Color, "stage default");
		auto pbB = ReadTex(dev, bothB.Color, "stage written");
		SimCanvas simA(64, 64, { 1, 1, 1 });
		simA.Compare(pbA, 2.0f, "default u_both full width white");
		SimCanvas simB(64, 64, { 0, 0, 0 });
		simB.Viewport(16, 0, 32, 64);
		simB.Apply({ 0.25f, 0.5f, 1.0f, 1.0f });
		simB.Compare(pbB, 3.5f, "u_both updates both VS and FS");

		// Multi-frame loop across all 3 frame contexts (6 frames = 2 rotations) with per-frame changes.
		struct FrameCase { float mul[4], add[4]; int mat, fb; bool fbNull; };
		const FrameCase cases[6] = {
			{ {1, 0, 0, 1}, {0, 0.25f, 0, 1}, 0, 0, false },
			{ {0, 1, 0, 1}, {0.25f, 0, 0, 1}, 1, 1, false },
			{ {0.5f, 0.5f, 0, 1}, {0, 0, 0.25f, 1}, 2, 2, false },
			{ {0.25f, 0, 1, 1}, {0, 0.5f, 0, 1}, 0, 2, false }, // blue u_fb
			{ {1, 0.25f, 0, 1}, {0, 0, 0.5f, 1}, 1, 2, true },  // null u_fb -> white fallback
			{ {0.5f, 0, 0.25f, 1}, {0.25f, 0.25f, 0, 1}, 2, 0, false },
		};
		const RHITextureRef mats[3] = { fx.RedTex, fx.GreenTex, fx.BlueTex };
		const float mcol[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
		for (int frame = 0; frame < 6; ++frame)
		{
			const FrameCase &fc = cases[frame];
			float mul0[4], add0[4], mul1[4], add1[4];
			for (int k = 0; k < 4; ++k)
			{
				mul0[k] = fc.mul[k]; add0[k] = fc.add[k];
				mul1[k] = fc.mul[(k + 1) % 4]; // deterministic distinct second uniform values
				add1[k] = fc.add[(k + 2) % 4];
			}
			const float fbc[3] = { fc.fbNull ? 1.0f : mcol[fc.fb][0],
				fc.fbNull ? 1.0f : mcol[fc.fb][1], fc.fbNull ? 1.0f : mcol[fc.fb][2] };
			const float mtc[3] = { mcol[fc.mat][0], mcol[fc.mat][1], mcol[fc.mat][2] };

			BeginF(dev);
			SimCanvas fsim(64, 64, { 0, 0, 0 });
			cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
			cmd->SetPipeline(fx.TexPipe);
			cmd->SetTexture("u_mat", mats[fc.mat]);
			cmd->SetTexture("u_fb", fc.fbNull ? nullptr : mats[fc.fb]);
			cmd->SetUniformFloat("u_mul", mul0[0], mul0[1], mul0[2], mul0[3]);
			cmd->SetUniformFloat("u_add", add0[0], add0[1], add0[2], add0[3]);
			FillScissor(cmd, fx.QuadVB, 0, 0, 64, 32);
			fsim.Apply({ mtc[0] * mul0[0] + fbc[0] * add0[0], mtc[1] * mul0[1] + fbc[1] * add0[1],
				mtc[2] * mul0[2] + fbc[2] * add0[2], 1.0f, BlendMode::REPLACE, true,
				CompareMode::LESS, false, false, 0.0f, true, 0, 0, 64, 32 });

			cmd->SetUniformFloat("u_mul", mul1[0], mul1[1], mul1[2], mul1[3]);
			cmd->SetUniformFloat("u_add", add1[0], add1[1], add1[2], add1[3]);
			FillScissor(cmd, fx.QuadVB, 0, 32, 64, 32);
			fsim.Apply({ mtc[0] * mul1[0] + fbc[0] * add1[0], mtc[1] * mul1[1] + fbc[1] * add1[1],
				mtc[2] * mul1[2] + fbc[2] * add1[2], 1.0f, BlendMode::REPLACE, true,
				CompareMode::LESS, false, false, 0.0f, true, 0, 32, 64, 32 });
			cmd->EndRenderTargets();
			EndF(dev, win);

			auto fp = ReadTex(dev, rt.Color, "cbv multi-frame");
			fsim.Compare(fp, 3.5f, "multi-frame frame " + std::to_string(frame) + " distinct CBVs/no stale SRV");
		}
		CheckClean(dev, vErr, vMsg, "uniforms_descriptors_fallbacks");
	}

	// Mid-pass state, PSO isolation/reuse, layouts, dynamic module binding.
	void TestMidPassStateAndLayouts(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		auto mkRect = [](int x, int y, int w, int h, float r, float g, float b, float a) {
			SimDraw sd; sd.r = r; sd.g = g; sd.b = b; sd.a = a;
			sd.scissor = true; sd.sx = x; sd.sy = y; sd.sw = w; sd.sh = h;
			return sd;
		};
		auto *cmd = dev->GetCommandList();

		Phase("mid_pass_raster_blend_colorwrite");
		Target2D rt = MakeTarget2D(dev, "CS_State_RT", 64, 64);
		SimCanvas sim(64, 64, { 0.1f, 0.2f, 0.3f });
		auto prep = [&](const SimDraw &sd) {
			cmd->SetBlendMode(sd.blend);
			cmd->SetDepthState(sd.depthFunc, sd.depthTest, sd.depthWrite);
			cmd->SetColorWriteEnabled(sd.colorWrite);
			cmd->SetScissor(sd.scissor, sd.sx, sd.sy, sd.sw, sd.sh);
			cmd->SetUniformFloat("u_color", sd.r, sd.g, sd.b, sd.a);
			cmd->SetVertexBuffer(fx.QuadVB, 0);
		};

		BeginF(dev);
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0.1f, 0.2f, 0.3f, 1.0f));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetIndexBuffer(fx.QuadIB);

		// Direct, indexed, instanced draw calls with scissor rects.
		SimDraw sd = mkRect(0, 0, 16, 16, 1, 0, 0, 1);
		prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(16, 0, 16, 16, 0, 1, 0, 1);
		prep(sd); sim.Apply(sd); cmd->DrawIndexed(6);
		sd = mkRect(32, 0, 16, 16, 0, 0, 1, 1);
		prep(sd); sim.Apply(sd); cmd->DrawInstanced(6, 2);
		sd = mkRect(48, 0, 16, 16, 1, 1, 0, 1);
		prep(sd); sim.Apply(sd); cmd->DrawIndexedInstanced(6, 1);

		// Blend ALPHA over blue, PSO cache revisit REPLACE, ADD, per-attachment blend toggle, color write.
		sd = mkRect(0, 16, 32, 16, 0, 0, 1, 1); prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(0, 16, 16, 16, 1, 0, 0, 0.5f); sd.blend = BlendMode::ALPHA;
		prep(sd); sim.Apply(sd); cmd->Draw(6);

		// Blend disabled per attachment while BlendMode stays ALPHA -> raw output; simulate as REPLACE.
		cmd->SetBlendMode(BlendMode::ALPHA);
		cmd->SetBlendEnabled(0, false);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetScissor(true, 16, 16, 16, 16);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 0.25f);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		{
			SimDraw raw = mkRect(16, 16, 16, 16, 0, 1, 0, 0.25f); // REPLACE in sim models disabled blend
			sim.Apply(raw);
		}
		sd = mkRect(16, 16, 16, 16, 0, 0, 1, 0.5f); sd.blend = BlendMode::ALPHA;
		cmd->SetBlendEnabled(0, true);
		prep(sd); sim.Apply(sd); cmd->Draw(6);

		sd = mkRect(32, 16, 32, 16, 0.2f, 0.8f, 0.4f, 1.0f); prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(0, 32, 32, 16, 0, 0, 0, 1); prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(0, 32, 32, 16, 0.25f, 0.5f, 0.75f, 1.0f); sd.blend = BlendMode::ADD;
		prep(sd); sim.Apply(sd); cmd->Draw(6);

		sd = mkRect(32, 32, 32, 32, 1, 0, 1, 1); prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(32, 32, 16, 32, 1, 1, 1, 1); sd.colorWrite = false;
		prep(sd); sim.Apply(sd); cmd->Draw(6);
		sd = mkRect(48, 32, 16, 32, 1, 1, 1, 1); prep(sd); sim.Apply(sd); cmd->Draw(6);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto px = ReadTex(dev, rt.Color, "mid-pass state");
		sim.Compare(px, 4.0f, "mid-pass blend/colorwrite/draw variants and PSO cache isolation");

		Phase("mid_pass_viewport_scissor");
		SimCanvas vsim(64, 64, { 0, 0, 0 });
		BeginF(dev);
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetColorWriteEnabled(true);
		cmd->SetUniformFloat("u_z", 0.0f);

		cmd->SetViewport(8, 24, 24, 12); vsim.Viewport(8, 24, 24, 12);
		cmd->SetScissor(false, 0, 0, 0, 0);
		vsim.Apply({ 0, 1, 1, 1, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0, false, 0, 0, 0, 0 });
		cmd->SetUniformFloat("u_color", 0, 1, 1, 1); cmd->SetVertexBuffer(fx.QuadVB, 0); cmd->Draw(6);

		cmd->SetScissor(true, 12, 26, 10, 4);
		vsim.Apply({ 1, 1, 0, 1, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0, true, 12, 26, 10, 4 });
		cmd->SetUniformFloat("u_color", 1, 1, 0, 1); cmd->Draw(6);

		// Viewport-only clipping with scissor disabled at a second location.
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(40, 40, 8, 8); vsim.Viewport(40, 40, 8, 8);
		vsim.Apply({ 0, 1, 0, 1, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0, false, 0, 0, 0, 0 });
		cmd->SetUniformFloat("u_color", 0, 1, 0, 1); cmd->Draw(6);

		// Restore full viewport and draw white with scissor only.
		cmd->SetViewport(0, 0, 64, 64); vsim.Viewport(0, 0, 64, 64);
		cmd->SetScissor(true, 48, 48, 8, 8);
		vsim.Apply({ 1, 1, 1, 1, BlendMode::REPLACE, true, CompareMode::LESS, false, false, 0, true, 48, 48, 8, 8 });
		cmd->SetUniformFloat("u_color", 1, 1, 1, 1); cmd->Draw(6);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->EndRenderTargets();
		EndF(dev, win);
		vsim.Compare(ReadTex(dev, rt.Color, "viewport/scissor"), 2.0f, "mid-pass viewport and scissor isolation");
		CheckClean(dev, vErr, vMsg, "mid_pass_raster_viewport_scissor");

		Phase("mid_pass_depth_and_cull_pso");
		Target2D drt = MakeTarget2D(dev, "CS_Depth_RT", 64, 64);
		SimCanvas dsim(64, 64, { 0, 0, 0 });
		BeginF(dev);
		cmd->BeginRenderTargets(drt.Set, ClearMode::COLOR_DEPTH, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.DepthPipe);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetBlendMode(BlendMode::REPLACE);
		auto depthQuad = [&](SimDraw sd) {
			prep(sd);
			cmd->SetUniformFloat("u_z", sd.z);
			cmd->SetVertexBuffer(fx.QuadVB, 0);
			dsim.Apply(sd);
			cmd->Draw(6);
		};
		SimDraw d0; d0.depthTest = true; d0.depthWrite = true; d0.depthFunc = CompareMode::LESS;
		SimDraw s0 = d0; s0.scissor = false; s0.r = 1; s0.z = 0.6f; depthQuad(s0);
		s0 = d0; s0.scissor = true; s0.sx = 0; s0.sy = 0; s0.sw = 32; s0.sh = 64; s0.g = 1; s0.z = 0.3f; depthQuad(s0);
		s0 = d0; s0.scissor = false; s0.b = 1; s0.r = s0.g = 0; s0.z = 0.5f; s0.depthFunc = CompareMode::GREATER; s0.depthWrite = false; depthQuad(s0);
		s0 = d0; s0.scissor = false; s0.r = 1; s0.g = 1; s0.b = 0; s0.z = 0.4f; s0.depthFunc = CompareMode::LESS; s0.depthWrite = false; depthQuad(s0);
		// Closer z=0.05 cyan with depthWrite=false must not block z=0.2 magenta afterwards.
		s0 = d0; s0.scissor = true; s0.sx = 0; s0.sy = 0; s0.sw = 8; s0.sh = 8; s0.r = 0; s0.g = 1; s0.b = 1; s0.z = 0.05f; s0.depthWrite = false; depthQuad(s0);
		s0.z = 0.2f; s0.r = 1; s0.g = 0; s0.b = 1; depthQuad(s0);
		// DepthTest disabled draw must not update depth or depth-test reject: draw black (0,0,0) at far z=0.9.
		s0 = d0; s0.scissor = true; s0.sx = 40; s0.sy = 40; s0.sw = 16; s0.sh = 16; s0.depthTest = false; s0.depthWrite = true; s0.r = s0.g = s0.b = 0; s0.z = 0.9f; depthQuad(s0);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->EndRenderTargets();
		EndF(dev, win);
		dsim.Compare(ReadTex(dev, drt.Color, "depth states"), 2.5f, "mid-pass depth func/test/write and isolation");

		// Cull isolation across three simultaneous viewports with one pipeline.
		Target2D crt = MakeTarget2D(dev, "CS_Cull_RT", 96, 32);
		const float tri[9] = { -0.8f, -0.8f, 0.0f, 0.8f, -0.8f, 0.0f, -0.8f, 0.8f, 0.0f };
		auto triVB = MakeBuf(dev, "CS_TriVB", RHIBufferType::VERTEX, sizeof(tri), 12, tri);
		BeginF(dev);
		cmd->BeginRenderTargets(crt.Set, ClearMode::COLOR, Color(1, 0, 1, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->SetVertexBuffer(triVB, 0);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 32, 32); cmd->SetCullMode(CullMode::BACK); cmd->Draw(3);
		cmd->SetViewport(32, 0, 32, 32); cmd->SetCullMode(CullMode::FRONT); cmd->Draw(3);
		cmd->SetViewport(64, 0, 32, 32); cmd->SetCullMode(CullMode::NONE); cmd->Draw(3);
		cmd->SetCullMode(CullMode::BACK);
		cmd->SetViewport(0, 0, 32, 32);
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto cpx = ReadTex(dev, crt.Color, "cull viewports");
		const bool backDrawn = MatchPixel(cpx, 0, 11, 11, 0, 255, 0, 2);
		const bool frontDrawn = MatchPixel(cpx, 0, 43, 11, 0, 255, 0, 2);
		CheckMsg(backDrawn != frontDrawn, "Cull BACK and FRONT cull complementary triangles");
		CheckPx(cpx, 11, 11, backDrawn ? 0 : 255, backDrawn ? 255 : 0, backDrawn ? 0 : 255, "BACK viewport center");
		CheckPx(cpx, 43, 11, frontDrawn ? 0 : 255, frontDrawn ? 255 : 0, frontDrawn ? 0 : 255, "FRONT viewport center");
		CheckPx(cpx, 75, 11, 0, 255, 0, "Cull NONE drawn green");
		for (int vp = 0; vp < 3; ++vp)
			CheckPx(cpx, vp * 32 + 29, 29, 255, 0, 255, "outside-triangle corner keeps sentinel");
		CheckClean(dev, vErr, vMsg, "mid_pass_depth_and_cull_pso");

		Phase("layouts_divisor_constantfill_dynamic_module");
		Target2D art = MakeTarget2D(dev, "CS_Attr_RT", 64, 64);
		const float triPos[9] = { -1, -1, 0, 1, -1, 0, 0, 1, 0 };
		const float instData[8] = { -0.5f, 1.0f, 0.0f, 0.0f, 0.5f, 0.0f, 1.0f, 0.0f };
		const uint32_t triIdx[3] = { 0, 1, 2 };
		auto posVB = MakeBuf(dev, "CS_AttrPosVB", RHIBufferType::VERTEX, sizeof(triPos), 12, triPos);
		auto instVB = MakeBuf(dev, "CS_AttrInstVB", RHIBufferType::VERTEX, sizeof(instData), 16, instData);
		auto idxVB = MakeBuf(dev, "CS_AttrIdxIB", RHIBufferType::INDEX, sizeof(triIdx), 0, triIdx);
		BeginF(dev);
		cmd->BeginRenderTargets(art.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.AttrPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetVertexBuffer(posVB, 0);
		cmd->SetVertexBuffer(instVB, 1);
		cmd->SetIndexBuffer(idxVB);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->DrawIndexedInstanced(3, 2); // divisor-1 instance colors + constant-fill a_cf.w=1

		// Dynamic module path with SetRasterState and SetPrimitiveMode in bottom scissor strips.
		cmd->SetScissor(true, 0, 56, 16, 8);
		cmd->BindShaderModule(fx.AltMod);
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, false, false, CullMode::NONE);
		cmd->SetColorWriteEnabled(true);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetUniformFloat("u_alt_color", 0.0f, 0.0f, 1.0f, 1.0f);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);

		cmd->BindShaderModule(fx.SolidMod); // module switch re-seeds default u_color
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, false, false, CullMode::NONE);
		cmd->SetScissor(true, 16, 56, 16, 8);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);

		cmd->BindShaderModule(fx.AltMod);
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, false, false, CullMode::NONE);
		cmd->SetScissor(true, 32, 56, 16, 8);
		cmd->SetUniformFloat("u_alt_color", 1.0f, 0.0f, 1.0f, 1.0f);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto apx = ReadTex(dev, art.Color, "attr + dynamic module");
		CheckRect(apx, 0, 11, 14, 21, 19, 255, 0, 255, "instance 0 magenta via divisor + cf.w", 3);
		CheckRect(apx, 0, 43, 14, 53, 19, 0, 255, 255, "instance 1 cyan via divisor + cf.w", 3);
		CheckPx(apx, 4, 16, 0, 0, 0, "outside instance 0 black");
		CheckPx(apx, 32, 16, 0, 0, 0, "between instances black");
		CheckPx(apx, 60, 16, 0, 0, 0, "outside instance 1 black");
		CheckRect(apx, 0, 0, 56, 16, 64, 0, 0, 255, "BindShaderModule AltMod blue", 2);
		CheckRect(apx, 0, 16, 56, 32, 64, 64, 128, 191, "rebind SolidMod default-seeded u_color", 3);
		CheckRect(apx, 0, 32, 56, 48, 64, 255, 0, 255, "rebind AltMod magenta", 2);
		CheckClean(dev, vErr, vMsg, "layouts_divisor_constantfill_dynamic_module");
	}

	void TestDepthFragPreZBias(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("depth_frag_prez_bias");
		auto fragModule = MakeModule(dev, "CS_FragDepth", kVSPos, kFSFragDepth);
		auto fragPipe = MakePipe(dev, "CS_FragDepthPipe", fragModule, {
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0)
		}, true, true);
		Target2D fragRT = MakeTarget2D(dev, "CS_FragDepth_RT", 64, 64);
		Target2D prezRT = MakeTarget2D(dev, "CS_PreZ_RT", 64, 64);
		Target2D biasRT = MakeTarget2D(dev, "CS_Bias_RT", 64, 64);
		auto *cmd = dev->GetCommandList();

		BeginF(dev);
		cmd->BeginRenderTargets(fragRT.Set, ClearMode::COLOR_DEPTH, Color(0, 0, 0, 1));
		cmd->SetPipeline(fragPipe);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->SetIndexBuffer(fx.QuadIB);
		cmd->SetDepthState(CompareMode::LESS, true, true);
		cmd->SetUniformFloat("u_z", 0.8f);
		cmd->SetUniformFloat("u_frag_depth", 0.2f);
		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->SetUniformFloat("u_z", 0.0f);
		cmd->SetUniformFloat("u_frag_depth", 0.3f);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();

		cmd->BeginRenderTargets(prezRT.Set, ClearMode::COLOR_DEPTH, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetUniformFloat("u_z", 0.5f);
		cmd->SetDepthState(CompareMode::LESS, true, true);
		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->SetDepthState(CompareMode::EQUAL, true, false);
		cmd->SetUniformFloat("u_color", 0.0f, 0.0f, 1.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();

		cmd->BeginRenderTargets(biasRT.Set, ClearMode::COLOR_DEPTH, Color(0, 0, 0, 1));
		cmd->SetDepthState(CompareMode::LESS, true, true);
		cmd->SetDepthBias(0.0f, 0.0f);
		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->SetDepthBias(-1.0f, -1.0f);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->DrawIndexed(6);
		cmd->SetDepthBias(0.0f, 0.0f);
		cmd->EndRenderTargets();
		EndF(dev, win);

		CheckPx(ReadTex(dev, fragRT.Color, "fragment depth"), 32, 32, 255, 0, 0,
			"fragment depth overrides vertex depth ordering");
		CheckPx(ReadTex(dev, prezRT.Color, "PreZ equal depth"), 32, 32, 0, 0, 255,
			"PreZ LESS rejects then EQUAL reuses front depth");
		CheckPx(ReadTex(dev, biasRT.Color, "depth bias"), 32, 32, 0, 255, 0,
			"negative depth bias moves second draw closer");
		CheckClean(dev, vErr, vMsg, "depth_frag_prez_bias");
	}

	void TestSkinnedLayout(RHID3D12Device *dev, PlatformWindow *win,
		size_t &vErr, size_t &vMsg)
	{
		Phase("layout_skinned_ids_weights_matrices");
		auto module = MakeModule(dev, "CS_Skinned", kVSSkinned, kFSAttr);
		auto pipeline = MakePipe(dev, "CS_SkinnedPipe", module, {
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0),
			Attr("bone_ids", RHIVertexFormat::UINT4, 16, 1, 1),
			Attr("bone_weights", RHIVertexFormat::FLOAT4, 16, 2, 2)
		});
		const float triPos[9] = { -1, -1, 0, 1, -1, 0, 0, 1, 0 };
		const uint32_t ids[12] = { 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0 };
		const float weights[12] = { 0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0, 0.5f, 0.5f, 0, 0 };
		float bones[32] = {};
		for (int matrix = 0; matrix < 2; ++matrix)
			for (int diagonal = 0; diagonal < 4; ++diagonal)
				bones[matrix * 16 + diagonal * 5] = 1.0f;
		bones[16 + 12] = 1.0f;
		auto posVB = MakeBuf(dev, "CS_SkinnedPosVB", RHIBufferType::VERTEX, sizeof(triPos), 12, triPos);
		auto idVB = MakeBuf(dev, "CS_SkinnedIdVB", RHIBufferType::VERTEX, sizeof(ids), 16, ids);
		auto weightVB = MakeBuf(dev, "CS_SkinnedWeightVB", RHIBufferType::VERTEX, sizeof(weights), 16, weights);
		Target2D rt = MakeTarget2D(dev, "CS_Skinned_RT", 64, 64);

		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(pipeline);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(posVB, 0);
		cmd->SetVertexBuffer(idVB, 1);
		cmd->SetVertexBuffer(weightVB, 2);
		cmd->SetUniformMatrices("bone_matrices", 2, bones);
		cmd->Draw(3);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto px = ReadTex(dev, rt.Color, "skinned layout");
		CheckPx(px, 48, 32, 128, 128, 64, "joint IDs weights and matrices transformed output", 3);
		CheckPx(px, 8, 32, 0, 0, 0, "untransformed position remains black");
		CheckClean(dev, vErr, vMsg, "layout_skinned_ids_weights_matrices");
	}

	void TestDynamicBuffersAndLineLoops(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("dynamic_buffer_updates");
		Target2D rt = MakeTarget2D(dev, "CS_Dyn_RT", 64, 64);
		auto triData = [](float ax, float ay, float bx, float by, float cx, float cy, std::vector<float> &dst) {
			const float pts[3][2] = { {ax, ay}, {bx, by}, {cx, cy} };
			for (int i = 0; i < 3; ++i)
			{
				dst.push_back(PxNdc(pts[i][0], 64));
				dst.push_back(PyNdc(pts[i][1], 64));
				dst.push_back(0.0f);
			}
		};
		std::vector<float> verts;
		triData(4, 4, 20, 4, 4, 20, verts);   // Tri A initial, interior (8,8)
		triData(4, 36, 20, 36, 4, 52, verts); // Tri B initial, interior (8,40)
		auto vb = MakeBuf(dev, "CS_DynVB", RHIBufferType::VERTEX, verts.size() * 4, 12, verts.data(),
			RHIBufferUsage::DYNAMIC);
		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(vb, 0);
		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->Draw(3, 0); // batch 0: Tri A red only

		// Partial update overwrites only Tri A (bytes [0,36)) with a new location; Tri B bytes must survive.
		std::vector<float> triA2;
		triData(40, 4, 56, 4, 40, 20, triA2);
		dev->UpdateBuffer(vb, triA2.data(), triA2.size() * 4, 0);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->Draw(6, 0); // batch 1: updated Tri A2 + preserved Tri B in green

		// Full update between batches moves both triangles; batch 1 output on already-drawn texels persists.
		std::vector<float> bothMoved;
		triData(40, 36, 56, 36, 40, 52, bothMoved); // A3 interior (44,40)
		triData(24, 36, 38, 36, 24, 52, bothMoved); // B3 interior (27,38)
		dev->UpdateBuffer(vb, bothMoved.data(), bothMoved.size() * 4, 0);
		cmd->SetUniformFloat("u_color", 0.0f, 0.0f, 1.0f, 1.0f);
		// Draw all three batches into one pass, then verify non-overlapping interior sample points.
		cmd->Draw(6, 0);
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto px = ReadTex(dev, rt.Color, "dynamic buffer updates");
		CheckPx(px, 8, 8, 255, 0, 0, "batch 0 initial position not redrawn");
		CheckPx(px, 44, 8, 0, 255, 0, "partial update moved triangle A to A2");
		CheckPx(px, 8, 40, 0, 255, 0, "partial update preserved untouched triangle B tail bytes");
		CheckPx(px, 44, 40, 0, 0, 255, "full update moved triangle A3 blue");
		CheckPx(px, 27, 38, 0, 0, 255, "full update B3 blue");
		CheckClean(dev, vErr, vMsg, "dynamic_buffer_updates");

		Phase("line_loop_closure_uploads");
		Target2D lrt = MakeTarget2D(dev, "CS_Loop_RT", 64, 64);
		// Each loop's closing segment (last -> first) is its bottom horizontal edge at a distinct row.
		// Loop 1: v0..v3, firstVertex=0, count=4 -> bottom row 40, x 8..24.
		// Loop 2: v4..v7, firstVertex=4, count=4 -> bottom row 48, x 36..52.
		// Loop 3: v8..v10, firstVertex=8, count=3 -> closure v10->v8 at row 30 from x=22 to x=30.
		const float pxPts[11][2] = {
			{ 8, 40 }, { 8, 20 }, { 24, 20 }, { 24, 40 },
			{ 36, 48 }, { 36, 28 }, { 52, 28 }, { 52, 48 },
			{ 20, 30 }, { 28, 14 }, { 34, 30 }
		};
		std::vector<float> lp;
		for (int i = 0; i < 11; ++i)
		{
			lp.push_back(PxNdc(pxPts[i][0] + 0.5f, 64));
			lp.push_back(PyNdc(pxPts[i][1] + 0.5f, 64));
			lp.push_back(0.0f);
		}
		auto loopVB = MakeBuf(dev, "CS_LoopVB", RHIBufferType::VERTEX, lp.size() * 4, 12, lp.data());
		BeginF(dev);
		cmd->BeginRenderTargets(lrt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->BindShaderModule(fx.SolidMod);
		cmd->SetRasterState(BlendMode::REPLACE, CompareMode::ALWAYS, false, false, CullMode::NONE);
		cmd->SetColorWriteEnabled(true);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::LINE_LOOP);
		cmd->SetVertexBuffer(loopVB, 0);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 64, 64);

		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 0.0f, 1.0f);
		cmd->Draw(4, 0); // loop 1 red
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 1.0f, 1.0f);
		cmd->Draw(4, 4); // loop 2 cyan
		cmd->SetUniformFloat("u_color", 1.0f, 1.0f, 0.0f, 1.0f);
		cmd->Draw(3, 8); // loop 3 yellow triangle: closure from (34.5,30.5) to (20.5,30.5) at row 30
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto lpx = ReadTex(dev, lrt.Color, "line loops");
		// Closure-only edges (bottom horizontals / triangle base): must be unbroken lines of each color.
		CheckRect(lpx, 0, 10, 40, 23, 41, 255, 0, 0, "loop 1 closure bottom row 40 unbroken", 4);
		CheckRect(lpx, 0, 38, 48, 51, 49, 0, 255, 255, "loop 2 closure bottom row 48 unbroken", 4);
		CheckRect(lpx, 0, 21, 30, 34, 31, 255, 255, 0, "loop 3 closure base row 30 unbroken", 4);
		// Non-closure strip edges also present, and interiors stay background.
		CheckPx(lpx, 8, 30, 255, 0, 0, "loop 1 left edge", 4);
		CheckPx(lpx, 16, 20, 255, 0, 0, "loop 1 top edge", 4);
		CheckPx(lpx, 44, 28, 0, 255, 255, "loop 2 top edge", 4);
		CheckPx(lpx, 16, 30, 0, 0, 0, "loop 1 interior background");
		// Row 44 between loops is not a closure row for either loop (closure rows 40 and 48).
		CheckRect(lpx, 0, 12, 43, 20, 44, 0, 0, 0, "no stray closure line on row 43");
		CheckClean(dev, vErr, vMsg, "line_loop_closure_uploads");
	}

	void TestLayeredAndMipAttachments(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("layered_clear_mixed_states");
		const int layers = 4;
		auto arrColor = MakeColorTex(dev, "CS_ArrColor", 16, 16, 1, layers,
			TextureType::TEXTURE_2D_ARRAY, true);
		auto arrDepth = MakeDepthTex(dev, "CS_ArrDepth", 16, 16, 1, layers,
			TextureType::TEXTURE_2D_ARRAY);
		auto makeArrSet = [&](int layer) {
			RHIRenderTargetSetDesc td;
			td.Colors.resize(1);
			td.Colors[0].Texture = arrColor;
			td.Colors[0].MipLevel = 0;
			td.Colors[0].Layer = layer;
			td.HasDepth = true;
			td.Depth.Texture = arrDepth;
			td.Depth.MipLevel = 0;
			td.Depth.Layer = layer;
			auto set = dev->CreateRenderTargetSet(td);
			CheckMsg(set != nullptr, "array render target set layer=" + std::to_string(layer));
			return set;
		};
		RHIRenderTargetSetRef perLayer[4];
		for (int i = 0; i < layers; ++i) perLayer[i] = makeArrSet(i);
		auto allLayers = makeArrSet(-1);

		const Color palette[4] = {
			Color(1, 0, 0, 1), Color(0, 1, 0, 1), Color(0, 0, 1, 1), Color(1, 1, 0, 1)
		};
		const int palBytes[4][3] = {
			{255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 0}
		};
		BeginF(dev);
		for (int i = 0; i < layers; ++i)
		{
			dev->GetCommandList()->BeginRenderTargets(perLayer[i], ClearMode::COLOR, palette[i]);
			dev->GetCommandList()->EndRenderTargets();
		}
		EndF(dev, win);
		auto before = ReadTex(dev, arrColor, "per-layer initial clears");
		CHECK(before.Depth == layers);
		for (int s = 0; s < layers; ++s)
			CheckRect(before, s, 0, 0, 16, 16, palBytes[s][0], palBytes[s][1], palBytes[s][2],
				"slice initial palette distinct", 3);

		// Force mixed per-subresource states via tracked backend texture transitions.
		auto nativeArr = std::static_pointer_cast<D3D12Texture>(arrColor);
		CHECK(nativeArr != nullptr);
		if (nativeArr)
		{
			const D3D12_RESOURCE_STATES mixed[4] = {
				D3D12_RESOURCE_STATE_RENDER_TARGET,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
				D3D12_RESOURCE_STATE_COPY_DEST,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE
			};
			CHECK(dev->RecordResourceCommands([&](ID3D12GraphicsCommandList *cl) {
				for (uint32_t l = 0; l < 4; ++l)
					nativeArr->Transition(cl, nativeArr->GetSubresourceIndex(0, static_cast<int>(l)), mixed[l]);
			}));
		}

		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->BeginRenderTargets(allLayers, ClearMode::COLOR, Color(32.0f / 255.0f, 160.0f / 255.0f, 96.0f / 255.0f, 1.0f));
		cmd->Clear(ClearMode::COLOR, Color(32.0f / 255.0f, 160.0f / 255.0f, 96.0f / 255.0f, 1.0f)); // maintained mid-pass Clear on all layers
		// Draw after layered clear to verify attachment/layer/view state restored.
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto after = ReadTex(dev, arrColor, "layered clear all layers");
		for (int s = 0; s < layers; ++s)
			CheckRect(after, s, 0, 0, 16, 16, 32, 160, 96, "layered clear overwrote every slice", 2);
		CheckClean(dev, vErr, vMsg, "layered_clear_mixed_states");

		Phase("mip1_attachment_nonclear_draw");
		const int baseDim = 32;
		Target2D mipT;
		mipT.Color = MakeColorTex(dev, "CS_MipColor", baseDim, baseDim, 3);
		mipT.Depth = MakeDepthTex(dev, "CS_MipDepth", baseDim, baseDim, 3);
		RHIRenderTargetSetDesc md;
		md.Colors.resize(1);
		md.Colors[0].Texture = mipT.Color;
		md.Colors[0].MipLevel = 1;
		md.Colors[0].Layer = 0;
		md.HasDepth = true;
		md.Depth.Texture = mipT.Depth;
		md.Depth.MipLevel = 1;
		md.Depth.Layer = 0;
		mipT.Set = dev->CreateRenderTargetSet(md);
		CHECK(mipT.Set != nullptr && mipT.Set->GetWidth() == 16 && mipT.Set->GetHeight() == 16);
		Target2D sampleDst = MakeTarget2D(dev, "CS_MipSampleDst", 16, 16);

		BeginF(dev);
		// Clear mip 1 to blue only; mip 0 untouched.
		cmd->BeginRenderTargets(mipT.Set, ClearMode::COLOR, Color(0, 0, 1, 1));
		cmd->EndRenderTargets();
		// Non-clear draw into mip 1: left half of NDC X (columns 0..7) green, right half stays blue.
		cmd->BeginRenderTargets(mipT.Set, ClearMode::NONE, Color(1, 0, 1, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		cmd->SetScissor(false, 0, 0, 0, 0);
		// Draw full-NDC quad with NDC x in [-1, 0] via scissor [0,0,8,16) on the 16-wide mip target.
		FillScissor(cmd, fx.QuadVB, 0, 0, 8, 16);
		cmd->EndRenderTargets();

		// Sample mip 1 with textureLod(..., 1.0) onto 16x16 target for maintained Readback.
		cmd->BeginRenderTargets(sampleDst.Set, ClearMode::COLOR, Color(1, 0, 0, 1));
		cmd->SetPipeline(fx.Mip1Pipe);
		cmd->SetTexture("uSrc", mipT.Color);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto mpx = ReadTex(dev, sampleDst.Color, "mip1 sampleLod readback");
		for (int x = 0; x < 16; ++x)
		{
			if (x < 8) CheckRect(mpx, 0, x, 0, x + 1, 16, 0, 255, 0, "mip1 drawn left half green", 3);
			else CheckRect(mpx, 0, x, 0, x + 1, 16, 0, 0, 255, "mip1 non-clear preserved blue right half", 3);
		}
		CheckClean(dev, vErr, vMsg, "mip1_attachment_nonclear_draw");
	}

	void TestMidPassReadbackResume(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("mid_pass_readback_resume");
		Target2D a = MakeTarget2D(dev, "CS_RB_A", 32, 32);
		Target2D b = MakeTarget2D(dev, "CS_RB_B", 32, 32);
		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->BeginRenderTargets(a.Set, ClearMode::COLOR, Color(1, 0, 0, 1)); // red
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f); // green left half
		FillScissor(cmd, fx.QuadVB, 0, 0, 16, 32);

		RHIPixelData mid1;
		const bool ok1 = dev->Readback(a.Color, mid1);
		CHECK(ok1);
		CHECK(dev->IsFrameActive()); // readback split must resume frame recording
		CheckRect(mid1, 0, 0, 0, 16, 32, 0, 255, 0, "mid-pass readback left green before draw", 2);
		CheckRect(mid1, 0, 16, 0, 32, 32, 255, 0, 0, "mid-pass readback right red before draw", 2);

		// Draw AFTER mid-pass readback in the same pass (no BeginRenderTargets re-call).
		cmd->SetUniformFloat("u_color", 0.0f, 0.0f, 1.0f, 1.0f); // blue
		FillScissor(cmd, fx.QuadVB, 16, 0, 16, 16); // blue rect rows 0..15 cols 16..31

		// Target stack push/pop across a nested pass and another mid-pass readback.
		cmd->PushRenderTarget();
		cmd->BeginRenderTargets(b.Set, ClearMode::COLOR, Color(1, 1, 0, 1)); // yellow
		cmd->SetUniformFloat("u_color", 1.0f, 0.0f, 1.0f, 1.0f); // magenta
		FillScissor(cmd, fx.QuadVB, 4, 4, 12, 12);
		RHIPixelData midB;
		const bool okB = dev->Readback(b.Color, midB);
		CHECK(okB);
		CHECK(dev->IsFrameActive());
		CheckPx(midB, 8, 8, 255, 0, 255, "nested target mid-pass readback magenta", 2);
		CheckPx(midB, 2, 2, 255, 255, 0, "nested target mid-pass readback yellow", 2);
		cmd->PopRenderTarget();

		// Restored scissor from stack is (16,0,16,16): cyan draw must land ONLY in that rect.
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 1.0f, 1.0f);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		// New scissor after stack restore for bottom band.
		cmd->SetScissor(true, 0, 24, 32, 8);
		cmd->SetUniformFloat("u_color", 1.0f, 1.0f, 1.0f, 1.0f);
		cmd->Draw(6);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto fa = ReadTex(dev, a.Color, "final A after resumed pass");
		auto fb = ReadTex(dev, b.Color, "final B after nested pass");
		// Disjoint complete partition of 32x32 A target.
		CheckRect(fa, 0, 0, 0, 16, 16, 0, 255, 0, "A pre-readback green survived", 2);
		CheckRect(fa, 0, 16, 0, 32, 16, 0, 255, 255, "A post-Pop scissor-restored cyan rect", 2);
		CheckRect(fa, 0, 0, 16, 16, 24, 0, 255, 0, "A left green outside restored scissor", 2);
		CheckRect(fa, 0, 16, 16, 32, 24, 255, 0, 0, "A right red outside restored scissor", 2);
		CheckRect(fa, 0, 0, 24, 32, 32, 255, 255, 255, "A post-Pop new scissor white band", 2);
		CheckRect(fb, 0, 4, 4, 16, 16, 255, 0, 255, "B nested draw preserved", 2);
		CheckRect(fb, 0, 0, 0, 32, 4, 255, 255, 0, "B outside nested scissor yellow", 2);
		CHECK(dev->GetFrameRenderTargets().size() >= 2); // tracked both targets in final frame
		CheckClean(dev, vErr, vMsg, "mid_pass_readback_resume");
	}

	void TestDispatchCopyAndBlit(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("dispatch_storage_to_graphics_and_buffer_readback");
		const size_t count = 64;
		std::vector<uint32_t> inVals(32), sentinelOut(count, 0xDEADBEEFu), copyInit(count, 0xABCD1234u);
		for (uint32_t i = 0; i < 32; ++i) inVals[i] = i + 7;
		auto inBuf = MakeBuf(dev, "CS_InBuf", RHIBufferType::STORAGE, 32 * 4, 4, inVals.data());
		auto outBuf = MakeBuf(dev, "CS_OutBuf", RHIBufferType::STORAGE, count * 4, 4, sentinelOut.data());
		auto copyBuf = MakeBuf(dev, "CS_CopyBuf", RHIBufferType::STORAGE, count * 4, 4, copyInit.data());
		auto clearBuf = MakeBuf(dev, "CS_ClearBuf", RHIBufferType::STORAGE, 4 * 4, 4, sentinelOut.data());
		Target2D gfxRT = MakeTarget2D(dev, "CS_GfxConsume", 32, 32);
		auto *cmd = dev->GetCommandList();

		BeginF(dev);
		cmd->ClearStorageBuffer(clearBuf, 7);
		// Compute dispatch outside a render pass on an active frame.
		cmd->BindShaderModule(fx.ComputeMod);
		cmd->SetStorageBufferNamed("InData", 0, inBuf);
		cmd->SetStorageBufferNamed("OutData", 1, outBuf);
		cmd->SetUniformInt("uBias", 3); // uScale default 2
		cmd->Dispatch(2, 1, 1);
		cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_READ);

		// Graphics fragment shader consumes compute-written storage buffer as SRV.
		cmd->BeginRenderTargets(gfxRT.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.GfxStoragePipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetStorageBufferNamed("GfxVals", 0, outBuf);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 32, 32);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->Draw(6);
		cmd->EndRenderTargets();

		// Buffer copy inside the active frame, plus negative bounds/overlap checks.
		// outVals[4..19] -> copy uint slots [16..31].
		CHECK(cmd->CopyBuffer(outBuf, copyBuf, 16, 64, 64));
		CHECK(!cmd->CopyBuffer(outBuf, outBuf, 0, 16, 64)); // overlapping self-copy rejected
		CHECK(!cmd->CopyBuffer(outBuf, copyBuf, 0, 0, 999999)); // out-of-range rejected
		EndF(dev, win);

		// Second copy outside any frame exercises standalone resource command recording.
		// outVals[0..15] -> copy uint slots [32..47].
		CHECK(cmd->CopyBuffer(outBuf, copyBuf, 0, 128, 64));

		std::vector<uint32_t> expOut(count, 0xDEADBEEFu);
		for (uint32_t i = 0; i < 32; ++i) expOut[i] = inVals[i] * 2u + 3u;

		RHIBufferReadbackRequest req;
		req.Buffer = outBuf; req.Offset = 0; req.Size = count * 4;
		RHIBufferReadbackResult outRB;
		CHECK(dev->ReadbackBuffer(req, outRB));
		CHECK(outRB.Bytes.size() == count * 4);
		if (outRB.Bytes.size() == count * 4)
		{
			std::vector<uint32_t> got(count, 0);
			std::memcpy(got.data(), outRB.Bytes.data(), count * 4);
			CheckMsg(got == expOut, "compute exact buffer readback matches expected uint32 values");
		}

		req.Buffer = copyBuf;
		RHIBufferReadbackResult copyRB;
		CHECK(dev->ReadbackBuffer(req, copyRB));
		if (copyRB.Bytes.size() == count * 4)
		{
			std::vector<uint32_t> got(count, 0), want = copyInit;
			std::memcpy(got.data(), copyRB.Bytes.data(), count * 4);
			for (int i = 0; i < 16; ++i) want[16 + i] = expOut[4 + i];
			for (int i = 0; i < 16; ++i) want[32 + i] = expOut[i];
			CheckMsg(got == want, "CopyBuffer exact src/dst ranges and untouched sentinels match");
		}
		else CheckMsg(false, "CopyBuffer readback size mismatch");

		req.Buffer = clearBuf;
		req.Size = 4 * sizeof(uint32_t);
		RHIBufferReadbackResult clearRB;
		CHECK(dev->ReadbackBuffer(req, clearRB));
		if (clearRB.Bytes.size() == 4 * sizeof(uint32_t))
		{
			uint32_t got[4];
			std::memcpy(got, clearRB.Bytes.data(), sizeof(got));
			CHECK(got[0] == 7 && got[1] == 7 && got[2] == 7 && got[3] == 7);
		}
		else CheckMsg(false, "ClearStorageBuffer readback size mismatch");

		auto gpx = ReadTex(dev, gfxRT.Color, "graphics consumed compute storage");
		for (int x = 0; x < 32; ++x)
		{
			const int wantR = static_cast<int>(expOut[x]);
			CheckRect(gpx, 0, x, 0, x + 1, 32, wantR, 0, 0, "graphics SRV consumed compute value col", 1);
		}
		CheckClean(dev, vErr, vMsg, "dispatch_storage_to_graphics_and_buffer_readback");

		Phase("texture_blit_and_pass_restore");
		// srcBlit 16x16: left 8 columns red, right 8 blue.
		auto srcBlit = MakeColorTex(dev, "CS_BlitSrc", 16, 16, 1, 1, TextureType::TEXTURE_2D, true);
		std::vector<unsigned char> srcBytes(16 * 16 * 4, 255);
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 16; ++x)
			{
				const size_t i = (static_cast<size_t>(y) * 16 + x) * 4;
				srcBytes[i] = x < 8 ? 255 : 0;
				srcBytes[i + 1] = 0;
				srcBytes[i + 2] = x < 8 ? 0 : 255;
				srcBytes[i + 3] = 255;
			}
		dev->UpdateTexture(srcBlit, srcBytes.data(), srcBytes.size(), 0, -1);
		Target2D dstExact = MakeTarget2D(dev, "CS_BlitExact", 16, 16);
		Target2D dstHalf = MakeTarget2D(dev, "CS_BlitHalf", 8, 8);
		Target2D dstLin = MakeTarget2D(dev, "CS_BlitLin", 8, 8);
		Target2D scratch = MakeTarget2D(dev, "CS_BlitScratch", 16, 16);

		BeginF(dev);
		// Pre-fill dst targets with magenta sentinel so failed blits cannot pass via uninitialized memory.
		for (Target2D *dst : { &dstExact, &dstHalf, &dstLin })
		{
			cmd->BeginRenderTargets(dst->Set, ClearMode::COLOR, Color(1, 0, 1, 1));
			cmd->EndRenderTargets();
		}
		cmd->BeginRenderTargets(scratch.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(fx.SolidPipe);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetScissor(false, 0, 0, 0, 0);
		cmd->SetViewport(0, 0, 16, 16);
		cmd->Blit(srcBlit, dstExact.Color, 16, 16, 16, 16, false);
		cmd->Blit(srcBlit, dstHalf.Color, 16, 16, 8, 8, false);
		cmd->Blit(srcBlit, dstLin.Color, 16, 16, 8, 8, true);
		// Draw after blits in the same pass: Blit rebinds target views; FlushGraphics restores state.
		cmd->SetUniformFloat("u_color", 0.0f, 1.0f, 0.0f, 1.0f);
		FillScissor(cmd, fx.QuadVB, 4, 4, 4, 4);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto ex = ReadTex(dev, dstExact.Color, "exact blit dst");
		CheckRect(ex, 0, 0, 0, 8, 16, 255, 0, 0, "exact blit left red", 2);
		CheckRect(ex, 0, 8, 0, 16, 16, 0, 0, 255, "exact blit right blue", 2);
		auto hf = ReadTex(dev, dstHalf.Color, "half blit dst");
		CheckRect(hf, 0, 0, 0, 4, 8, 255, 0, 0, "half blit left red", 3);
		CheckRect(hf, 0, 4, 0, 8, 8, 0, 0, 255, "half blit right blue", 3);
		auto lin = ReadTex(dev, dstLin.Color, "linear blit dst");
		CheckPx(lin, 0, 4, 255, 0, 0, "linear blit far-left pure red", 4);
		CheckPx(lin, 7, 4, 0, 0, 255, "linear blit far-right pure blue", 4);
		auto sc = ReadTex(dev, scratch.Color, "post-blit pass draw");
		CheckRect(sc, 0, 4, 4, 8, 8, 0, 255, 0, "draw after Blit restored pass viewport/scissor", 2);
		CheckRect(sc, 0, 0, 0, 4, 16, 0, 0, 0, "outside post-blit draw black");
		CheckClean(dev, vErr, vMsg, "texture_blit_and_pass_restore");
	}

	void TestClusterAssignReadback(RHID3D12Device *dev, PlatformWindow *win,
		const Fixtures &fx, size_t &vErr, size_t &vMsg)
	{
		Phase("cluster_assign_light_readback");
		const std::string sourcePath = std::string(FURY_D3D12_COMMAND_EXAMPLES) + "/Resource/Shader/ClusterAssign.glsl";
		auto assignShader = Shader::Create("CS_ClusterAssign", ShaderType::OTHER);
		CHECK(assignShader->LoadAndCompileCompute(sourcePath));
		auto module = assignShader->GetRHIModule();
		CheckMsg(module != nullptr && module->IsValid(), "production ClusterAssign module compiled and valid");
		struct LightData
		{
			float positionRange[4];
			float directionCosOuter[4];
			float colorIntensity[4];
			float params[4];
		};
		const LightData light = {
			{ 0, 0, 0, 100 },
			{ 0, -1, 0, 1 },
			{ 1, 0.5f, 0.25f, 1 },
			{ 1, 1, -1, 0 }
		};
		auto lights = MakeBuf(dev, "CS_ClusterLights", RHIBufferType::STORAGE, sizeof(light), 64, &light);
		auto counts = MakeBuf(dev, "CS_ClusterCounts", RHIBufferType::STORAGE,
			ClusterGrid::COUNT * sizeof(uint32_t), 4, nullptr);
		auto indices = MakeBuf(dev, "CS_ClusterIndices", RHIBufferType::STORAGE,
			ClusterGrid::COUNT * ClusterGrid::MAX_LIGHTS * sizeof(uint32_t), 4, nullptr);
		auto overflow = MakeBuf(dev, "CS_ClusterOverflow", RHIBufferType::STORAGE, sizeof(uint32_t), 4, nullptr);

		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->ClearStorageBuffer(counts);
		cmd->ClearStorageBuffer(overflow);
		cmd->Barrier();
		cmd->BindShaderModule(module);
		cmd->SetStorageBufferNamed("ClusterLightBuffer", 0, lights);
		cmd->SetStorageBufferNamed("ClusterCountBuffer", 1, counts);
		cmd->SetStorageBufferNamed("ClusterIndexBuffer", 2, indices);
		cmd->SetStorageBufferNamed("ClusterOverflowBuffer", 3, overflow);
		cmd->SetUniformInt("u_cluster_light_count", 1);
		cmd->SetUniformFloat("u_cluster_near_far", 0.1f, 1000.0f);
		cmd->SetUniformFloat("u_cluster_tan_half_fov", 1.0f, 1.0f);
		cmd->Dispatch((ClusterGrid::COUNT + 63) / 64, 1, 1);
		cmd->Barrier();
		EndF(dev, win);

		RHIBufferReadbackRequest request;
		request.Buffer = counts;
		request.Size = ClusterGrid::COUNT * sizeof(uint32_t);
		RHIBufferReadbackResult countRB;
		CHECK(dev->ReadbackBuffer(request, countRB));
		size_t nonzero = 0;
		size_t total = 0;
		if (countRB.Bytes.size() == request.Size)
		{
			std::vector<uint32_t> values(ClusterGrid::COUNT);
			std::memcpy(values.data(), countRB.Bytes.data(), request.Size);
			for (uint32_t value : values)
			{
				nonzero += value != 0 ? 1 : 0;
				total += value;
			}
		}
		CheckMsg(nonzero > 0 && total > 0, "ClusterAssign writes nonzero light counts");
		RecordEvidence("cluster_assign_nonzero=" + std::to_string(nonzero) + " total=" + std::to_string(total));

		request.Buffer = indices;
		request.Size = ClusterGrid::COUNT * ClusterGrid::MAX_LIGHTS * sizeof(uint32_t);
		RHIBufferReadbackResult indexRB;
		CHECK(dev->ReadbackBuffer(request, indexRB));
		bool validIndices = indexRB.Bytes.size() == request.Size;
		if (validIndices)
		{
			std::vector<uint32_t> values(ClusterGrid::COUNT * ClusterGrid::MAX_LIGHTS);
			std::memcpy(values.data(), indexRB.Bytes.data(), request.Size);
			for (uint32_t value : values) validIndices = validIndices && value == 0;
		}
		CHECK(validIndices);

		request.Buffer = lights;
		request.Size = sizeof(light);
		RHIBufferReadbackResult lightRB;
		CHECK(dev->ReadbackBuffer(request, lightRB));
		CHECK(lightRB.Bytes.size() == sizeof(light)
			&& std::memcmp(lightRB.Bytes.data(), &light, sizeof(light)) == 0);

		auto sunShader = Shader::Create("CS_SunLight", ShaderType::OTHER);
		sunShader->AddDefine("PBR");
		sunShader->AddDefine("SHADOW");
		CHECK(sunShader->LoadAndCompile(std::string(FURY_D3D12_COMMAND_EXAMPLES) + "/Resource/Shader/Lambert/SunLight.glsl", false));
		auto sunModule = std::dynamic_pointer_cast<D3D12ShaderModule>(sunShader->GetRHIModule());
		if (sunModule != nullptr)
		{
			const auto &resources = sunModule->GetSidecar().resources;
			for (size_t i = 0; i < resources.size(); ++i)
			{
				if (!resources[i].isGlobals) continue;
				for (const auto &member : resources[i].members)
					if (member.logicalName == "light_color" || member.logicalName == "light_intensity"
						|| member.logicalName == "light_dir")
						RecordEvidence("sun_member=" + member.logicalName + " space=" + std::to_string(resources[i].space)
							+ " offset=" + std::to_string(member.offset) + " size=" + std::to_string(member.size));
			}
		}

		auto sunPipe = MakePipe(dev, "CS_SunLightPipe", sunModule, {
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0)
		});
		const unsigned char sunDepthPixel[4] = { 3, 0, 0, 255 };
		auto sunDepth = MakeColorTex(dev, "CS_SunDepth", 1, 1);
		dev->UpdateTexture(sunDepth, sunDepthPixel, sizeof(sunDepthPixel));
		const unsigned char sunNormalPixel[4] = { 128, 128, 255, 255 };
		const unsigned char sunDiffusePixel[4] = { 255, 255, 255, 0 };
		auto sunNormal = MakeColorTex(dev, "CS_SunNormal", 1, 1);
		auto sunDiffuse = MakeColorTex(dev, "CS_SunDiffuse", 1, 1);
		dev->UpdateTexture(sunNormal, sunNormalPixel, sizeof(sunNormalPixel));
		dev->UpdateTexture(sunDiffuse, sunDiffusePixel, sizeof(sunDiffusePixel));
		float sunIdentity[16] = {};
		for (int diagonal = 0; diagonal < 4; ++diagonal) sunIdentity[diagonal * 5] = 1.0f;
		Target2D sunRT = MakeTarget2D(dev, "CS_Sun_RT", 64, 64);
		BeginF(dev);
		cmd->BeginRenderTargets(sunRT.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(sunPipe);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->SetIndexBuffer(fx.QuadIB);
		cmd->SetUniformFloat("camera_far", 1000.0f);
		cmd->SetUniformFloat("light_dir", 0.0f, 0.0f, -1.0f);
		cmd->SetUniformMatrix("projection_matrix", sunIdentity);
		cmd->SetUniformMatrix("invert_view_matrix", sunIdentity);
		cmd->SetUniformFloat("light_color", 1.0f, 0.5f, 0.25f);
		cmd->SetUniformFloat("light_intensity", 1.0f);
		cmd->SetTexture("gbuffer_depth", sunDepth);
		cmd->SetTexture("gbuffer_normal", sunNormal);
		cmd->SetTexture("gbuffer_diffuse", sunDiffuse);
		auto shadow = MakeColorTex(dev, "CS_SunShadow", 1, 1, 1, 1, TextureType::TEXTURE_2D);
		unsigned char shadowPixels[4 * 4];
		std::memset(shadowPixels, 255, sizeof(shadowPixels));
		dev->UpdateTexture(shadow, shadowPixels, sizeof(shadowPixels));
		float shadowMatrix[16];
		std::memcpy(shadowMatrix, sunIdentity, sizeof(shadowMatrix));
		cmd->SetTexture("shadow_buffer", shadow);
		cmd->SetUniformMatrix("shadow_matrix", shadowMatrix);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();
		EndF(dev, win);
		auto sunPixels = ReadTex(dev, sunRT.Color, "directional light color upload");
		const size_t sunCenter = (32 * 64 + 32) * 4;
		if (sunPixels.Pixels.size() > sunCenter + 3)
			RecordEvidence("sun_center=" + std::to_string(sunPixels.Pixels[sunCenter]) + ","
				+ std::to_string(sunPixels.Pixels[sunCenter + 1]) + "," + std::to_string(sunPixels.Pixels[sunCenter + 2]));
		CheckMsg(sunPixels.Pixels.size() > sunCenter + 2 && sunPixels.Pixels[sunCenter] > 0
			&& sunPixels.Pixels[sunCenter] > sunPixels.Pixels[sunCenter + 1]
			&& sunPixels.Pixels[sunCenter + 1] > sunPixels.Pixels[sunCenter + 2],
			"SunLight preserves explicit light_color");

		const std::string shadedPath = std::string(FURY_D3D12_COMMAND_EXAMPLES) + "/Resource/Shader/Lambert/ClusteredLight.glsl";
		auto clusteredShader = Shader::Create("CS_ClusteredLight", ShaderType::OTHER);
		CHECK(clusteredShader->LoadAndCompile(shadedPath, false));
		auto shadedModule = clusteredShader->GetRHIModule();
		CheckMsg(shadedModule != nullptr && shadedModule->IsValid(), "production ClusteredLight module compiled and valid");
		auto shadedPipe = MakePipe(dev, "CS_ClusteredLightPipe", shadedModule, {
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0),
			Attr("vertex_uv", RHIVertexFormat::FLOAT2, 8, 1, 1)
		});
		const float uv[12] = { 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1 };
		auto uvVB = MakeBuf(dev, "CS_ClusteredUvVB", RHIBufferType::VERTEX, sizeof(uv), 8, uv);
		const unsigned char depthPixel[4] = { 3, 0, 0, 255 };
		auto depth = MakeColorTex(dev, "CS_ClusteredDepth", 1, 1);
		dev->UpdateTexture(depth, depthPixel, sizeof(depthPixel));
		auto depthPixels = ReadTex(dev, depth, "clustered depth upload");
		if (!depthPixels.Pixels.empty()) RecordEvidence("clustered_depth_pixel=" + std::to_string(depthPixels.Pixels[0]));
		const unsigned char normalPixel[4] = { 128, 128, 255, 255 };
		const unsigned char diffusePixel[4] = { 255, 255, 255, 0 };
		auto normal = MakeColorTex(dev, "CS_ClusteredNormal", 1, 1);
		auto diffuse = MakeColorTex(dev, "CS_ClusteredDiffuse", 1, 1);
		dev->UpdateTexture(normal, normalPixel, sizeof(normalPixel));
		dev->UpdateTexture(diffuse, diffusePixel, sizeof(diffusePixel));
		float identity[16] = {};
		for (int diagonal = 0; diagonal < 4; ++diagonal) identity[diagonal * 5] = 1.0f;
		float shadowMatrices[6 * 16];
		for (int matrix = 0; matrix < 6; ++matrix) std::memcpy(shadowMatrices + matrix * 16, identity, sizeof(identity));
		Target2D shadedRT = MakeTarget2D(dev, "CS_ClusteredShaded_RT", 64, 64);

		BeginF(dev);
		cmd->BeginRenderTargets(shadedRT.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetPipeline(shadedPipe);
		auto d3dShaded = std::dynamic_pointer_cast<D3D12ShaderModule>(shadedModule);
		if (d3dShaded != nullptr)
		{
			const auto &resources = d3dShaded->GetSidecar().resources;
			for (size_t i = 0; i < resources.size(); ++i)
			{
				if (!resources[i].isGlobals) continue;
				RecordEvidence("clustered_globals=" + resources[i].name + " space=" + std::to_string(resources[i].space)
					+ " root=" + std::to_string(d3dShaded->GetResourceBinding(i).rootParameterIndex));
				for (const auto &member : resources[i].members)
					if (member.logicalName == "camera_far" || member.logicalName == "projection_matrix")
						RecordEvidence("clustered_member=" + member.name + " offset=" + std::to_string(member.offset)
							+ " size=" + std::to_string(member.size));
			}
		}
		CHECK(cmd->ResolveUniform("camera_far") >= 0);
		CHECK(cmd->ResolveUniform("projection_matrix") >= 0);
		CHECK(cmd->ResolveUniform("camera_world") >= 0);
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetViewport(0, 0, 64, 64);
		cmd->SetVertexBuffer(fx.QuadVB, 0);
		cmd->SetVertexBuffer(uvVB, 1);
		cmd->SetIndexBuffer(fx.QuadIB);
		cmd->SetStorageBufferNamed("ClusterLightBuffer", 0, lights);
		cmd->SetStorageBufferNamed("ClusterCountBuffer", 1, counts);
		cmd->SetStorageBufferNamed("ClusterIndexBuffer", 2, indices);
		cmd->SetTexture("gbuffer_depth", depth);
		cmd->SetTexture("gbuffer_normal", normal);
		cmd->SetTexture("gbuffer_diffuse", diffuse);
		for (int i = 0; i < 6; ++i)
		{
			cmd->SetTexture("u_point_shadow[" + std::to_string(i) + "]",
				dev->GetFallbackTexture(TextureType::TEXTURE_CUBE_MAP));
			cmd->SetTexture("u_spot_shadow[" + std::to_string(i) + "]",
				dev->GetFallbackTexture(TextureType::TEXTURE_2D));
		}
		cmd->SetUniformMatrices("u_spot_shadow_matrix", 6, shadowMatrices);
		cmd->SetUniformMatrix("projection_matrix", identity);
		cmd->SetUniformMatrix("camera_world", identity);
		cmd->SetUniformFloat("camera_far", 1000.0f);
		cmd->SetUniformFloat("u_cluster_viewport", 64.0f, 64.0f);
		cmd->SetUniformFloat("u_cluster_near_far", 0.1f, 1000.0f);
		cmd->DrawIndexed(6);
		cmd->EndRenderTargets();
		EndF(dev, win);

		auto shaded = ReadTex(dev, shadedRT.Color, "clustered light shaded output");
		const size_t center = (32 * 64 + 32) * 4;
		if (shaded.Pixels.size() > center + 3)
			RecordEvidence("clustered_light_center=" + std::to_string(shaded.Pixels[center]) + ","
				+ std::to_string(shaded.Pixels[center + 1]) + "," + std::to_string(shaded.Pixels[center + 2])
				+ "," + std::to_string(shaded.Pixels[center + 3]));
		CheckMsg(shaded.Pixels.size() > center + 3 && shaded.Pixels[center] > 0
			&& shaded.Pixels[center] > shaded.Pixels[center + 1]
			&& shaded.Pixels[center + 1] > shaded.Pixels[center + 2],
			"ClusteredLight produces colored local-light output");
		CheckClean(dev, vErr, vMsg, "cluster_assign_light_readback");
	}

	void TestProductionIndirect(RHID3D12Device *dev, PlatformWindow *win,
		size_t &vErr, size_t &vMsg)
	{
		Phase("production_indirect_conversion_identity_count_chunks");
		auto vs = SourceBlob(kVSIndirect);
		vs.Defines.push_back({ "CLUSTER_BASE_INSTANCE", "1" });
		auto fs = SourceBlob(kFSAttr);
		auto module = dev->CreateShaderModule("CS_IndirectIdentity", vs, fs, RHIShaderBlob{});
		CheckMsg(module != nullptr && module->IsValid(), "indirect identity module compiled and valid");
		auto d3dModule = std::dynamic_pointer_cast<D3D12ShaderModule>(module);
		CHECK(d3dModule != nullptr && d3dModule->GetRootConstantParameterIndex() >= 0);
		auto pipeline = MakePipe(dev, "CS_IndirectIdentityPipe", module, {
			Attr("vertex_position", RHIVertexFormat::FLOAT3, 12, 0, 0)
		});

		auto *indirect = dev->GetIndirectContext();
		CHECK(indirect != nullptr);
		std::string error;
		CHECK(indirect != nullptr && indirect->Initialize("", &error));
		if (indirect == nullptr || pipeline == nullptr) return;
		indirect->ResetStats();
		indirect->SetMaxDrawIndirectCount(2);

		const float triPos[18] = {
			-1, -1, 0, 1, -1, 0, 0, 1, 0,
			-1, -1, 0, 1, -1, 0, 0, 1, 0
		};
		const uint32_t triIdx[6] = { 0, 1, 2, 3, 4, 5 };
		const float colors[12] = {
			1, 0, 0, 1,
			0, 1, 0, 1,
			0, 0, 1, 1
		};
		RHIIndirectDrawArgs args[3] = {};
		for (uint32_t i = 0; i < 3; ++i)
		{
			args[i].indexCount = 3;
			args[i].instanceCount = 1;
			args[i].firstIndex = i == 1 ? 3 : 0;
			args[i].firstInstance = i;
		}
		const uint32_t counts[3] = { 2, 0, 0 };
		auto posVB = MakeBuf(dev, "CS_IndirectPosVB", RHIBufferType::VERTEX, sizeof(triPos), 12, triPos);
		auto idxVB = MakeBuf(dev, "CS_IndirectIdxIB", RHIBufferType::INDEX, sizeof(triIdx), 0, triIdx);
		auto recBuf = MakeBuf(dev, "CS_IndirectRecords", RHIBufferType::STORAGE, sizeof(colors), 16, colors);
		auto argBuf = MakeBuf(dev, "CS_IndirectCanonical", RHIBufferType::STORAGE, sizeof(args), 20, args);
		auto countBuf = MakeBuf(dev, "CS_IndirectCounts", RHIBufferType::STORAGE, sizeof(counts), 4, counts);
		auto nativeReadback = MakeBuf(dev, "CS_IndirectNativeReadback", RHIBufferType::STORAGE,
			3 * D3D12IndirectContext::GetNativeArgumentStride(), 0, nullptr);

		RHIIndirectBatchDesc desc;
		desc.Arguments = argBuf;
		desc.Counts = countBuf;
		desc.Capacity = 3;
		desc.Pipeline = pipeline;
		desc.IndexBuffer = idxVB;
		desc.VertexBuffers.push_back({ 0, posVB });
		desc.StorageBuffers.push_back({ "VisibleRecords", 0, recBuf });
		auto batch = indirect->CreateBatch(desc);
		CHECK(batch != nullptr);

		Target2D rt = MakeTarget2D(dev, "CS_Indirect_RT", 64, 64);
		auto *cmd = dev->GetCommandList();
		BeginF(dev);
		cmd->BeginRenderTargets(rt.Set, ClearMode::COLOR, Color(0, 0, 0, 1));
		cmd->SetDepthState(CompareMode::LESS, false, false);
		cmd->SetColorWriteEnabled(true);
		cmd->SetBlendMode(BlendMode::REPLACE);
		cmd->SetCullMode(CullMode::NONE);
		cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
		cmd->SetViewport(0, 0, 64, 64);
		RHIIndirectBatchDesc invalidDesc = desc;
		invalidDesc.ArgumentOffset = 1;
		CHECK(!cmd->PrepareIndirectBatch(indirect->CreateBatch(invalidDesc)));
		invalidDesc = desc;
		invalidDesc.Capacity = 4;
		CHECK(!cmd->PrepareIndirectBatch(indirect->CreateBatch(invalidDesc)));
		invalidDesc = desc;
		invalidDesc.CountOffset = sizeof(counts);
		CHECK(!cmd->PrepareIndirectBatch(indirect->CreateBatch(invalidDesc)));
		CHECK(cmd->PrepareIndirectBatch(batch));

		auto nativeBatch = std::dynamic_pointer_cast<D3D12IndirectBatch>(batch);
		auto nativeDst = std::dynamic_pointer_cast<D3D12Buffer>(nativeReadback);
		CHECK(nativeBatch != nullptr && nativeBatch->IsPrepared());
		CHECK(nativeDst != nullptr);
		if (nativeDst != nullptr)
		{
			nativeDst->Transition(dev->GetNativeCommandList(), D3D12_RESOURCE_STATE_COPY_DEST);
			CHECK(indirect->CopyNativeArgumentsForDiagnostic(batch, nativeDst->Get(), 0,
				3 * D3D12IndirectContext::GetNativeArgumentStride(), nullptr, &error));
		}
		CHECK(cmd->DrawIndexedIndirect(batch));
		cmd->EndRenderTargets();
		EndF(dev, win);

		const auto &stats = indirect->GetStats();
		CHECK(stats.PrepareCalls == 1);
		CHECK(stats.ConversionDispatches == 1);
		CHECK(stats.ConvertedRecords == 3);
		CHECK(stats.ExecuteCalls == 1);
		CHECK(stats.ChunkExecutions == 2);
		CHECK(stats.LastChunkCount == 2);
		CHECK(stats.LastMaxCommandCount == 2);
		CHECK(stats.GpuCountReadbacks == 0);

		RHIBufferReadbackRequest request;
		request.Buffer = nativeReadback;
		request.Size = 3 * D3D12IndirectContext::GetNativeArgumentStride();
		RHIBufferReadbackResult readback;
		CHECK(dev->ReadbackBuffer(request, readback));
		struct NativeRecord
		{
			uint32_t visibleRecordId;
			D3D12_DRAW_INDEXED_ARGUMENTS draw;
		};
		static_assert(sizeof(NativeRecord) == 24, "native test record stride");
		CHECK(readback.Bytes.size() == 3 * sizeof(NativeRecord));
		if (readback.Bytes.size() == 3 * sizeof(NativeRecord))
		{
			NativeRecord records[3];
			std::memcpy(records, readback.Bytes.data(), sizeof(records));
			for (uint32_t i = 0; i < 3; ++i)
			{
				CHECK(records[i].visibleRecordId == i);
				CHECK(records[i].draw.IndexCountPerInstance == 3);
				CHECK(records[i].draw.InstanceCount == 1);
				CHECK(records[i].draw.StartIndexLocation == (i == 1 ? 3u : 0u));
				CHECK(records[i].draw.BaseVertexLocation == 0);
				CHECK(records[i].draw.StartInstanceLocation == 0);
			}
		}

		auto px = ReadTex(dev, rt.Color, "indirect identity and GPU count");
		CheckPx(px, 16, 32, 255, 0, 0, "visible record 0 red on left");
		CheckPx(px, 48, 32, 0, 255, 0, "visible record 1 green on right");
		CheckPx(px, 32, 32, 0, 0, 0, "record 2 beyond GPU count not drawn");
		CheckClean(dev, vErr, vMsg, "production_indirect_conversion_identity_count_chunks");

		Phase("indirect_in_flight_batch_retention");
		std::vector<Target2D> queuedTargets;
		std::vector<D3D12BufferRef> queuedNative;
		for (int frame = 0; frame < 3; ++frame)
			queuedTargets.push_back(MakeTarget2D(dev, "CS_IndirectQueued" + std::to_string(frame), 64, 64));
		for (int frame = 0; frame < 3; ++frame)
		{
			const uint32_t leftId = static_cast<uint32_t>(frame & 1);
			args[0].firstInstance = leftId;
			args[1].firstInstance = 1u - leftId;
			dev->UpdateBuffer(argBuf, args, sizeof(args));
			BeginF(dev);
			cmd->BeginRenderTargets(queuedTargets[frame].Set, ClearMode::COLOR, Color(0, 0, 0, 1));
			cmd->SetDepthState(CompareMode::LESS, false, false);
			cmd->SetColorWriteEnabled(true);
			cmd->SetBlendMode(BlendMode::REPLACE);
			cmd->SetCullMode(CullMode::NONE);
			cmd->SetPrimitiveMode(RHIPrimitiveMode::TRIANGLES);
			cmd->SetViewport(0, 0, 64, 64);
			CHECK(cmd->PrepareIndirectBatch(batch));
			queuedNative.push_back(nativeBatch->GetNativeArgumentBuffer());
			if (frame > 0) CHECK(queuedNative[frame] != queuedNative[frame - 1]);
			CHECK(cmd->DrawIndexedIndirect(batch));
			cmd->EndRenderTargets();
			EndF(dev, win);
		}
		for (int frame = 0; frame < 3; ++frame)
		{
			RHIBufferReadbackRequest queuedRequest;
			queuedRequest.Buffer = queuedNative[frame];
			queuedRequest.Size = 3 * sizeof(NativeRecord);
			RHIBufferReadbackResult queuedRB;
			CHECK(dev->ReadbackBuffer(queuedRequest, queuedRB));
			if (queuedRB.Bytes.size() == 3 * sizeof(NativeRecord))
			{
				NativeRecord records[3];
				std::memcpy(records, queuedRB.Bytes.data(), sizeof(records));
				CHECK(records[0].visibleRecordId == static_cast<uint32_t>(frame & 1));
				CHECK(records[1].visibleRecordId == static_cast<uint32_t>(1 - (frame & 1)));
			}
			auto queued = ReadTex(dev, queuedTargets[frame].Color, "queued indirect frame " + std::to_string(frame));
			const bool swapped = (frame & 1) != 0;
			CheckPx(queued, 16, 32, swapped ? 0 : 255, swapped ? 255 : 0, 0,
				"queued frame left ID retained " + std::to_string(frame));
			CheckPx(queued, 48, 32, swapped ? 255 : 0, swapped ? 0 : 255, 0,
				"queued frame right ID retained " + std::to_string(frame));
		}
		CHECK(stats.PrepareCalls == 4);
		CHECK(stats.ConversionDispatches == 4);
		CHECK(stats.ConvertedRecords == 12);
		CHECK(stats.ExecuteCalls == 4);
		CHECK(stats.ChunkExecutions == 8);
		CHECK(stats.GpuCountReadbacks == 0);
		CheckClean(dev, vErr, vMsg, "indirect_in_flight_batch_retention");
	}
}

int main(int argc, char **argv)
{
	setvbuf(stdout, nullptr, _IONBF, 0);
	const std::string reportPath = argc > 1 ? argv[1] : "";

	auto &logger = fury::Log<0>::Initialize(
		fury::LogLevel::DBUG, nullptr, false,
		[](std::ostream &out, const fury::Record &r) { out << r.stream.str(); }, false);

	fury::WindowCreateDesc wdesc;
	wdesc.Title = "Fury D3D12 Command State Tests";
	wdesc.Size = { 256, 256 };
	wdesc.Position = { 40, 40 };
	wdesc.HasPosition = true;
	wdesc.GraphicsApi = fury::WindowGraphicsApi::None;
	wdesc.Resizable = false;
	wdesc.Decorated = true;
	wdesc.Visible = true;

	auto window = fury::CreatePlatformWindow(fury::WindowBackend::SFML);
	if (!window || !window->Create(wdesc) || !window->IsOpen())
	{
		RecordEvidence("result=FAIL reason=window_creation_failed");
		if (logger) logger.reset();
		return 1;
	}
	for (int i = 0; i < 20; ++i) { Pump(window.get()); Sleep(2); }

	fury::RHIWindowInfo winInfo;
	winInfo.NativeWindow = window->GetNativeWindowDesc();
	winInfo.LogicalSize = window->GetSize();
	winInfo.DrawableSize = window->GetDrawableSize();
	winInfo.DisplayScale = window->GetDisplayScale();
	winInfo.Vsync = false;

	fury::RHIDevice *baseDev = fury::CreateD3D12Device(winInfo);
	fury::RHID3D12Device *dev = dynamic_cast<fury::RHID3D12Device *>(baseDev);
	CHECK(dev != nullptr);
	if (dev) fury::GRHIDevice = dev;

	{
		size_t vErr = dev ? dev->GetValidationErrorCount() : 0;
		size_t vMsg = dev ? dev->GetValidationMessages().size() : 0;
		if (dev)
		{
			Phase("hardware_and_init_validation");
			CHECK(dev->GetBackend() == fury::RHIBackend::D3D12);
			CHECK(dev->GetCommandList() != nullptr);
			VerifyHardwareAdapter(dev);
			const bool forcedProbeFailure = std::getenv("FURY_D3D12_FORCE_COMPUTE_PROBE_FAILURE") != nullptr;
			const auto &caps = dev->GetCapabilities();
			CHECK(caps.SupportsCompute == !forcedProbeFailure);
			CHECK(caps.SupportsSSBO == !forcedProbeFailure);
			CHECK(caps.SupportsIndirectCount == !forcedProbeFailure);
			CHECK(caps.SupportsMultiDrawIndirect == !forcedProbeFailure);
			CHECK(caps.SupportsIndirectFirstInstance == !forcedProbeFailure);
			CHECK(caps.SupportsShaderDrawID == !forcedProbeFailure);
			CHECK(caps.SupportsNativeIndirectBatchEncoding == !forcedProbeFailure);
			CHECK(caps.IndirectArgumentStride == (forcedProbeFailure ? 0u : 20u));
			CheckClean(dev, vErr, vMsg, "init");

			{
				Fixtures fx = MakeFixtures(dev);
				TestUniformsAndDescriptors(dev, window.get(), fx, vErr, vMsg);
				TestMidPassStateAndLayouts(dev, window.get(), fx, vErr, vMsg);
				TestDepthFragPreZBias(dev, window.get(), fx, vErr, vMsg);
				TestSkinnedLayout(dev, window.get(), vErr, vMsg);
				TestDynamicBuffersAndLineLoops(dev, window.get(), fx, vErr, vMsg);
				TestLayeredAndMipAttachments(dev, window.get(), fx, vErr, vMsg);
				TestMidPassReadbackResume(dev, window.get(), fx, vErr, vMsg);
				TestDispatchCopyAndBlit(dev, window.get(), fx, vErr, vMsg);
				TestClusterAssignReadback(dev, window.get(), fx, vErr, vMsg);
				TestProductionIndirect(dev, window.get(), vErr, vMsg);
			}

			Phase("final_drain_and_validation");
			std::string drainErr;
			const bool drained = dev->WaitForGpu(drainErr);
			CHECK(drained);
			if (!drained) RecordEvidence("drain_error=" + drainErr);
			CHECK(dev->GetValidationErrorCount() == 0);
			const auto finalMsgs = dev->GetValidationMessages();
			RecordEvidence("validation_errors_final=" + std::to_string(dev->GetValidationErrorCount()));
			for (const auto &m : finalMsgs) RecordEvidence("validation_message=" + m);
			RecordEvidence("submitted_frames=" + std::to_string(dev->GetSubmittedFrameCount()));
		}
		else RecordEvidence("result=FAIL reason=device_creation_failed");
		fury::GRHIDevice = nullptr;
	}

	// All RHI shared_ptr fixtures were destroyed above; device can now be deleted safely.
	delete baseDev;
	baseDev = nullptr;
	window->Close();
	window.reset();
	if (logger) logger.reset();

	RecordEvidence("failures=" + std::to_string(g_Failures));
	RecordEvidence("checks=" + std::to_string(g_Checks));
	RecordEvidence(std::string("result=") + ((g_Failures == 0 && dev != nullptr) ? "PASS" : "FAIL"));

	if (!reportPath.empty())
	{
		FILE *out = nullptr;
		if (fopen_s(&out, reportPath.c_str(), "wb") == 0 && out)
		{
			const std::string text = g_Evidence.str();
			fwrite(text.data(), 1, text.size(), out);
			fclose(out);
		}
	}
	return (g_Failures == 0 && dev != nullptr) ? 0 : 1;
}
