#include "Fury/WgslCompiler.h"

#include <algorithm>
#include <functional>
#include <set>

#if defined(FURY_HEADLESS_CLI) && defined(FURY_WITH_TINT) && FURY_WITH_TINT

#include <algorithm>
#include <set>
#include <sstream>
#include <unordered_map>

#include "src/tint/api/tint.h"
#include "src/tint/api/common/binding_point.h"
#include "src/tint/lang/core/enums.h"
#include "src/tint/lang/core/ir/module.h"
#include "src/tint/lang/core/ir/transform/binding_remapper.h"
#include "src/tint/lang/core/ir/var.h"
#include "src/tint/lang/core/type/memory_view.h"
#include "src/tint/lang/core/type/sampler.h"
#include "src/tint/lang/core/type/storage_texture.h"
#include "src/tint/lang/core/type/external_texture.h"
#include "src/tint/lang/core/type/texture.h"
#include "src/tint/lang/spirv/reader/reader.h"
#include "src/tint/lang/wgsl/inspector/inspector.h"
#include "src/tint/lang/wgsl/reader/reader.h"
#include "src/tint/lang/wgsl/writer/writer.h"

#ifndef FURY_DAWN_REVISION
#define FURY_DAWN_REVISION "unknown"
#endif

namespace fury
{
	namespace
	{
		struct TintRuntime
		{
			TintRuntime() { tint::Initialize(); }
			~TintRuntime() { tint::Shutdown(); }
		};

		const char *ResourceTypeName(tint::inspector::ResourceBinding::ResourceType type)
		{
			using R = tint::inspector::ResourceBinding::ResourceType;
			switch (type)
			{
			case R::kUniformBuffer: return "uniform_buffer";
			case R::kStorageBuffer: return "storage_buffer";
			case R::kReadOnlyStorageBuffer: return "read_only_storage_buffer";
			case R::kSampler: return "sampler";
			case R::kSampledTexture: return "sampled_texture";
			case R::kMultisampledTexture: return "multisampled_texture";
			case R::kWriteOnlyStorageTexture: return "write_only_storage_texture";
			case R::kReadOnlyStorageTexture: return "read_only_storage_texture";
			case R::kReadWriteStorageTexture: return "read_write_storage_texture";
			case R::kDepthTexture: return "depth_texture";
			case R::kDepthMultisampledTexture: return "depth_multisampled_texture";
			case R::kExternalTexture: return "external_texture";
			case R::kReadOnlyTexelBuffer: return "read_only_texel_buffer";
			case R::kReadWriteTexelBuffer: return "read_write_texel_buffer";
			case R::kInputAttachment: return "input_attachment";
			}
			return "unknown";
		}

		const char *DimensionName(tint::inspector::ResourceBinding::TextureDimension dim)
		{
			using D = tint::inspector::ResourceBinding::TextureDimension;
			switch (dim)
			{
			case D::k1d: return "1d";
			case D::k2d: return "2d";
			case D::k2dArray: return "2d_array";
			case D::k3d: return "3d";
			case D::kCube: return "cube";
			case D::kCubeArray: return "cube_array";
			case D::kNone: return "none";
			}
			return "none";
		}

		const char *SampledKindName(tint::inspector::ResourceBinding::SampledKind kind)
		{
			using K = tint::inspector::ResourceBinding::SampledKind;
			switch (kind)
			{
			case K::kFloat: return "f32";
			case K::kUInt: return "u32";
			case K::kSInt: return "i32";
			case K::kFilterable: return "filterable";
			case K::kUnfilterable: return "unfilterable";
			case K::kUnknownFilterable: return "unknown_filterable";
			}
			return "unknown_filterable";
		}

		const char *SamplerTypeName(tint::inspector::ResourceBinding::SamplerType type)
		{
			using S = tint::inspector::ResourceBinding::SamplerType;
			switch (type)
			{
			case S::kComparison: return "comparison";
			case S::kFiltering: return "filtering";
			case S::kNonFiltering: return "non_filtering";
			case S::kUnknownFiltering: return "unknown_filtering";
			}
			return "unknown_filtering";
		}

