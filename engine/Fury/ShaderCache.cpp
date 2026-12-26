#include "Fury/ShaderCache.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include "Fury/AssetBackend.h"
#include "Fury/DdcStore.h"
#include "Fury/FileUtil.h"
#include "Fury/HashUtil.h"
#include "Fury/Log.h"
#include "Fury/WgslCompiler.h"
#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"

#if PLATFORM_EMSCRIPTEN
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

namespace fury
{
	int g_ShaderCompilerInvocations = 0;

	namespace
	{
		const char *kCompilerVersion = "slang-2026.19+spirv-cross-1.4.363.0-cluster-ab1";
		constexpr char kD3D12DxcRevisionPin[] = "v1.10.2611";

		constexpr bool ConstStrEq(const char *a, const char *b)
		{
			while (*a && *a == *b)
			{
				++a;
				++b;
			}
			return *a == *b;
		}

#ifdef FURY_DXC_VERSION
		static_assert(ConstStrEq(kD3D12DxcRevisionPin, FURY_DXC_VERSION),
			"D3D12 DDC DXC revision must match CMake FURY_DXC_VERSION");
#endif

		bool ResolveIncludes(const std::string &src, const std::string &dir,
			std::vector<std::string> &stack, int depth, std::string &out, std::string &error)
		{
			if (depth > 8)
			{
				error = "shader include depth exceeded at " + dir;
				return false;
			}
			std::stringstream stream(src);
			std::string line;
			while (std::getline(stream, line))
			{
				const size_t start = line.find_first_not_of(" \t");
				if (start != std::string::npos && line.compare(start, 8, "#include") == 0)
				{
					const size_t open = line.find('"', start + 8);
					const size_t close = open == std::string::npos ? std::string::npos : line.find('"', open + 1);
					if (open == std::string::npos || close == std::string::npos)
					{
						error = "malformed shader include: " + line;
						return false;
					}
					const std::string path = dir + line.substr(open + 1, close - open - 1);
					if (std::find(stack.begin(), stack.end(), path) != stack.end())
					{
						error = "shader include cycle at " + path;
						return false;
					}
					std::string includeSource;
					if (!FileUtil::LoadString(path, includeSource))
					{
						error = "shader include not found: " + path;
						return false;
					}
					stack.push_back(path);
					std::string resolved;
					const std::string childDir = path.substr(0, path.find_last_of('/') + 1);
					if (!ResolveIncludes(includeSource, childDir, stack, depth + 1, resolved, error))
						return false;
					stack.pop_back();
					std::stringstream includeStream(resolved);
					std::string includeLine;
					while (std::getline(includeStream, includeLine))
					{
						const size_t version = includeLine.find_first_not_of(" \t");
						if (version != std::string::npos && includeLine.compare(version, 8, "#version") == 0)
							continue;
						out += includeLine + '\n';
					}
					continue;
				}
				out += line + '\n';
			}
			return true;
		}

		struct VersionedSource
		{
			std::string version;
			std::string body;
		};

		VersionedSource SplitVersion(const std::string &source)
		{
			VersionedSource out;
			const size_t index = source.find("#version");
			if (index != std::string::npos)
			{
				const size_t eol = source.find('\n', index);
				if (eol != std::string::npos)
					out.version = source.substr(index, eol - index + 1);
			}
			if (out.version.empty())
			{
				out.version = "#version 330 core";
				out.body = source;
			}
			else
			{
				const size_t start = index + out.version.size();
				out.body = source.substr(0, index) + source.substr(start);
			}
			return out;
		}

		std::vector<std::string> ArtifactExtensions(ShaderTarget target, bool compute)
		{
			if (compute)
			{
				switch (target)
				{
				case ShaderTarget::OpenGL: return { ".comp.glsl", ".refl" };
				case ShaderTarget::Vulkan: return { ".comp.spv", ".refl" };
				case ShaderTarget::Metal: return { ".comp.metal", ".refl" };
				case ShaderTarget::WebGPU: return {};
				case ShaderTarget::D3D12: return { ".comp.dxil", ".refl" };
				}
			}
			switch (target)
			{
			case ShaderTarget::OpenGL:
				return { ".vert.glsl", ".frag.glsl", ".refl" };
			case ShaderTarget::Vulkan:
				return { ".vert.spv", ".frag.spv", ".refl" };
			case ShaderTarget::Metal:
				return { ".vert.metal", ".frag.metal", ".refl" };
			case ShaderTarget::WebGPU:
				return { ".vert.wgsl", ".frag.wgsl", ".refl" };
			case ShaderTarget::D3D12:
				return { ".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl" };
			}
			return {};
		}

		std::string RelativePath(const DdcStore &ddc, const std::string &key, const std::string &ext)
		{
			const auto path = std::filesystem::path(ddc.PathForKey(key, ext));
			const auto relative = path.lexically_relative(std::filesystem::path(ddc.Root()));
			if (!relative.empty() && *relative.begin() != "..")
				return relative.generic_string();
			return path.generic_string();
		}

		bool ReadArtifact(const DdcStore &ddc, ShaderArtifact &artifact)
		{
			const std::string rel = RelativePath(ddc, artifact.key, artifact.extension);
			if (AssetBackend::ReadPackedBytes("DDC/" + rel, artifact.bytes))
				return true;

			std::ifstream stream(ddc.PathForKey(artifact.key, artifact.extension), std::ios::binary);
			if (!stream)
				return false;
			artifact.bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
			return stream.good() || stream.eof();
		}

		void AddString(rapidjson::Value &object, const char *name, const std::string &value,
			rapidjson::Document::AllocatorType &allocator)
		{
			rapidjson::Value key(name, allocator);
			rapidjson::Value str(value.c_str(), static_cast<rapidjson::SizeType>(value.size()), allocator);
			object.AddMember(key, str, allocator);
		}

