#include "Fury/RHI/D3D12/D3D12ShaderCompiler.h"

#include "Fury/ShaderCache.h"

#include <algorithm>
#include <cstring>

namespace fury
{
	namespace
	{
		std::string StageSemanticName(const std::string &name)
		{
			const std::string prefix = "entryPointParam_main.";
			return name.compare(0, prefix.size(), prefix) == 0 ? name.substr(prefix.size()) : name;
		}

		struct PendingBinding
		{
			const spirv_cross::Resource *resource = nullptr;
			uint32_t set = 0;
			uint32_t binding = 0;
			uint32_t count = 1;
			bool cbv = false;
			bool srv = false;
			bool uav = false;
			bool sampler = false;
			spirv_cross::HLSLResourceBinding native;
		};
	}

	void RemapD3d12HlslResourceBindings(spirv_cross::CompilerHLSL &compiler, spv::ExecutionModel stage,
		bool reserveRootConstant)
	{
		const auto resources = compiler.get_shader_resources();
		std::vector<PendingBinding> pending;
		auto add = [&](const spirv_cross::Resource &resource, bool cbv, bool srv, bool uav, bool sampler)
		{
			PendingBinding item;
			item.resource = &resource;
			item.set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			item.binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			item.cbv = cbv;
			item.srv = srv;
			item.uav = uav;
			item.sampler = sampler;
			const auto &type = compiler.get_type(resource.type_id);
			for (uint32_t dimension : type.array)
				item.count *= std::max(1u, dimension);
			item.native.stage = stage;
			item.native.desc_set = item.set;
			item.native.binding = item.binding;
			pending.push_back(item);
		};
		for (const auto &resource : resources.uniform_buffers)
		{
			if (reserveRootConstant && resource.name.find("VisibleRecordRoot") != std::string::npos)
				continue;
			if (reserveRootConstant && compiler.get_decoration(resource.id, spv::DecorationBinding) == 0)
				compiler.set_decoration(resource.id, spv::DecorationBinding, 1);
			add(resource, true, false, false, false);
		}
		for (const auto &resource : resources.storage_buffers)
		{
			const bool readonly = compiler.get_decoration(resource.id, spv::DecorationNonWritable) != 0;
			add(resource, false, readonly, !readonly, false);
		}
		for (const auto &resource : resources.sampled_images) add(resource, false, true, false, true);
		for (const auto &resource : resources.separate_images) add(resource, false, true, false, false);
		for (const auto &resource : resources.separate_samplers) add(resource, false, false, false, true);
		for (const auto &resource : resources.storage_images)
		{
			const bool readonly = compiler.get_decoration(resource.id, spv::DecorationNonWritable) != 0;
			add(resource, false, readonly, !readonly, false);
		}
		for (const auto &resource : resources.atomic_counters) add(resource, false, false, true, false);

		auto allocate = [&](auto flag, auto assign, uint32_t next = 0)
		{
			std::vector<PendingBinding *> ordered;
			for (auto &item : pending)
				if (item.*flag) ordered.push_back(&item);
			std::sort(ordered.begin(), ordered.end(), [](const PendingBinding *a, const PendingBinding *b)
			{
				if (a->set != b->set) return a->set < b->set;
				if (a->binding != b->binding) return a->binding < b->binding;
				return a->resource->name < b->resource->name;
			});
			for (PendingBinding *item : ordered)
			{
				const uint32_t start = std::max(item->binding, next);
				assign(*item, start);
				next = start + item->count;
			}
		};
		allocate(&PendingBinding::cbv, [](PendingBinding &item, uint32_t start)
			{ item.native.cbv = { item.set, start }; }, reserveRootConstant ? 1u : 0u);
		allocate(&PendingBinding::srv, [](PendingBinding &item, uint32_t start)
			{ item.native.srv = { item.set, start }; });
		allocate(&PendingBinding::uav, [](PendingBinding &item, uint32_t start)
			{ item.native.uav = { item.set, start }; });
		allocate(&PendingBinding::sampler, [](PendingBinding &item, uint32_t start)
			{ item.native.sampler = { item.set, start }; });
		for (const auto &item : pending)
			compiler.add_hlsl_resource_binding(item.native);
	}

	std::string D3d12ShaderProfile(const std::string &stage, uint32_t shaderModel)
	{
		if (shaderModel != 60 && shaderModel != 66) return "";
		const char *prefix = nullptr;
		if (stage == "vertex") prefix = "vs_6_";
		else if (stage == "fragment") prefix = "ps_6_";
		else if (stage == "compute") prefix = "cs_6_";
		if (!prefix) return "";
		return std::string(prefix) + (shaderModel == 60 ? "0" : "6");
	}