		const char *TexelFormatName(tint::inspector::ResourceBinding::TexelFormat format)
		{
			using F = tint::inspector::ResourceBinding::TexelFormat;
			switch (format)
			{
			case F::kR8Unorm: return "r8unorm";
			case F::kRg8Unorm: return "rg8unorm";
			case F::kRgba8Unorm: return "rgba8unorm";
			case F::kRgba8Snorm: return "rgba8snorm";
			case F::kRgba8Uint: return "rgba8uint";
			case F::kRgba8Sint: return "rgba8sint";
			case F::kR16Float: return "r16float";
			case F::kRg16Float: return "rg16float";
			case F::kRgba16Float: return "rgba16float";
			case F::kR32Float: return "r32float";
			case F::kRg32Float: return "rg32float";
			case F::kRgba32Float: return "rgba32float";
			case F::kR32Uint: return "r32uint";
			case F::kRg32Uint: return "rg32uint";
			case F::kRgba32Uint: return "rgba32uint";
			case F::kBgra8Unorm: return "bgra8unorm";
			default: return "none";
			}
		}
		std::string Trim(std::string value)
		{
			const size_t first = value.find_first_not_of(" \t\r\n");
			if (first == std::string::npos) return {};
			const size_t last = value.find_last_not_of(" \t\r\n");
			return value.substr(first, last - first + 1);
		}

		bool AddOffscreenEntry(const std::string& wgsl, std::string& out, std::string& error)
		{
			const size_t vertex = wgsl.find("@vertex");
			const size_t main = vertex == std::string::npos ? std::string::npos : wgsl.find("fn main(", vertex);
			const size_t open = main == std::string::npos ? std::string::npos : wgsl.find('{', main);
			if (open == std::string::npos)
			{
				error = "cannot locate Tint vertex wrapper for offscreen entry";
				return false;
			}
			size_t end = open + 1;
			int depth = 1;
			for (; end < wgsl.size() && depth > 0; ++end)
			{
				if (wgsl[end] == '{') ++depth;
				else if (wgsl[end] == '}') --depth;
			}
			if (depth != 0)
			{
				error = "unterminated Tint vertex wrapper";
				return false;
			}
			std::string function = wgsl.substr(main, end - main);
			const size_t localOpen = function.find('{');
			const size_t arrow = function.find("->");
			const size_t returnPos = function.rfind("return ");
			const size_t semicolon = returnPos == std::string::npos ? std::string::npos : function.find(';', returnPos);
			if (localOpen == std::string::npos || arrow == std::string::npos || returnPos == std::string::npos
				|| semicolon == std::string::npos || function.find("return ") != returnPos)
			{
				error = "unexpected Tint vertex wrapper shape";
				return false;
			}
			const std::string returnType = Trim(function.substr(arrow + 2, localOpen - arrow - 2));
			const std::string expression = Trim(function.substr(returnPos + 7, semicolon - returnPos - 7));
			std::string positionMember;
			const bool directVector = returnType.find("vec4") != std::string::npos;
			if (!directVector)
			{
				const size_t structure = wgsl.find("struct " + returnType);
				const size_t position = structure == std::string::npos ? std::string::npos
					: wgsl.find("@builtin(position)", structure);
				const size_t memberStart = position == std::string::npos ? std::string::npos : wgsl.find(')', position) + 1;
				const size_t memberEnd = memberStart == std::string::npos ? std::string::npos : wgsl.find(':', memberStart);
				if (memberEnd == std::string::npos)
				{
					error = "cannot locate position member in Tint vertex output";
					return false;
				}
				positionMember = Trim(wgsl.substr(memberStart, memberEnd - memberStart));
			}
			if (positionMember.empty() && !directVector)
			{
				error = "empty position member in Tint vertex output";
				return false;
			}
			const std::string access = positionMember.empty() ? "y" : positionMember + ".y";
			const std::string replacement = "var fury_offscreen = " + expression + ";\n  fury_offscreen." + access
				+ " = -fury_offscreen." + access + ";\n  return fury_offscreen;";
			function.replace(returnPos, semicolon - returnPos + 1, replacement);
			function.replace(0, 8, "fn main_offscreen(");
			out = wgsl + "\n@vertex\n" + function + "\n";
			return true;
		}
	}