		rapidjson::Value SerializeStage(const ShaderStageCompile &stage,
			rapidjson::Document::AllocatorType &allocator)
		{
			rapidjson::Value out(rapidjson::kObjectType);
			AddString(out, "globalsBlockName", stage.globalsBlockName, allocator);
			out.AddMember("globalsBlockSize", static_cast<uint64_t>(stage.globalsBlockSize), allocator);
			out.AddMember("globalsBlockIndex", stage.globalsBlockIndex, allocator);
			rapidjson::Value globals(rapidjson::kArrayType);
			for (const auto &member : stage.globals)
			{
				rapidjson::Value item(rapidjson::kObjectType);
				AddString(item, "name", member.name, allocator);
				item.AddMember("offset", static_cast<uint64_t>(member.offset), allocator);
				item.AddMember("size", static_cast<uint64_t>(member.size), allocator);
				rapidjson::Value defaults(rapidjson::kArrayType);
				for (unsigned char byte : member.defaultValue)
					defaults.PushBack(static_cast<unsigned int>(byte), allocator);
				item.AddMember("defaults", defaults, allocator);
				globals.PushBack(item, allocator);
			}
			out.AddMember("globals", globals, allocator);
			rapidjson::Value inputs(rapidjson::kArrayType);
			for (const auto &input : stage.stageInputs)
			{
				rapidjson::Value item(rapidjson::kObjectType);
				AddString(item, "name", input.name, allocator);
				item.AddMember("location", input.location, allocator);
				inputs.PushBack(item, allocator);
			}
			out.AddMember("stageInputs", inputs, allocator);
			rapidjson::Value storageBuffers(rapidjson::kArrayType);
			for (const auto &buffer : stage.storageBuffers)
			{
				rapidjson::Value item(rapidjson::kObjectType);
				AddString(item, "name", buffer.name, allocator);
				item.AddMember("binding", buffer.binding, allocator);
				storageBuffers.PushBack(item, allocator);
			}
			out.AddMember("storageBuffers", storageBuffers, allocator);
			return out;
		}

		std::vector<unsigned char> SerializeReflection(const ShaderModuleCompile &compiled)
		{
			rapidjson::Document doc;
			doc.SetObject();
			auto &allocator = doc.GetAllocator();
			doc.AddMember("version", 2, allocator);
			doc.AddMember("vertex", SerializeStage(compiled.vertex, allocator), allocator);
			doc.AddMember("fragment", SerializeStage(compiled.fragment, allocator), allocator);
			if (!compiled.compute.spirv.empty() || !compiled.compute.msl.empty())
			{
				doc.RemoveMember("version");
				doc.AddMember("version", 3, allocator);
				doc.AddMember("compute", SerializeStage(compiled.compute, allocator), allocator);
			}
			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			doc.Accept(writer);
			const char *text = buffer.GetString();
			return std::vector<unsigned char>(text, text + buffer.GetSize());
		}

		rapidjson::Value SerializeWgslStage(const ShaderStageCompile &stage,
			rapidjson::Document::AllocatorType &allocator)
		{
			rapidjson::Value out = SerializeStage(stage, allocator);
			AddString(out, "wgslEntryPoint", stage.wgslEntryPoint, allocator);
			AddString(out, "wgslOffscreenEntryPoint", stage.wgslOffscreenEntryPoint, allocator);
			rapidjson::Value bindings(rapidjson::kArrayType);
			for (const auto &b : stage.wgslBindings)
			{
				rapidjson::Value item(rapidjson::kObjectType);
				AddString(item, "name", b.name, allocator);
				AddString(item, "resourceType", b.resourceType, allocator);
				AddString(item, "dimension", b.dimension, allocator);
				AddString(item, "sampledKind", b.sampledKind, allocator);
				AddString(item, "samplerType", b.samplerType, allocator);
				AddString(item, "imageFormat", b.imageFormat, allocator);
				item.AddMember("group", b.group, allocator);
				item.AddMember("binding", b.binding, allocator);
				item.AddMember("stageVisibility", b.stageVisibility, allocator);
				item.AddMember("comparison", b.comparison, allocator);
				item.AddMember("size", b.size, allocator);
				item.AddMember("sizeNoPadding", b.sizeNoPadding, allocator);
				item.AddMember("arraySize", b.arraySize, allocator);
				bindings.PushBack(item, allocator);
			}
			out.AddMember("wgslBindings", bindings, allocator);
			rapidjson::Value pairs(rapidjson::kArrayType);
			for (const auto &p : stage.wgslSamplerPairs)
			{
				rapidjson::Value item(rapidjson::kObjectType);
				item.AddMember("textureGroup", p.textureGroup, allocator);
				item.AddMember("textureBinding", p.textureBinding, allocator);
				item.AddMember("samplerGroup", p.samplerGroup, allocator);
				item.AddMember("samplerBinding", p.samplerBinding, allocator);
				item.AddMember("stageVisibility", p.stageVisibility, allocator);
				pairs.PushBack(item, allocator);
			}
			out.AddMember("wgslSamplerPairs", pairs, allocator);
			return out;
		}

		std::vector<unsigned char> SerializeWgslReflection(const ShaderModuleCompile &compiled)
		{
			rapidjson::Document doc;
			doc.SetObject();
			auto &allocator = doc.GetAllocator();
			doc.AddMember("version", 4, allocator);
			doc.AddMember("wgslSchemaVersion", WgslBindingSchemaVersion, allocator);
			doc.AddMember("vertex", SerializeWgslStage(compiled.vertex, allocator), allocator);
			doc.AddMember("fragment", SerializeWgslStage(compiled.fragment, allocator), allocator);
			rapidjson::StringBuffer buffer;
			rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
			doc.Accept(writer);
			const char *text = buffer.GetString();
			return std::vector<unsigned char>(text, text + buffer.GetSize());
		}

		bool ReadString(const rapidjson::Value &object, const char *name, std::string &out)
		{
			if (!object.HasMember(name) || !object[name].IsString())
				return false;
			out.assign(object[name].GetString(), object[name].GetStringLength());
			return true;
		}