	bool CompileSpirvToD3d12(const D3D12ShaderStageRequest &request,
		D3D12ShaderStageOutput &out, std::string &error)
	{
		const std::string profile = D3d12ShaderProfile(request.stage, request.shaderModel);
		const std::string context = "shader=" + request.shader + " stage=" + request.stage
			+ " permutation=" + request.permutation + " profile=" + profile;
		if (profile.empty())
		{
			error = context + ": unsupported stage or shader model";
			return false;
		}
		if (request.spirv.empty() || request.spirv.size() % 4 != 0)
		{
			error = context + ": malformed SPIR-V";
			return false;
		}
		std::vector<unsigned char> spirv = request.spirv;
		if (!RewriteShaderDescriptorSets(spirv, request.registerSpace, request.stage.c_str(), error))
		{
			error = context + ": " + error;
			return false;
		}
		std::vector<uint32_t> words(spirv.size() / 4);
		std::memcpy(words.data(), spirv.data(), spirv.size());
		try
		{
			spirv_cross::CompilerHLSL compiler(words.data(), words.size());
			spirv_cross::CompilerHLSL::Options options;
			options.shader_model = request.shaderModel;
			options.use_entry_point_name = true;
			options.user_semantic = true;
			options.preserve_linkable_stage_io = !request.pruneUnconsumedOutputs;
			compiler.set_hlsl_options(options);
			auto commonOptions = compiler.get_common_options();
			commonOptions.vertex.flip_vert_y = request.flipClipY;
			compiler.set_common_options(commonOptions);
			if (request.indirectRootConstant)
			{
				spirv_cross::RootConstants root = {};
				root.start = 0;
				root.end = 4;
				root.binding = 0;
				root.space = request.registerSpace;
				compiler.set_root_constant_layouts({ root });
			}
			spv::ExecutionModel model = spv::ExecutionModelMax;
			for (const auto &entry : compiler.get_entry_points_and_stages())
			{
				model = entry.execution_model;
				if (entry.name != request.entryPoint)
					compiler.rename_entry_point(entry.name, request.entryPoint, entry.execution_model);
			}
			if (model == spv::ExecutionModelMax)
			{
				error = context + ": missing SPIR-V entry point";
				return false;
			}
			for (const auto &output : compiler.get_shader_resources().stage_outputs)
				if (!output.name.empty())
					compiler.set_decoration_string(output.id, spv::DecorationUserSemantic, StageSemanticName(output.name));
			if (model != spv::ExecutionModelVertex)
				for (const auto &input : compiler.get_shader_resources().stage_inputs)
					if (!input.name.empty())
						compiler.set_decoration_string(input.id, spv::DecorationUserSemantic, StageSemanticName(input.name));
			if (model == spv::ExecutionModelVertex && request.pruneUnconsumedOutputs)
			{
				auto active = compiler.get_active_interface_variables();
				for (const auto &output : compiler.get_shader_resources().stage_outputs)
				{
					if (!compiler.has_decoration(output.id, spv::DecorationLocation)) continue;
					const std::string semanticName = StageSemanticName(output.name);
					bool consumed = false;
					for (const auto &name : request.consumedOutputNames)
					{
						if (name == semanticName) consumed = true;
						else if (name.size() > semanticName.size() + 1
							&& name.compare(0, semanticName.size() + 1, semanticName + "_") == 0
							&& std::all_of(name.begin() + semanticName.size() + 1, name.end(),
								[](char c) { return c >= '0' && c <= '9'; }))
							consumed = true;
						if (consumed) break;
					}
					if (!consumed) active.erase(output.id);
				}
				compiler.set_enabled_interface_variables(std::move(active));
			}
			RemapD3d12HlslResourceBindings(compiler, model,
				request.indirectRootConstant && model == spv::ExecutionModelVertex);
			out.hlsl = compiler.compile();
		}
		catch (const std::exception &e)
		{
			error = context + ": SPIRV-Cross HLSL failed: " + e.what();
			return false;
		}
		D3D12DxcRequest dxc;
		dxc.shader = request.shader;
		dxc.stage = request.stage;
		dxc.permutation = request.permutation;
		dxc.entryPoint = request.entryPoint;
		dxc.profile = profile;
		dxc.hlsl = out.hlsl;
		D3D12DxcOutput compiled;
		if (!CompileD3d12Hlsl(dxc, compiled, error)) return false;
		out.dxil = std::move(compiled.dxil);
		return true;
	}
}