	const char *WgslCompilerRevision()
	{
		return FURY_DAWN_REVISION;
	}

	bool IsWgslCompilerAvailable()
	{
		return true;
	}

	bool CompileSpirvToWgsl(const char *shaderName, const char *stageName,
		uint32_t stageGroup, unsigned int stageVisibility, ShaderStageCompile &stage,
		std::string &error)
	{
		static TintRuntime runtime;
		stage.stageVisibility = stageVisibility;
		const std::string prefix = std::string(shaderName) + ": " + stageName + ": ";
		if (stage.spirv.size() < 20 || stage.spirv.size() % 4 != 0)
		{
			error = prefix + "malformed SPIR-V for Tint";
			return false;
		}
		const auto *words = reinterpret_cast<const uint32_t *>(stage.spirv.data());
		std::vector<uint32_t> module(words, words + stage.spirv.size() / 4);

		auto ir = tint::spirv::reader::ReadIR(module);
		if (ir != tint::Success)
		{
			error = prefix + "Tint SPIR-V reader failed: " + ir.Failure().reason;
			return false;
		}

		std::vector<tint::BindingPoint> uniforms, textures, samplers;
		for (auto *inst : *ir.Get().root_block)
		{
			auto *var = inst->As<tint::core::ir::Var>();
			if (!var || !var->Alive())
				continue;
			const auto bp = var->BindingPoint();
			if (!bp)
				continue;
			const auto *view = var->Result()->Type()->As<tint::core::type::MemoryView>();
			if (!view)
			{
				error = prefix + "unsupported bound resource at binding " + std::to_string(bp->binding);
				return false;
			}
			const auto *store = view->StoreType();
			if (view->AddressSpace() == tint::core::AddressSpace::kUniform)
				uniforms.push_back(*bp);
			else if (store->Is<tint::core::type::StorageTexture>()
				|| store->Is<tint::core::type::ExternalTexture>()
				|| view->AddressSpace() == tint::core::AddressSpace::kStorage)
			{
				error = prefix + "unsupported storage resource at binding " + std::to_string(bp->binding);
				return false;
			}
			else if (store->Is<tint::core::type::Texture>())
				textures.push_back(*bp);
			else if (store->Is<tint::core::type::Sampler>())
				samplers.push_back(*bp);
			else
			{
				error = prefix + "unsupported resource type at binding " + std::to_string(bp->binding);
				return false;
			}
		}
		auto byPoint = [](const tint::BindingPoint &a, const tint::BindingPoint &b) {
			return a.group != b.group ? a.group < b.group : a.binding < b.binding;
		};
		std::sort(uniforms.begin(), uniforms.end(), byPoint);
		std::sort(textures.begin(), textures.end(), byPoint);
		std::sort(samplers.begin(), samplers.end(), byPoint);
		if (uniforms.size() > 1)
		{
			error = prefix + "expected at most one globals UBO, found " + std::to_string(uniforms.size());
			return false;
		}
		if (textures.size() > WgslMaxSampledTexturesPerStage)
		{
			error = prefix + "exceeds WebGPU sampled texture limit (" + std::to_string(textures.size())
				+ " > " + std::to_string(WgslMaxSampledTexturesPerStage) + ")";
			return false;
		}
		if (samplers.size() > WgslMaxSamplersPerStage)
		{
			error = prefix + "exceeds WebGPU sampler limit (" + std::to_string(samplers.size())
				+ " > " + std::to_string(WgslMaxSamplersPerStage) + ")";
			return false;
		}

		std::unordered_map<tint::BindingPoint, tint::BindingPoint> remap;
		if (!uniforms.empty())
			remap[uniforms[0]] = tint::BindingPoint{ stageGroup, 0 };
		for (size_t i = 0; i < textures.size(); ++i)
			remap[textures[i]] = tint::BindingPoint{ stageGroup, static_cast<uint32_t>(1 + i) };
		for (size_t i = 0; i < samplers.size(); ++i)
			remap[samplers[i]] = tint::BindingPoint{ stageGroup, static_cast<uint32_t>(1 + textures.size() + i) };
		if (auto result = tint::core::ir::transform::BindingRemapper(ir.Get(), remap); result != tint::Success)
		{
			error = prefix + "Tint binding remap failed: " + result.Failure().reason;
			return false;
		}

		tint::wgsl::writer::Options writerOptions{};
		writerOptions.allowed_features = tint::wgsl::AllowedFeatures::Everything();
		auto program = tint::wgsl::writer::ProgramFromIR(ir.Get(), writerOptions);
		if (program != tint::Success)
		{
			error = prefix + "Tint WGSL program conversion failed: " + program.Failure().reason;
			return false;
		}
		auto output = tint::wgsl::writer::Generate(program.Get(), writerOptions);
		if (output != tint::Success)
		{
			error = prefix + "Tint WGSL writer failed: " + output.Failure().reason;
			return false;
		}

		tint::inspector::Inspector inspector(program.Get());
		if (inspector.has_error())
		{
			error = prefix + "Tint inspector failed: " + inspector.error();
			return false;
		}
		const auto entryPoints = inspector.GetEntryPoints();
		if (entryPoints.size() != 1
			|| (stageGroup == 0 && entryPoints[0].stage != tint::inspector::PipelineStage::kVertex)
			|| (stageGroup == 1 && entryPoints[0].stage != tint::inspector::PipelineStage::kFragment))
		{
			error = prefix + "unexpected Tint entry point stage";
			return false;
		}
		const auto &ep = entryPoints[0];
		if (stageGroup == 0)
		{
			stage.stageInputs.clear();
			for (const auto &input : ep.input_variables)
			{
				if (!input.attributes.location)
					continue;
				ShaderStageCompile::StageInput si;
				si.name = input.variable_name;
				si.location = static_cast<int>(*input.attributes.location);
				stage.stageInputs.push_back(std::move(si));
			}
			std::sort(stage.stageInputs.begin(), stage.stageInputs.end(),
				[](const auto &a, const auto &b) { return a.location < b.location; });
		}

		stage.wgslBindings.clear();
		stage.wgslSamplerPairs.clear();
		std::set<std::pair<int, int>> usedPoints;
		for (const auto &rb : inspector.GetResourceBindings(ep.name))
		{
			WgslBinding wb;
			wb.name = rb.variable_name;
			wb.resourceType = ResourceTypeName(rb.resource_type);
			wb.dimension = DimensionName(rb.dim);
			wb.sampledKind = SampledKindName(rb.sampled_kind);
			wb.samplerType = SamplerTypeName(rb.sampler_type);
			wb.imageFormat = TexelFormatName(rb.image_format);
			wb.group = static_cast<int>(rb.bind_group);
			wb.binding = static_cast<int>(rb.binding);
			wb.stageVisibility = stageVisibility;
			wb.comparison = rb.sampler_type == tint::inspector::ResourceBinding::SamplerType::kComparison;
			wb.size = rb.size;
			wb.sizeNoPadding = rb.size_no_padding;
			wb.arraySize = rb.array_size ? static_cast<int>(*rb.array_size) : -1;
			if (rb.bind_group != stageGroup || wb.binding < 0 || !usedPoints.insert({ wb.group, wb.binding }).second)
			{
				error = prefix + "binding collision or group mismatch at "
					+ std::to_string(rb.bind_group) + ":" + std::to_string(rb.binding);
				return false;
			}
			if (rb.resource_type == tint::inspector::ResourceBinding::ResourceType::kUniformBuffer)
			{
				if (rb.binding != 0 || rb.size > WgslMaxUniformBufferSize)
				{
					error = prefix + "globals UBO exceeds WebGPU size limit (" + std::to_string(rb.size)
						+ " > " + std::to_string(WgslMaxUniformBufferSize) + ")";
					return false;
				}
				stage.globalsBlockSize = static_cast<size_t>(rb.size);
			}
			stage.wgslBindings.push_back(std::move(wb));
		}
		std::sort(stage.wgslBindings.begin(), stage.wgslBindings.end(),
			[](const auto &a, const auto &b) { return a.binding < b.binding; });
		for (const auto &member : stage.globals)
		{
			if (member.offset + member.size > stage.globalsBlockSize)
			{
				error = prefix + "globals member '" + member.name + "' exceeds WGSL uniform buffer size";
				return false;
			}
		}

		for (const auto &pair : inspector.GetSamplerTextureUses(ep.name))
		{
			WgslSamplerPair sp;
			sp.textureGroup = static_cast<int>(pair.texture_binding_point.group);
			sp.textureBinding = static_cast<int>(pair.texture_binding_point.binding);
			sp.samplerGroup = static_cast<int>(pair.sampler_binding_point.group);
			sp.samplerBinding = static_cast<int>(pair.sampler_binding_point.binding);
			sp.stageVisibility = stageVisibility;
			if (!usedPoints.count({ sp.textureGroup, sp.textureBinding })
				|| !usedPoints.count({ sp.samplerGroup, sp.samplerBinding }))
			{
				error = prefix + "sampler pair references an unbound resource";
				return false;
			}
			stage.wgslSamplerPairs.push_back(sp);
		}
		std::sort(stage.wgslSamplerPairs.begin(), stage.wgslSamplerPairs.end(),
			[](const auto &a, const auto &b) {
				return a.textureBinding != b.textureBinding ? a.textureBinding < b.textureBinding
					: a.samplerBinding < b.samplerBinding;
			});

		stage.wgsl = std::move(output.Get().wgsl);
		if (stageGroup == 0 && !AddOffscreenEntry(stage.wgsl, stage.wgsl, error))
			return false;
		stage.wgslOffscreenEntryPoint = stageGroup == 0 ? "main_offscreen" : "";
		tint::Source::File source("fury.wgsl", stage.wgsl);
		auto validated = tint::wgsl::reader::Parse(&source);
		if (!validated.IsValid())
		{
			error = prefix + "generated WGSL validation failed: " + validated.Diagnostics().Str();
			return false;
		}
		tint::inspector::Inspector validatedInspector(validated);
		const size_t expectedEntries = stageGroup == 0 ? 2 : 1;
		if (validatedInspector.GetEntryPoints().size() != expectedEntries)
		{
			error = prefix + "generated WGSL entry count mismatch";
			return false;
		}
		std::string metadataError;
		if (!ValidateWgslStageMetadata(stage, metadataError))
		{
			error = prefix + metadataError;
			return false;
		}
		return true;
	}
}