		bool DeserializeStage(const rapidjson::Value &value, ShaderStageCompile &out)
		{
			if (!value.IsObject() || !ReadString(value, "globalsBlockName", out.globalsBlockName)
				|| !value.HasMember("globalsBlockSize") || !value["globalsBlockSize"].IsUint64()
				|| !value.HasMember("globalsBlockIndex") || !value["globalsBlockIndex"].IsInt()
				|| !value.HasMember("globals") || !value["globals"].IsArray()
				|| !value.HasMember("stageInputs") || !value["stageInputs"].IsArray())
				return false;
			out.globalsBlockSize = static_cast<size_t>(value["globalsBlockSize"].GetUint64());
			out.globalsBlockIndex = value["globalsBlockIndex"].GetInt();
			for (const auto &item : value["globals"].GetArray())
			{
				ShaderStageCompile::Member member;
				if (!item.IsObject() || !ReadString(item, "name", member.name)
					|| !item.HasMember("offset") || !item["offset"].IsUint64()
					|| !item.HasMember("size") || !item["size"].IsUint64())
					return false;
				member.offset = static_cast<size_t>(item["offset"].GetUint64());
				member.size = static_cast<size_t>(item["size"].GetUint64());
				if (!item.HasMember("defaults") || !item["defaults"].IsArray())
					return false;
				for (const auto &byte : item["defaults"].GetArray())
				{
					if (!byte.IsUint() || byte.GetUint() > 255)
						return false;
					member.defaultValue.push_back(static_cast<unsigned char>(byte.GetUint()));
				}
				if (member.offset + member.size > out.globalsBlockSize
					|| member.defaultValue.size() > member.size)
					return false;
				out.globals.push_back(std::move(member));
			}
			for (const auto &item : value["stageInputs"].GetArray())
			{
				ShaderStageCompile::StageInput input;
				if (!item.IsObject() || !ReadString(item, "name", input.name)
					|| !item.HasMember("location") || !item["location"].IsInt())
					return false;
				input.location = item["location"].GetInt();
				out.stageInputs.push_back(std::move(input));
			}
			if (value.HasMember("storageBuffers"))
			{
				if (!value["storageBuffers"].IsArray())
					return false;
				for (const auto &item : value["storageBuffers"].GetArray())
				{
					ShaderStageCompile::StorageBuffer buffer;
					if (!item.IsObject() || !ReadString(item, "name", buffer.name)
						|| !item.HasMember("binding") || !item["binding"].IsInt())
						return false;
					buffer.binding = item["binding"].GetInt();
					out.storageBuffers.push_back(std::move(buffer));
				}
			}
			return true;
		}

		bool ReadWgslStage(const rapidjson::Value &value, unsigned int stageVisibility,
			ShaderStageCompile &out)
		{
			out.stageVisibility = stageVisibility;
			if (!value.IsObject() || !value.HasMember("wgslBindings") || !value["wgslBindings"].IsArray()
				|| !value.HasMember("wgslSamplerPairs") || !value["wgslSamplerPairs"].IsArray()
				|| !ReadString(value, "wgslEntryPoint", out.wgslEntryPoint)
				|| !ReadString(value, "wgslOffscreenEntryPoint", out.wgslOffscreenEntryPoint)
				|| (stageVisibility == 1 && out.wgslOffscreenEntryPoint.empty()))
				return false;
			std::vector<std::pair<int, int>> points;
			for (const auto &item : value["wgslBindings"].GetArray())
			{
				WgslBinding b;
				if (!item.IsObject()
					|| !ReadString(item, "name", b.name)
					|| !ReadString(item, "resourceType", b.resourceType)
					|| !ReadString(item, "dimension", b.dimension)
					|| !ReadString(item, "sampledKind", b.sampledKind)
					|| !ReadString(item, "samplerType", b.samplerType)
					|| !ReadString(item, "imageFormat", b.imageFormat)
					|| !item.HasMember("group") || !item["group"].IsInt()
					|| !item.HasMember("binding") || !item["binding"].IsInt()
					|| !item.HasMember("stageVisibility") || !item["stageVisibility"].IsUint()
					|| !item.HasMember("comparison") || !item["comparison"].IsBool()
					|| !item.HasMember("size") || !item["size"].IsUint64()
					|| !item.HasMember("sizeNoPadding") || !item["sizeNoPadding"].IsUint64()
					|| !item.HasMember("arraySize") || !item["arraySize"].IsInt())
					return false;
				b.group = item["group"].GetInt();
				b.binding = item["binding"].GetInt();
				b.stageVisibility = item["stageVisibility"].GetUint();
				b.comparison = item["comparison"].GetBool();
				b.size = item["size"].GetUint64();
				b.sizeNoPadding = item["sizeNoPadding"].GetUint64();
				b.arraySize = item["arraySize"].GetInt();
				if (b.group != static_cast<int>(stageVisibility == 1 ? 0 : 1) || b.binding < 0
					|| b.stageVisibility != stageVisibility || b.sizeNoPadding > b.size
					|| (b.arraySize < -1))
					return false;
				const auto point = std::make_pair(b.group, b.binding);
				if (std::find(points.begin(), points.end(), point) != points.end())
					return false;
				points.push_back(point);
				if (b.resourceType == "uniform_buffer")
				{
					if (b.binding != 0 || b.size != out.globalsBlockSize)
						return false;
				}
				out.wgslBindings.push_back(std::move(b));
			}
			for (const auto &item : value["wgslSamplerPairs"].GetArray())
			{
				WgslSamplerPair p;
				if (!item.IsObject()
					|| !item.HasMember("textureGroup") || !item["textureGroup"].IsInt()
					|| !item.HasMember("textureBinding") || !item["textureBinding"].IsInt()
					|| !item.HasMember("samplerGroup") || !item["samplerGroup"].IsInt()
					|| !item.HasMember("samplerBinding") || !item["samplerBinding"].IsInt()
					|| !item.HasMember("stageVisibility") || !item["stageVisibility"].IsUint())
					return false;
				p.textureGroup = item["textureGroup"].GetInt();
				p.textureBinding = item["textureBinding"].GetInt();
				p.samplerGroup = item["samplerGroup"].GetInt();
				p.samplerBinding = item["samplerBinding"].GetInt();
				p.stageVisibility = item["stageVisibility"].GetUint();
				if (p.stageVisibility != stageVisibility)
					return false;
				out.wgslSamplerPairs.push_back(p);
			}
			return true;
		}

		bool DeserializeWgslReflection(const std::vector<unsigned char> &bytes, ShaderModuleCompile &out)
		{
			rapidjson::Document doc;
			doc.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
			if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("version") || !doc["version"].IsInt()
				|| doc["version"].GetInt() != 4
				|| !doc.HasMember("wgslSchemaVersion") || !doc["wgslSchemaVersion"].IsUint()
				|| doc["wgslSchemaVersion"].GetUint() != WgslBindingSchemaVersion
				|| !doc.HasMember("vertex") || !doc.HasMember("fragment"))
				return false;
			if (!DeserializeStage(doc["vertex"], out.vertex)
				|| !DeserializeStage(doc["fragment"], out.fragment))
				return false;
			if (!ReadWgslStage(doc["vertex"], 1, out.vertex)
				|| !ReadWgslStage(doc["fragment"], 2, out.fragment))
				return false;
			std::string metadataError;
			return ValidateWgslStageMetadata(out.vertex, metadataError)
				&& ValidateWgslStageMetadata(out.fragment, metadataError);
		}

		bool DeserializeReflection(const std::vector<unsigned char> &bytes, ShaderModuleCompile &out,
			bool compute, ShaderTarget target)
		{
			if (target == ShaderTarget::WebGPU)
				return !compute && DeserializeWgslReflection(bytes, out);
			rapidjson::Document doc;
			doc.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
			if (doc.HasParseError() || !doc.IsObject() || !doc.HasMember("version") || !doc["version"].IsInt())
				return false;
			if (compute)
				return doc["version"].GetInt() == 3 && doc.HasMember("compute")
					&& DeserializeStage(doc["compute"], out.compute);
			return doc["version"].GetInt() == 2
				&& doc.HasMember("vertex") && doc.HasMember("fragment")
				&& DeserializeStage(doc["vertex"], out.vertex)
				&& DeserializeStage(doc["fragment"], out.fragment);
		}

		ShaderArtifact TextArtifact(const std::string &key, const std::string &ext, const std::string &text)
		{
			ShaderArtifact artifact;
			artifact.key = key;
			artifact.extension = ext;
			artifact.bytes.assign(text.begin(), text.end());
			return artifact;
		}
	}

	const char *ShaderTargetName(ShaderTarget target)
	{
		switch (target)
		{
		case ShaderTarget::OpenGL: return "opengl";
		case ShaderTarget::Vulkan: return "vulkan";
		case ShaderTarget::Metal: return "metal";
		case ShaderTarget::WebGPU: return "webgpu";
		case ShaderTarget::D3D12: return "d3d12";
		}
		return "unknown";
	}

	bool ParseShaderTarget(const std::string &name, ShaderTarget &target)
	{
		if (name == "opengl") target = ShaderTarget::OpenGL;
		else if (name == "vulkan") target = ShaderTarget::Vulkan;
		else if (name == "metal") target = ShaderTarget::Metal;
		else if (name == "webgpu") target = ShaderTarget::WebGPU;
		else if (name == "d3d12") target = ShaderTarget::D3D12;
		else return false;
		return true;
	}

	bool LoadShaderSource(const std::string &path, std::string &source, std::string &error)
	{
		std::string input;
		if (!FileUtil::LoadString(path, input))
		{
			error = "cannot read shader " + path;
			return false;
		}
		const std::string dir = path.substr(0, path.find_last_of('/') + 1);
		std::vector<std::string> stack{ path };
		source.clear();
		return ResolveIncludes(input, dir, stack, 0, source, error);
	}

	std::string BuildShaderStageSource(const std::string &source, const std::string &stageDefine,
		const std::vector<std::string> &defines, bool withEditor, bool withDebugOverlay)
	{
		VersionedSource split = SplitVersion(source);
		if (std::find(defines.begin(), defines.end(), "INSTANCE_SSBO") != defines.end()
			|| stageDefine == "COMPUTE_SHADER")
			split.version = "#version 430 core\n";
		std::string out = split.version + "\n#define " + stageDefine + "\n";
		if (std::find(defines.begin(), defines.end(), "CLUSTER_BASE_INSTANCE") != defines.end()
			|| std::find(defines.begin(), defines.end(), "CLUSTER_DRAW_ID") != defines.end())
			out += "#extension GL_ARB_shader_draw_parameters : require\n";
		if (withEditor)
			out += "#define WITH_EDITOR\n";
		if (withDebugOverlay)
			out += "#define WITH_DBG_OVERLAY\n";
		if (stageDefine == "VERTEX_SHADER" && split.body.find("FURY_MAX_SKIN_JOINTS") != std::string::npos)
			out += "#define FURY_MAX_SKIN_JOINTS " + std::to_string(MaxSkinJoints) + "\n";
		for (const auto &define : defines)
			out += "#define " + define + "\n";
		return out + split.body;
	}

	ShaderCompileInput BuildShaderCompileInput(const std::string &name, const std::string &source,
		const std::vector<std::string> &defines, bool withEditor, bool withDebugOverlay)
	{
		ShaderCompileInput input;
		input.name = name;
		input.vertexSource = BuildShaderStageSource(source, "VERTEX_SHADER", defines, withEditor, withDebugOverlay);
		input.fragmentSource = BuildShaderStageSource(source, "FRAGMENT_SHADER", defines, withEditor, withDebugOverlay);
		for (const auto &define : defines)
			input.defines.emplace_back(define, "");
		return input;
	}

	ShaderCompileInput BuildComputeShaderCompileInput(const std::string &name, const std::string &source,
		const std::vector<std::string> &defines, bool withEditor, bool withDebugOverlay)
	{
		ShaderCompileInput input;
		input.name = name;
		input.computeSource = BuildShaderStageSource(source, "COMPUTE_SHADER", defines, withEditor, withDebugOverlay);
		for (const auto &define : defines)
			input.defines.emplace_back(define, "");
		return input;
	}