#else

#ifndef FURY_DAWN_REVISION
#define FURY_DAWN_REVISION "unknown"
#endif

namespace fury
{
	const char *WgslCompilerRevision()
	{
		return FURY_DAWN_REVISION;
	}

	bool IsWgslCompilerAvailable()
	{
		return false;
	}

	bool CompileSpirvToWgsl(const char *shaderName, const char *stageName,
		uint32_t, unsigned int, ShaderStageCompile &, std::string &error)
	{
		error = std::string(shaderName) + ": " + stageName
			+ ": built without host Tint (requires FURY_HEADLESS_CLI && FURY_WITH_TINT)";
		return false;
	}
}

#endif

namespace fury
{
	bool ValidateWgslStageMetadata(const ShaderStageCompile &stage, std::string &error)
	{
		if (stage.stageVisibility != 1 && stage.stageVisibility != 2)
		{
			error = "invalid WGSL stage visibility";
			return false;
		}
		for (const auto &member : stage.globals)
		{
			if (member.offset + member.size > stage.globalsBlockSize)
			{
				error = "globals member '" + member.name + "' exceeds WGSL uniform buffer size";
				return false;
			}
		}
		const int expectedGroup = stage.stageVisibility == 1 ? 0 : 1;
		std::set<std::pair<int, int>> points;
		uint32_t textureCount = 0;
		uint32_t samplerCount = 0;
		for (const auto &binding : stage.wgslBindings)
		{
			if (binding.group != expectedGroup || binding.binding < 0
				|| !points.insert({ binding.group, binding.binding }).second)
			{
				error = "WGSL binding collision or stage-group mismatch";
				return false;
			}
			if (binding.resourceType == "uniform_buffer")
			{
				if (binding.binding != 0 || binding.size != stage.globalsBlockSize
					|| binding.size > WgslMaxUniformBufferSize || binding.sizeNoPadding > binding.size)
				{
					error = "invalid WGSL globals buffer layout";
					return false;
				}
			}
			else if (binding.resourceType == "sampled_texture" || binding.resourceType == "depth_texture"
				|| binding.resourceType == "multisampled_texture" || binding.resourceType == "depth_multisampled_texture")
				++textureCount;
			else if (binding.resourceType == "sampler")
				++samplerCount;
			else
			{
				error = "unsupported WGSL resource type '" + binding.resourceType + "'";
				return false;
			}
		}
		if (textureCount > WgslMaxSampledTexturesPerStage || samplerCount > WgslMaxSamplersPerStage)
		{
			error = "WGSL stage exceeds guaranteed texture/sampler limits";
			return false;
		}

		auto findBinding = [&](int group, int binding) -> const WgslBinding * {
			for (const auto &candidate : stage.wgslBindings)
				if (candidate.group == group && candidate.binding == binding)
					return &candidate;
			return nullptr;
		};
		std::set<std::pair<int, int>> pairs;
		for (const auto &pair : stage.wgslSamplerPairs)
		{
			if (pair.stageVisibility != stage.stageVisibility || pair.textureGroup != expectedGroup
				|| pair.samplerGroup != expectedGroup || pair.textureBinding == pair.samplerBinding
				|| !pairs.insert({ pair.textureBinding, pair.samplerBinding }).second)
			{
				error = "invalid WGSL sampler pair groups or duplicate pair";
				return false;
			}
			const WgslBinding *texture = findBinding(pair.textureGroup, pair.textureBinding);
			const WgslBinding *sampler = findBinding(pair.samplerGroup, pair.samplerBinding);
			if (texture == nullptr || sampler == nullptr || sampler->resourceType != "sampler"
				|| (texture->resourceType != "sampled_texture" && texture->resourceType != "depth_texture"
					&& texture->resourceType != "multisampled_texture"
					&& texture->resourceType != "depth_multisampled_texture"))
			{
				error = "WGSL sampler pair references missing or incompatible resources";
				return false;
			}
		}
		return true;
	}