#if PLATFORM_EMSCRIPTEN
		std::string PackagedShaderKey(const ShaderCompileInput& input)
		{
			static std::unordered_map<std::string, std::string> keys;
			static bool loaded = false;
			if (!loaded)
			{
				loaded = true;
				std::string text;
				if (FileUtil::LoadString("game.cookmanifest.json", text))
				{
					rapidjson::Document document;
					document.Parse(text.c_str());
					if (!document.HasParseError() && document.IsObject() && document.HasMember("shaders"))
					{
						for (const auto& entry : document["shaders"].GetArray())
						{
							if (!entry.IsObject() || !entry.HasMember("shader") || !entry.HasMember("permutation")
								|| !entry.HasMember("backend") || !entry.HasMember("key")
								|| std::string(entry["backend"].GetString()) != "webgpu")
								continue;
							std::string key = entry["key"].GetString();
							const size_t slash = key.find_last_of('/');
							const size_t dot = key.find('.', slash == std::string::npos ? 0 : slash + 1);
							if (dot == std::string::npos) continue;
							const std::string hash = key.substr(slash == std::string::npos ? 0 : slash + 1,
								dot - (slash == std::string::npos ? 0 : slash + 1));
							const std::string index = std::string(entry["shader"].GetString()) + "|"
								+ entry["permutation"].GetString();
							keys[index] = hash;
						}
					}
				}
			}
			std::string path;
			if (input.sourcePath.empty())
				path = input.name;
			else
			{
				path = FileUtil::NormalizePath(input.sourcePath);
				const std::string canonical = FileUtil::ToCanonicalAssetKey(path);
				if (!canonical.empty()) path = canonical;
				const size_t resource = path.rfind("/Resource/");
				if (resource != std::string::npos) path = path.substr(resource + 1);
			}
			std::string index = path + "|";
			for (size_t i = 0; i < input.defines.size(); ++i)
				index += (i == 0 ? "" : ",") + input.defines[i].first;
			if (!input.computeSource.empty()) index += (input.defines.empty() ? "" : ",") + std::string("stage=compute");
			auto it = keys.find(index);
			if (it != keys.end()) return it->second;
			EM_ASM({ window.Fury.fatal('Shader', UTF8ToString($0)); }, index.c_str());
			emscripten_cancel_main_loop();
			FURYE << "No packaged WebGPU shader for " << index;
			return {};
		}
#endif

	std::string MakeShaderDdcSettings(const ShaderCompileInput &input, ShaderTarget target,
		unsigned int masterVersion, const std::string &dxcRevision)
	{
		std::string settings = std::string("backend=") + ShaderTargetName(target)
			+ "|compiler=" + kCompilerVersion
			+ "|master=" + std::to_string(masterVersion);
		if (target == ShaderTarget::WebGPU)
			settings += "|tint=" + std::string(WgslCompilerRevision())
				+ "|wgslSchema=" + std::to_string(WgslBindingSchemaVersion);
		else if (target == ShaderTarget::D3D12)
		{
			settings += "|dxc=" + (dxcRevision.empty() ? std::string(kD3D12DxcRevisionPin) : dxcRevision)
				+ "|sm=" + std::to_string(input.d3d12ShaderModel)
				+ "|reflSchema=" + std::to_string(kD3D12ReflectionSchemaVersion)
				+ "|bindingSchema=" + std::to_string(kD3D12BindingSchemaVersion);
		}
		auto sortedDefines = input.defines;
		std::sort(sortedDefines.begin(), sortedDefines.end());
		for (const auto &define : sortedDefines)
			settings += "|define=" + define.first + "=" + define.second;
		for (const auto &path : input.searchPaths)
			settings += "|include=" + path;
		if (!input.computeSource.empty())
			settings += "|stage=compute";
		return settings;
	}

	std::string MakeShaderDdcKey(const ShaderCompileInput &input, ShaderTarget target)
	{
#if PLATFORM_EMSCRIPTEN
		const std::string packaged = PackagedShaderKey(input);
		if (!packaged.empty()) return packaged;
#endif
		const std::string settings = MakeShaderDdcSettings(input, target);
		std::string source = input.vertexSource;
		source.push_back('\0');
		source += input.fragmentSource;
		if (!input.computeSource.empty())
			source = input.computeSource;
		if (std::getenv("FURY_SHADER_DDC_DEBUG") != nullptr)
			FURYD << "shader DDC " << settings << "|sourceSha=" << HashUtil::Sha1Hex(source);
		return DdcStore::MakeKey("SHADER_", settings, HashUtil::Sha1Hex(source));
	}

	std::vector<ShaderArtifact> MakeShaderArtifacts(const ShaderCompileInput &input,
		const ShaderModuleCompile &compiled, ShaderTarget target)
	{
		const std::string key = MakeShaderDdcKey(input, target);
		std::vector<ShaderArtifact> out;
		if (!input.computeSource.empty())
		{
			if (target == ShaderTarget::WebGPU)
				return {};
			if (target == ShaderTarget::D3D12)
			{
				out.push_back({ key, ".comp.dxil", compiled.compute.dxil });
				out.push_back({ key, ".refl", compiled.d3d12Reflection });
				return out;
			}
			if (target == ShaderTarget::OpenGL)
				out.push_back(TextArtifact(key, ".comp.glsl", input.computeSource));
			else if (target == ShaderTarget::Vulkan)
			{
				std::vector<unsigned char> computeSpv = compiled.compute.spirv;
				std::string setError;
				if (!RewriteShaderDescriptorSets(computeSpv, 0, "compute", setError))
					FURYW << input.name << ": " << setError;
				out.push_back({ key, ".comp.spv", computeSpv });
			}
			else
				out.push_back(TextArtifact(key, ".comp.metal", compiled.compute.msl));
			out.push_back({ key, ".refl", SerializeReflection(compiled) });
			return out;
		}
		if (target == ShaderTarget::D3D12)
		{
			out.push_back({ key, ".vert.dxil", compiled.vertex.dxil });
			out.push_back({ key, ".frag.dxil", compiled.fragment.dxil });
			if (!compiled.vertex.dxilOffscreen.empty())
				out.push_back({ key, ".vert.offscreen.dxil", compiled.vertex.dxilOffscreen });
			out.push_back({ key, ".refl", compiled.d3d12Reflection });
			return out;
		}
		if (target == ShaderTarget::OpenGL)
		{
			out.push_back(TextArtifact(key, ".vert.glsl", input.vertexSource));
			out.push_back(TextArtifact(key, ".frag.glsl", input.fragmentSource));
		}
		else if (target == ShaderTarget::WebGPU)
		{
			out.push_back(TextArtifact(key, ".vert.wgsl", compiled.vertex.wgsl));
			out.push_back(TextArtifact(key, ".frag.wgsl", compiled.fragment.wgsl));
			out.push_back({ key, ".refl", SerializeWgslReflection(compiled) });
			return out;
		}
		else if (target == ShaderTarget::Vulkan)
		{
			// Cooked SPIR-V carries the same stage-separated set contract
			// as the runtime path (vertex 0, fragment 1).
			std::vector<unsigned char> vertSpv = compiled.vertex.spirv;
			std::vector<unsigned char> fragSpv = compiled.fragment.spirv;
			std::string setError;
			if (!RewriteShaderDescriptorSets(vertSpv, 0, "vertex", setError)
				|| !RewriteShaderDescriptorSets(fragSpv, 1, "fragment", setError))
			{
				FURYW << input.name << ": " << setError;
			}
			out.push_back({ key, ".vert.spv", vertSpv });
			out.push_back({ key, ".frag.spv", fragSpv });
		}
		else
		{
			out.push_back(TextArtifact(key, ".vert.metal", compiled.vertex.msl));
			out.push_back(TextArtifact(key, ".frag.metal", compiled.fragment.msl));
		}
		out.push_back({ key, ".refl", SerializeReflection(compiled) });
		return out;
	}

	std::string ShaderArtifactPakKey(const ShaderArtifact &artifact, const DdcStore &ddc)
	{
		return "DDC/" + RelativePath(ddc, artifact.key, artifact.extension);
	}

	bool StoreShaderArtifacts(DdcStore &ddc, const std::vector<ShaderArtifact> &artifacts, std::string &error)
	{
		static std::atomic<unsigned int> s_NextTemp{ 0 };
		const auto tempDir = std::filesystem::temp_directory_path() / "fury_shader_ddc";
		std::error_code ec;
		std::filesystem::create_directories(tempDir, ec);
		if (ec)
		{
			error = "cannot create shader DDC staging directory: " + ec.message();
			return false;
		}
		for (const auto &artifact : artifacts)
		{
			const auto temp = tempDir / (artifact.key + artifact.extension + "."
				+ std::to_string(++s_NextTemp) + ".tmp");
			{
				std::ofstream stream(temp, std::ios::binary);
				stream.write(reinterpret_cast<const char *>(artifact.bytes.data()), artifact.bytes.size());
				if (!stream)
				{
					error = "cannot stage shader artifact " + temp.string();
					return false;
				}
			}
			const std::string stored = ddc.Store(artifact.key, temp.string(), artifact.extension);
			std::filesystem::remove(temp, ec);
			if (stored.empty())
			{
				error = "cannot store shader artifact " + artifact.key + artifact.extension;
				return false;
			}
		}
		return true;
	}

	bool LoadShaderArtifact(const DdcStore &ddc, const std::string &key, const std::string &extension,
		std::vector<unsigned char> &bytes)
	{
		ShaderArtifact artifact{ key, extension, {} };
		if (!ReadArtifact(ddc, artifact))
			return false;
		bytes = std::move(artifact.bytes);
		return true;
	}

	bool LoadOrStoreTextShaderResource(const std::string &key, const std::string &extension,
		const std::string &embedded, std::string &out, std::string &error)
	{
		DdcStore ddc(DdcStore::ResolveRoot());
		ShaderArtifact artifact{ key, extension, {} };
		if (ReadArtifact(ddc, artifact))
		{
			out.assign(artifact.bytes.begin(), artifact.bytes.end());
			return true;
		}
		artifact.bytes.assign(embedded.begin(), embedded.end());
		if (!StoreShaderArtifacts(ddc, { artifact }, error))
			return false;
		out = embedded;
		return true;
	}

	bool LoadShaderArtifacts(const DdcStore &ddc, const std::string &key, ShaderTarget target,
		std::vector<ShaderArtifact> &artifacts, bool compute)
	{
		artifacts.clear();
		for (const auto &ext : ArtifactExtensions(target, compute))
		{
			ShaderArtifact artifact{ key, ext, {} };
			if (!ReadArtifact(ddc, artifact))
			{
				if (target == ShaderTarget::D3D12 && ext == ".vert.offscreen.dxil")
					continue;
				artifacts.clear();
				return false;
			}
			artifacts.push_back(std::move(artifact));
		}
		return true;
	}

	bool RewriteShaderDescriptorSets(std::vector<unsigned char> &spirv, unsigned int set,
		const char *stage, std::string &error)
	{
		if (spirv.empty())
			return true;
		if (spirv.size() < 20 || spirv.size() % 4 != 0)
		{
			error = std::string(stage) + ": malformed SPIR-V";
			return false;
		}
		auto *words = reinterpret_cast<uint32_t *>(spirv.data());
		const size_t wordCount = spirv.size() / 4;
		if (words[0] != 0x07230203u)
		{
			error = std::string(stage) + ": malformed SPIR-V magic";
			return false;
		}
		std::vector<uint32_t> decorated;
		std::vector<uint32_t> resources;
		size_t wi = 5;   // header
		while (wi + 1 < wordCount)
		{
			const uint32_t wc = words[wi] >> 16;
			const uint32_t op = words[wi] & 0xFFFF;
			if (wc == 0 || wi + wc > wordCount)
				break;
			if (op == 71 && wc >= 4 && words[wi + 2] == 34)      // OpDecorate DescriptorSet
			{
				words[wi + 3] = set;
				decorated.push_back(words[wi + 1]);
			}
			else if (op == 59 && wc >= 4)                        // OpVariable
			{
				const uint32_t storage = words[wi + 3];
				if (storage == 0 || storage == 2 || storage == 12)   // UniformConstant / Uniform / StorageBuffer
					resources.push_back(words[wi + 2]);
			}
			wi += wc;
		}
		for (uint32_t id : resources)
		{
			if (std::find(decorated.begin(), decorated.end(), id) == decorated.end())
			{
				error = std::string(stage) + ": descriptor resource lacks a DescriptorSet decoration (id "
					+ std::to_string(id) + ")";
				return false;
			}
		}
		return true;
	}

	bool CompileOrLoadCrossCompiledShader(const ShaderCompileInput &input, ShaderTarget target,
		ShaderModuleCompile &out, bool *cacheHit, std::string &error)
	{
		DdcStore ddc(DdcStore::ResolveRoot());
		const bool compute = !input.computeSource.empty();
		if (target == ShaderTarget::WebGPU && compute)
		{
			error = input.name + ": compute shaders are not supported on WebGPU";
			return false;
		}
		const std::string key = MakeShaderDdcKey(input, target);
		std::vector<ShaderArtifact> artifacts;
		std::string setError;
		if (LoadShaderArtifacts(ddc, key, target, artifacts, compute))
		{
			if (compute)
			{
				if (target == ShaderTarget::Metal)
					out.compute.msl.assign(artifacts[0].bytes.begin(), artifacts[0].bytes.end());
				else
					out.compute.spirv = artifacts[0].bytes;
			}
			else if (target == ShaderTarget::Metal)
			{
				out.vertex.msl.assign(artifacts[0].bytes.begin(), artifacts[0].bytes.end());
				out.fragment.msl.assign(artifacts[1].bytes.begin(), artifacts[1].bytes.end());
			}
			else if (target == ShaderTarget::WebGPU)
			{
				out.vertex.wgsl.assign(artifacts[0].bytes.begin(), artifacts[0].bytes.end());
				out.fragment.wgsl.assign(artifacts[1].bytes.begin(), artifacts[1].bytes.end());
			}
			else
			{
				out.vertex.spirv = artifacts[0].bytes;
				out.fragment.spirv = artifacts[1].bytes;
			}
			bool descriptorSetsValid = true;
			if (target == ShaderTarget::Vulkan)
			{
				if (compute)
					descriptorSetsValid = RewriteShaderDescriptorSets(out.compute.spirv, 0, "compute", setError);
				else
					descriptorSetsValid = RewriteShaderDescriptorSets(out.vertex.spirv, 0, "vertex", setError)
						&& RewriteShaderDescriptorSets(out.fragment.spirv, 1, "fragment", setError);
			}
			if (DeserializeReflection(artifacts[compute ? 1 : 2].bytes, out, compute, target) && descriptorSetsValid)
			{
				out.ok = true;
				if (cacheHit) *cacheHit = true;
				return true;
			}
			FURYD << input.name << ": cooked shader artifact validation failed (key " << key << ")";
			out = ShaderModuleCompile{};
		}

		if (cacheHit) *cacheHit = false;
		if (target == ShaderTarget::WebGPU && !IsWgslCompilerAvailable())
		{
			error = input.name + ": missing cooked WGSL/reflection for WebGPU (key " + key + "); run furye-cli cook/package --rhi=webgpu";
			return false;
		}
		++g_ShaderCompilerInvocations;
		ShaderCompileInput compileInput = input;
		compileInput.emitMsl = target == ShaderTarget::Metal;
		compileInput.emitWgsl = target == ShaderTarget::WebGPU;
		if (!CompileGlslToMSL(compileInput, out))
		{
			error = out.error;
			return false;
		}
		if (target == ShaderTarget::WebGPU && (out.vertex.wgsl.empty() || out.fragment.wgsl.empty()))
		{
			error = input.name + ": WGSL compiler produced no output (missing host Tint)";
			return false;
		}
		if (target == ShaderTarget::Vulkan)
		{
			bool valid = compute
				? RewriteShaderDescriptorSets(out.compute.spirv, 0, "compute", setError)
				: RewriteShaderDescriptorSets(out.vertex.spirv, 0, "vertex", setError)
					&& RewriteShaderDescriptorSets(out.fragment.spirv, 1, "fragment", setError);
			if (!valid)
			{
				error = setError;
				return false;
			}
		}
		if (!StoreShaderArtifacts(ddc, MakeShaderArtifacts(input, out, target), error))
			return false;
		return true;
	}

	bool CompileOrLoadMetalShader(const ShaderCompileInput &input, ShaderModuleCompile &out,
		bool *cacheHit, std::string &error)
	{
		return CompileOrLoadCrossCompiledShader(input, ShaderTarget::Metal, out, cacheHit, error);
	}

	bool CompileOrLoadVulkanShader(const ShaderCompileInput &input, ShaderModuleCompile &out,
		bool *cacheHit, std::string &error)
	{
		return CompileOrLoadCrossCompiledShader(input, ShaderTarget::Vulkan, out, cacheHit, error);
	}

	bool CompileOrLoadWebGPUShader(const ShaderCompileInput &input, ShaderModuleCompile &out,
		bool *cacheHit, std::string &error)
	{
		return CompileOrLoadCrossCompiledShader(input, ShaderTarget::WebGPU, out, cacheHit, error);
	}

	namespace
	{
		bool HasDxbcContainer(const std::vector<unsigned char> &bytes)
		{
			return bytes.size() >= 32 && std::memcmp(bytes.data(), "DXBC", 4) == 0;
		}

		bool IsValidD3d12SidecarBytes(const std::vector<unsigned char> &bytes)
		{
			if (bytes.empty())
				return false;
			rapidjson::Document doc;
			doc.Parse(reinterpret_cast<const char *>(bytes.data()), bytes.size());
			return !doc.HasParseError() && doc.IsObject()
				&& doc.HasMember("format") && doc["format"].IsString()
				&& std::string(doc["format"].GetString(), doc["format"].GetStringLength()) == "fury.d3d12.sidecar"
				&& doc.HasMember("version") && doc["version"].IsUint()
				&& doc["version"].GetUint() == kD3D12ReflectionSchemaVersion
				&& doc.HasMember("bindingSchema") && doc["bindingSchema"].IsUint()
				&& doc["bindingSchema"].GetUint() > 0 && doc["bindingSchema"].GetUint() <= kD3D12BindingSchemaVersion
				&& doc.HasMember("stages") && doc["stages"].IsArray()
				&& !doc["stages"].Empty();
		}

		const ShaderArtifact *FindArtifactByExt(const std::vector<ShaderArtifact> &artifacts,
			const std::string &extension)
		{
			for (const auto &artifact : artifacts)
				if (artifact.extension == extension)
					return &artifact;
			return nullptr;
		}
	}

	bool CompileOrLoadD3d12Shader(const ShaderCompileInput &input, ShaderModuleCompile &out,
		bool *cacheHit, std::string &error, const D3d12ShaderCacheOptions &options)
	{
		DdcStore ddc(options.ddcRoot.empty() ? DdcStore::ResolveRoot() : options.ddcRoot);
		const bool compute = !input.computeSource.empty();
		const bool requireOffscreen = !compute && options.requireOffscreen;
		out = ShaderModuleCompile{};
		error.clear();
		if (cacheHit)
			*cacheHit = false;
		const std::string key = MakeShaderDdcKey(input, ShaderTarget::D3D12);

		std::vector<ShaderArtifact> artifacts;
		for (const auto &ext : ArtifactExtensions(ShaderTarget::D3D12, compute))
		{
			ShaderArtifact artifact{ key, ext, {} };
			if (ReadArtifact(ddc, artifact))
				artifacts.push_back(std::move(artifact));
		}
		std::vector<std::string> problems;
		const ShaderArtifact *refl = FindArtifactByExt(artifacts, ".refl");
		const ShaderArtifact *compDx = FindArtifactByExt(artifacts, ".comp.dxil");
		const ShaderArtifact *vertDx = FindArtifactByExt(artifacts, ".vert.dxil");
		const ShaderArtifact *fragDx = FindArtifactByExt(artifacts, ".frag.dxil");
		const ShaderArtifact *offDx = FindArtifactByExt(artifacts, ".vert.offscreen.dxil");
		if (!refl || !IsValidD3d12SidecarBytes(refl->bytes))
			problems.push_back(".refl");
		if (compute)
		{
			if (!compDx || !HasDxbcContainer(compDx->bytes))
				problems.push_back(".comp.dxil");
		}
		else
		{
			if (!vertDx || !HasDxbcContainer(vertDx->bytes))
				problems.push_back(".vert.dxil");
			if (!fragDx || !HasDxbcContainer(fragDx->bytes))
				problems.push_back(".frag.dxil");
			if (offDx && !HasDxbcContainer(offDx->bytes))
				problems.push_back(".vert.offscreen.dxil");
			if (requireOffscreen && !offDx)
				problems.push_back(".vert.offscreen.dxil");
		}

		if (problems.empty())
		{
			if (compute)
				out.compute.dxil = compDx->bytes;
			else
			{
				out.vertex.dxil = vertDx->bytes;
				out.fragment.dxil = fragDx->bytes;
				if (offDx)
					out.vertex.dxilOffscreen = offDx->bytes;
			}
			out.d3d12Reflection = refl->bytes;
			out.ok = true;
			if (cacheHit)
				*cacheHit = true;
			return true;
		}

#if PLATFORM_WINDOWS && defined(FURY_WITH_DXC) && FURY_WITH_DXC && defined(FURY_WITH_SLANG) && FURY_WITH_SLANG
		const bool hostCompilerBuilt = true;
#else
		const bool hostCompilerBuilt = false;
#endif
		const bool packaged = options.packagedMode >= 0
			? options.packagedMode != 0
			: (AssetBackend::HasMountedPak() || !hostCompilerBuilt);
		if (packaged || !hostCompilerBuilt)
		{
			std::string missing;
			for (const auto &item : problems)
				missing += (missing.empty() ? "" : ", ") + item;
			error = input.name + ": missing or invalid cooked D3D12 " + (compute ? "compute" : "graphics")
				+ " DXIL/reflection artifact(s) [" + missing + "] (key " + key + "); run furye-cli cook/package --rhi=d3d12"
				" to cook signed DXIL and package the artifacts into the pak";
			FURYE << error;
			return false;
		}

		++g_ShaderCompilerInvocations;
		ShaderCompileInput compileInput = input;
		compileInput.emitMsl = false;
		compileInput.emitWgsl = false;
		compileInput.emitD3d12 = true;
		ShaderModuleCompile compiled;
		const bool compiledOk = options.compileFn
			? options.compileFn(compileInput, compiled)
			: CompileGlslToMSL(compileInput, compiled);
		if (!compiledOk || !compiled.ok)
		{
			error = compiled.error.empty() ? input.name + ": D3D12 shader compilation failed" : compiled.error;
			return false;
		}
		if (!compute)
		{
			D3D12ShaderSidecar sidecar;
			if (!DeserializeD3D12Sidecar(compiled.d3d12Reflection, sidecar, error))
			{
				error = input.name + ": cannot attach source vertex aliases: " + error;
				return false;
			}
			for (const auto &stageInput : compiled.vertex.stageInputs)
			{
				if (stageInput.location < 0) continue;
				const uint32_t location = static_cast<uint32_t>(stageInput.location);
				const bool active = std::any_of(sidecar.vertexSemantics.begin(), sidecar.vertexSemantics.end(),
					[location](const D3D12SidecarSemantic &semantic)
					{ return semantic.systemValueType == 0 && semantic.index == location; });
				if (active) sidecar.vertexInputAliases.emplace_back(stageInput.name, location);
			}
			compiled.d3d12Reflection = SerializeD3D12Sidecar(sidecar);
		}
		const bool offOk = compute || !options.requireOffscreen || HasDxbcContainer(compiled.vertex.dxilOffscreen);
		if (!HasDxbcContainer(compute ? compiled.compute.dxil : compiled.vertex.dxil)
			|| (!compute && !HasDxbcContainer(compiled.fragment.dxil))
			|| !offOk || !IsValidD3d12SidecarBytes(compiled.d3d12Reflection))
		{
			error = input.name + ": D3D12 compiler produced incomplete DXIL or invalid sidecar reflection";
			return false;
		}
		if (!StoreShaderArtifacts(ddc, MakeShaderArtifacts(input, compiled, ShaderTarget::D3D12), error))
			return false;
		compiled.ok = true;
		out = std::move(compiled);
		return true;
	}
}