	bool RunWgslNegativeTests(std::string &error)
	{
		ShaderStageCompile base;
		base.stageVisibility = 2;
		base.globalsBlockSize = 16;
		base.globals.push_back({ "tint", 0, 16, {} });
		base.wgslBindings.push_back({ "globalParams", "uniform_buffer", "none", "f32", "filtering", "none", 1, 0, 2, false, 16, 16, -1 });
		base.wgslBindings.push_back({ "image", "sampled_texture", "2d", "f32", "filtering", "none", 1, 1, 2, false, 0, 0, -1 });
		base.wgslBindings.push_back({ "sampler", "sampler", "none", "f32", "filtering", "none", 1, 2, 2, false, 0, 0, -1 });
		base.wgslSamplerPairs.push_back({ 1, 1, 1, 2, 2 });
		if (!ValidateWgslStageMetadata(base, error))
		{
			error = "valid WGSL metadata fixture rejected: " + error;
			return false;
		}
		const std::pair<const char *, std::function<void(ShaderStageCompile &)>> cases[] = {
			{ "binding collision", [](ShaderStageCompile &stage) { stage.wgslBindings[1].binding = 0; } },
			{ "invalid member range", [](ShaderStageCompile &stage) { stage.globals[0].offset = 8; } },
			{ "unsupported resource", [](ShaderStageCompile &stage) { stage.wgslBindings[1].resourceType = "storage_buffer"; } },
			{ "guaranteed limit overflow", [](ShaderStageCompile &stage) {
				for (int i = 0; i < 17; ++i)
				{
					WgslBinding extra = stage.wgslBindings[1];
					extra.binding = static_cast<int>(i + 1);
					stage.wgslBindings.push_back(extra);
				}
			} },
			{ "missing texture/sampler metadata", [](ShaderStageCompile &stage) { stage.wgslBindings.erase(stage.wgslBindings.begin() + 2); } }
		};
		for (const auto &test : cases)
		{
			ShaderStageCompile invalid = base;
			test.second(invalid);
			std::string diagnostic;
			if (ValidateWgslStageMetadata(invalid, diagnostic) || diagnostic.empty())
			{
				error = std::string("WGSL negative test did not reject ") + test.first;
				return false;
			}
		}
		return true;
	}
}
