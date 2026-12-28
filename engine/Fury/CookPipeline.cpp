#include "CookPipeline.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "stb_image_write.h"

#if PLATFORM_WINDOWS
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "Fury/AnimationClip.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/Archive.h"
#include "Fury/DdcStore.h"
#include "Fury/EntityManager.h"
#include "Fury/EnumUtil.h"
#include "Fury/FileUtil.h"
#include "Fury/HashUtil.h"
#include "Fury/Heightmap.h"
#include "Fury/Ktx2Loader.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/ClusterLodPayloadStore.h"
#include "Fury/ClusterShaderSources.h"
#include "Fury/InlineShaderSources.h"
#include "Fury/ClusterVisibilityShaderSources.h"
#include "Fury/RHI/Metal/MetalIndirectEncoder.h"
#include "Fury/RHI/D3D12/D3D12IndirectConversion.h"
#if defined(FURY_WITH_DXC) && FURY_WITH_DXC
#include "Fury/RHI/D3D12/D3D12Dxc.h"
#include "Fury/RHI/D3D12/D3D12ShaderReflection.h"
#endif
#include "Fury/Mesh.h"
#include "Fury/MeshStreamImport.h"
#include "Fury/MeshStreamPayloadStore.h"
#include "Fury/OceanWaves.h"
#include "Fury/ParticleSystem.h"
#include "Fury/ProbeVolumeAsset.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/ShaderCache.h"
#include "Fury/SkyAtmosphere.h"
#include "Fury/RenderSettings.h"
#include "Fury/Terrain.h"
#include "Fury/Texture.h"
#include "Fury/TexturePayload.h"

namespace fury
{
	int g_CookKtxInvocations = 0;

	namespace
	{
		enum class Usage { Color, ColorAlpha, Normal, Hdr };

		struct TextureEntry
		{
			std::string key;
			std::string ddcRel;
			std::string format;
			unsigned int width = 0, height = 0, mips = 0;
			unsigned int baseMip = 0;
			std::vector<uint64_t> prefixBytes;
			bool srgb = false;
		};

		struct PassthroughEntry
		{
			std::string key;
			std::string source;
			std::string reason;
			std::string note;
			std::string contentHash;
			std::uint32_t schema = 0;
			std::uint32_t baker = 0;
			bool stale = false;
		};

		struct ClusterManifestEntry
		{
			std::string key;
			std::string ddcRel;
			std::uint64_t sourceHash = 0;
			std::uint32_t schema = 0;
			std::uint32_t vertexCount = 0;
			std::uint32_t clusterCount = 0;
			std::uint32_t groupCount = 0;
		};

		struct StreamMeshManifestEntry
		{
			std::string key;
			std::string ddcRel;
			uint32_t schema = 0;
			uint32_t lodCount = 0;
		};

		struct ShaderManifestEntry
		{
			std::string key;
			std::string ddcRel;
			std::string shader;
			std::string permutation;
			std::string backend;
			std::string role;
			std::string profile;
			std::string artifactRole;
		};

		struct ShaderWork
		{
			ShaderCompileInput input;
			std::string shader;
			std::string resolvedPath;
			std::string permutation;
			std::vector<std::string> defines;
		};

		const char *WebGPUExclusionReason(const ShaderWork &item)
		{
			if (!item.input.computeSource.empty()) return "compute/SSBO";
			if (item.shader == "Resource/Shader/VisibilityHardware.glsl"
				|| item.shader == "Resource/Shader/Lambert/ClusteredLight.glsl"
				|| item.shader == "Resource/Shader/ClusterGridDebug.glsl"
				|| item.shader == "Resource/Shader/ClusterLightCountDebug.glsl")
				return "GPU cluster/visibility";
			for (const auto &define : item.defines)
			{
				if (define == "INSTANCE_SSBO" || define == "CLUSTER_BASE_INSTANCE"
					|| define.compare(0, 11, "VISIBILITY_") == 0)
					return "indirect/GPU cluster/visibility";
			}
			return nullptr;
		}

		bool CookShaderSupportsTarget(const ShaderWork &item, ShaderTarget target)
		{
			if (target == ShaderTarget::WebGPU)
				return WebGPUExclusionReason(item) == nullptr;
			if (target == ShaderTarget::D3D12)
			{
				if (item.shader == "Resource/Shader/VisibilityHardware.glsl"
					|| item.shader == "Resource/Shader/VisibilitySoftware.glsl")
					return false;
				return std::none_of(item.defines.begin(), item.defines.end(), [](const std::string &define) {
					return define == "SHADOW_ATLAS" || define.compare(0, 11, "VISIBILITY_") == 0;
				});
			}
			if (target != ShaderTarget::Metal)
				return true;
			if (item.shader == "Resource/Shader/VisibilityHardware.glsl")
				return false;
			return item.shader != "Resource/Shader/VisibilitySoftware.glsl"
				|| std::find(item.defines.begin(), item.defines.end(), "VISIBILITY_PACKED64") == item.defines.end();
		}

		void AddShaderExclusion(CookResult &result, const ShaderWork &item, ShaderTarget target)
		{
			if (target != ShaderTarget::WebGPU || CookShaderSupportsTarget(item, target)) return;
			const std::string entry = item.shader + " [" + item.permutation + "] webgpu: "
				+ WebGPUExclusionReason(item);
			if (std::find(result.shaderExclusions.begin(), result.shaderExclusions.end(), entry) == result.shaderExclusions.end())
				result.shaderExclusions.push_back(entry);
		}

		uint32_t D3d12ShaderModelFor(const ShaderWork &item)
		{
			(void)item;
			return 60;
		}

		std::string D3d12ProfileFor(const std::string &stage, uint32_t model)
		{
			const char *prefix = stage == "vertex" ? "vs_6_" : stage == "fragment" ? "ps_6_" : "cs_6_";
			return std::string(prefix) + (model == 66 ? "6" : "0");
		}

		// Offscreen orientation is an orthogonal artifact category.
		std::string D3d12RoleFor(const ShaderWork &item)
		{
			(void)item;
			return "core";
		}

		std::string D3d12PermutationLabel(const ShaderWork &item)
		{
			return item.permutation.empty() ? "<default>" : item.permutation;
		}

		std::string D3d12ProfileList(const std::string &stage, uint32_t model)
		{
			if (stage == "vertex") return D3d12ProfileFor("vertex", model);
			if (stage == "fragment") return D3d12ProfileFor("fragment", model);
			if (stage == "compute") return D3d12ProfileFor("compute", model);
			return D3d12ProfileFor("vertex", model) + "," + D3d12ProfileFor("fragment", model);
		}

		std::string D3d12StageFromError(const ShaderCompileInput &in, const std::string &error)
		{
			if (!in.computeSource.empty()) return "compute";
			for (const char *stage : { "vertex", "fragment", "compute" })
			{
				const std::string token = std::string("stage=") + stage;
				const size_t pos = error.find(token);
				if (pos != std::string::npos)
				{
					const size_t end = pos + token.size();
					if (end >= error.size() || error[end] == ' ' || error[end] == '\n')
						return stage;
				}
			}
			if (error.find("FRAGMENT_SHADER") != std::string::npos) return "fragment";
			if (error.find("VERTEX_SHADER") != std::string::npos) return "vertex";
			return "vertex,fragment";
		}

		std::string D3d12ProfileFromError(const std::string &error, const std::string &stage, uint32_t model)
		{
			const size_t pos = error.find("profile=");
			if (pos != std::string::npos)
			{
				const size_t start = pos + 8;
				size_t end = start;
				while (end < error.size() && error[end] != ' ' && error[end] != '\n' && error[end] != ':')
					++end;
				if (end > start) return error.substr(start, end - start);
			}
			return D3d12ProfileList(stage, model);
		}

		std::string D3d12CompileOperation(const std::string &error)
		{
			if (error.find("Slang compile failed") != std::string::npos) return "SlangFrontEnd";
			if (error.find("SPIRV-Cross HLSL failed") != std::string::npos) return "SpirvCrossHLSL";
			if (error.find("DXC compile failed") != std::string::npos) return "DXCCompile";
			if (error.find("DXIL validation/signing failed") != std::string::npos) return "DXILValidationSigning";
			if (error.find("root-constant") != std::string::npos || error.find("sidecar") != std::string::npos)
				return "D3D12SidecarValidation";
			return "IShaderCompilerCompile";
		}

		std::string FormatD3d12Failure(const ShaderWork &item, const std::string &stage,
			const std::string &profile, const std::string &operation, const std::string &detail)
		{
			return "shader=" + item.shader + " stage=" + stage
				+ " permutation=[" + D3d12PermutationLabel(item) + "] profile=" + profile
				+ " operation=" + operation + ": " + detail;
		}

		struct D3d12RoleCounts
		{
			int permutations = 0;
			int core = 0;
			int featureProfile = 0;
			int fallback = 0;
			int offscreenSm60 = 0;
			int offscreenSm66 = 0;
			int corePrimaryDxil = 0;
			int featureProfilePrimaryDxil = 0;
			int fallbackPrimaryDxil = 0;

			int offscreenTotal() const { return offscreenSm60 + offscreenSm66; }
			int totalDxil() const { return corePrimaryDxil + featureProfilePrimaryDxil + fallbackPrimaryDxil + offscreenTotal(); }
		};

		const char *D3d12ArtifactRole(const std::string &extension)
		{
			if (extension == ".refl") return "reflection";
			if (extension == ".vert.offscreen.dxil") return "orientation-offscreen";
			return "primary";
		}

		bool D3d12ArtifactSetComplete(const std::vector<ShaderArtifact> &artifacts, bool compute)
		{
			const std::set<std::string> expected = compute
				? std::set<std::string>{ ".comp.dxil", ".refl" }
				: std::set<std::string>{ ".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl" };
			std::set<std::string> actual;
			for (const auto &artifact : artifacts)
			{
				if (artifact.bytes.empty()) return false;
				actual.insert(artifact.extension);
			}
			return artifacts.size() == expected.size() && actual == expected;
		}

		void AccumulateD3d12RoleCounts(D3d12RoleCounts &counts, const ShaderWork &item, uint32_t model)
		{
			const bool compute = !item.input.computeSource.empty();
			const std::string role = D3d12RoleFor(item);
			++counts.permutations;
			if (role == "fallback")
			{
				++counts.fallback;
				counts.fallbackPrimaryDxil += compute ? 1 : 2;
			}
			else if (role == "feature-profile")
			{
				++counts.featureProfile;
				counts.featureProfilePrimaryDxil += compute ? 1 : 2;
			}
			else
			{
				++counts.core;
				counts.corePrimaryDxil += compute ? 1 : 2;
			}
			if (!compute)
			{
				if (model == 66) ++counts.offscreenSm66;
				else ++counts.offscreenSm60;
			}
		}

#if defined(FURY_WITH_DXC) && FURY_WITH_DXC
		bool ValidateD3d12CompiledProducts(const ShaderWork &item, uint32_t model,
			const ShaderModuleCompile &compiled, std::string &stage, std::string &profile,
			std::string &operation, std::string &error)
		{
			const std::string perm = D3d12PermutationLabel(item);
			auto checkDxil = [&](const std::string &label, const std::vector<unsigned char> &dxil,
				const std::string &stageName) -> bool {
				const std::string prof = D3d12ProfileFor(stageName, model);
				if (!ValidateD3d12Dxil(dxil, item.shader, label, perm, prof, error))
				{
					stage = label;
					profile = prof;
					operation = "ValidateD3d12Dxil";
					return false;
				}
				return true;
			};

			if (!item.input.computeSource.empty())
			{
				if (!checkDxil("compute", compiled.compute.dxil, "compute")) return false;
			}
			else
			{
				if (!checkDxil("vertex", compiled.vertex.dxil, "vertex")) return false;
				if (!checkDxil("vertex_offscreen", compiled.vertex.dxilOffscreen, "vertex")) return false;
				if (!checkDxil("fragment", compiled.fragment.dxil, "fragment")) return false;
			}

			D3D12ShaderSidecar sidecar;
			if (!DeserializeD3D12Sidecar(compiled.d3d12Reflection, sidecar, error))
			{
				stage = item.input.computeSource.empty() ? "vertex,fragment" : "compute";
				profile = D3d12ProfileList(stage, model);
				operation = "FinalSidecarValidation";
				return false;
			}
			stage = item.input.computeSource.empty() ? "vertex,fragment" : "compute";
			profile = D3d12ProfileList(stage, model);
			operation = "MakeShaderArtifacts";
			const auto artifacts = MakeShaderArtifacts(item.input, compiled, ShaderTarget::D3D12);
			std::set<std::string> expectedExts = item.input.computeSource.empty()
				? std::set<std::string>{ ".vert.dxil", ".frag.dxil", ".vert.offscreen.dxil", ".refl" }
				: std::set<std::string>{ ".comp.dxil", ".refl" };
			std::set<std::string> actualExts;
			for (const auto &artifact : artifacts)
			{
				actualExts.insert(artifact.extension);
				if (artifact.bytes.empty())
				{
					error = "empty D3D12 artifact " + artifact.extension;
					return false;
				}
			}
			if (actualExts != expectedExts || artifacts.size() != expectedExts.size())
			{
				error = "D3D12 artifact extension set does not match expected DXIL/offscreen/refl products";
				return false;
			}
			operation = "FinalSidecarValidation";
			if (sidecar.shaderName != item.input.name)
			{
				error = "sidecar shaderName '" + sidecar.shaderName + "' does not match '" + item.input.name + "'";
				return false;
			}
			const size_t expectedStages = item.input.computeSource.empty() ? 2 : 1;
			if (sidecar.stages.size() != expectedStages)
			{
				error = "sidecar stage count " + std::to_string(sidecar.stages.size())
					+ " does not match expected " + std::to_string(expectedStages);
				return false;
			}
			for (const auto &s : sidecar.stages)
			{
				const std::string stageName = s.stage == D3D12_SIDECAR_STAGE_VERTEX ? "vertex"
					: s.stage == D3D12_SIDECAR_STAGE_FRAGMENT ? "fragment" : "compute";
				const std::string expectedProfile = D3d12ProfileFor(stageName, model);
				if (s.profile != expectedProfile)
				{
					stage = stageName;
					profile = expectedProfile;
					error = "sidecar stage profile '" + s.profile + "' does not match expected '" + expectedProfile + "'";
					return false;
				}
			}
			return true;
		}
#endif

		std::string ToLower(const std::string& s)
		{
			std::string out = s;
			std::transform(out.begin(), out.end(), out.begin(),
				[](unsigned char c) { return (char)std::tolower(c); });
			return out;
		}

		std::string ShellQuote(const std::string& s)
		{
#if PLATFORM_WINDOWS
			return "\"" + s + "\"";
#else
			std::string out = "'";
			for (char c : s)
			{
				if (c == '\'')
					out += "'\\''";
				else
					out += c;
			}
			out += "'";
			return out;
#endif
		}

		// Runs a shell command with output landing in logPath. Returns the
		// process exit code, -1 when the shell could not run at all.
		int RunShell(const std::string& cmd, const std::string& logPath)
		{
#if PLATFORM_WINDOWS
			const std::string full = "\"" + cmd + " > " + ShellQuote(logPath) + " 2>&1\"";
#else
			const std::string full = cmd + " > " + ShellQuote(logPath) + " 2>&1";
#endif
			const int rc = std::system(full.c_str());
#if PLATFORM_WINDOWS
			return rc;
#else
			if (rc == -1)
				return -1;
			if (WIFEXITED(rc))
				return WEXITSTATUS(rc);
			return 128;
#endif
		}

		// Last maxBytes of a log file, trailing whitespace trimmed -- the
		// error tail quoted back to the user on a ktx failure.
		std::string LogTail(const std::string& path, std::streamoff maxBytes = 4096)
		{
			std::ifstream in(path, std::ios::binary | std::ios::ate);
			if (!in)
				return "";
			const std::streamoff size = in.tellg();
			const std::streamoff start = size > maxBytes ? size - maxBytes : 0;
			in.seekg(start);
			std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			while (!data.empty() && std::isspace((unsigned char)data.back()))
				data.pop_back();
			return data;
		}

		std::filesystem::path MakeTempDir()
		{
#if PLATFORM_WINDOWS
			const long pid = _getpid();
#else
			const long pid = (long)getpid();
#endif
			static int counter = 0;
			const auto dir = std::filesystem::temp_directory_path() /
				(std::to_string(pid) + "-" + std::to_string(++counter));
			std::error_code ec;
			std::filesystem::create_directories(dir, ec);
			return dir;
		}

		void RemoveTree(const std::filesystem::path& dir)
		{
			std::error_code ec;
			std::filesystem::remove_all(dir, ec);
		}

		// <exe dir>/ktx, honoring FURY_KTX_CLI first. Returns "" when absent.
		std::string ResolveKtxPath(const CookOptions& opts)
		{
			if (!opts.ktxPath.empty())
				return opts.ktxPath;

			if (const char* env = std::getenv("FURY_KTX_CLI"))
			{
				if (env[0] != '\0')
					return env;
			}

			const std::string exe = FileUtil::GetExecutablePath();
			const char *toolName = PLATFORM_WINDOWS ? "ktx.exe" : "ktx";
			if (exe.empty())
				return toolName;
			return (std::filesystem::path(exe).parent_path() / toolName).string();
		}

		std::string QueryKtxVersion(const std::string& ktx)
		{
			const auto tmp = MakeTempDir();
			const auto log = tmp / "version.txt";
			const std::string cmd = ShellQuote(ktx) + " --version";
			if (RunShell(cmd, log.string()) != 0)
			{
				RemoveTree(tmp);
				return "unknown";
			}
			std::ifstream in(log);
			std::string line((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			RemoveTree(tmp);

			// "ktx version: v4.4.2" -> take the token after the 'v' that
			// starts the numeric version (not the 'v' in "version").
			size_t start = std::string::npos;
			for (size_t i = 0; i + 1 < line.size(); ++i)
			{
				if (line[i] == 'v' && std::isdigit((unsigned char)line[i + 1]))
				{
					start = i + 1;
					break;
				}
			}
			if (start == std::string::npos)
				return "unknown";
			std::string ver = line.substr(start);
			while (!ver.empty() && (std::isspace((unsigned char)ver.back()) || ver.back() == '\r' || ver.back() == '\n'))
				ver.pop_back();
			// Keep the dotted numeric prefix only.
			size_t end = 0;
			while (end < ver.size() && (std::isdigit((unsigned char)ver[end]) || ver[end] == '.'))
				++end;
			return end > 0 ? ver.substr(0, end) : "unknown";
		}

		std::string StemOf(const std::string& scenePath)
		{
			const std::filesystem::path p(scenePath);
			return (p.parent_path() / p.stem()).string();
		}

		bool IsHdrSource(const std::string& resolvedPath)
		{
			const std::string ext = ToLower(std::filesystem::path(resolvedPath).extension().string());
			return ext == ".hdr" || ext == ".exr";
		}

		// Decodes the source once to learn its channel count; 2 or 4
		// channels carry alpha. A failed decode warns and reports opaque.
		bool DetectAlpha(const std::string& resolvedPath)
		{
			std::vector<unsigned char> pixels;
			int width = 0, height = 0, channels = 0;
			if (!FileUtil::LoadImage(resolvedPath, pixels, width, height, channels))
			{
				FURYW << "Cook: cannot decode " << resolvedPath << " for alpha detection, assuming opaque";
				return false;
			}
			return channels == 2 || channels == 4;
		}

		// slot name containing "normal" (case-insensitive) marks a normal map.
		std::unordered_map<std::string, bool> InferNormalUsage(const std::shared_ptr<EntityManager>& em)
		{
			std::unordered_map<std::string, bool> normalByPath;
			em->ForEach<Material>([&](const std::shared_ptr<Material>& material)
			{
				for (const auto& slot : material->GetTextures())
				{
					const std::shared_ptr<Texture>& texture = slot.second;
					if (!texture || texture->GetPath().empty())
						continue;
					const bool isNormal = ToLower(slot.first).find("normal") != std::string::npos;
					const auto it = normalByPath.find(texture->GetPath());
					if (it == normalByPath.end())
					{
						normalByPath.emplace(texture->GetPath(), isNormal);
					}
					else if (it->second != isNormal)
					{
						FURYW << "Cook: materials disagree on normal-map usage of " << texture->GetPath()
							<< ", keeping the first binding";
					}
				}
				return true;
			});
			return normalByPath;
		}

		// Canonical path -> usage override from <scene>.cook.json.
		std::unordered_map<std::string, Usage> LoadOverrides(const std::string& path)
		{
			std::unordered_map<std::string, Usage> overrides;
			if (path.empty() || !FileUtil::FileExist(path))
				return overrides;

			std::string json;
			if (!FileUtil::LoadString(path, json))
			{
				FURYW << "Cook: cannot read overrides file " << path << ", ignoring";
				return overrides;
			}

			rapidjson::Document dom;
			if (dom.Parse(json.c_str()).HasParseError() || !dom.IsObject())
			{
				FURYW << "Cook: overrides file " << path << " is not a JSON object, ignoring";
				return overrides;
			}

			auto parseUsage = [](const std::string& s, Usage& out) -> bool
			{
				if (s == "color") out = Usage::Color;
				else if (s == "color_alpha") out = Usage::ColorAlpha;
				else if (s == "normal") out = Usage::Normal;
				else if (s == "hdr") out = Usage::Hdr;
				else return false;
				return true;
			};

			for (auto it = dom.MemberBegin(); it != dom.MemberEnd(); ++it)
			{
				if (!it->value.IsObject() || !it->value.HasMember("usage") || !it->value["usage"].IsString())
				{
					FURYW << "Cook: override entry for " << it->name.GetString() << " lacks a usage string, skipping";
					continue;
				}
				Usage usage;
				if (!parseUsage(it->value["usage"].GetString(), usage))
				{
					FURYW << "Cook: override entry for " << it->name.GetString()
						<< " has unknown usage '" << it->value["usage"].GetString() << "', skipping";
					continue;
				}
				overrides.emplace(it->name.GetString(), usage);
			}
			return overrides;
		}

		// Transcode target for a usage, "" -> passthrough (reason/note set).
		std::string FormatForUsage(Usage usage, bool alpha, const std::string& target,
			std::string& reason, std::string& note)
		{
			reason.clear();
			note.clear();
			if (usage == Usage::Hdr)
			{
				if (target == "web") return "rgba16f";
				reason = target == "legacy" ? "hdr-legacy" : "hdr-modern";
				note = target == "legacy"
					? "hdr source kept uncompressed on legacy target"
					: "ktx 4.4.2 has no uastc-hdr/bc6hu support, hdr source kept uncompressed";
				return "";
			}
			if (target == "web") return "rgba8";
			if (usage == Usage::Normal)
				return "bc5";
			if (target == "modern")
				return "bc7";
			return alpha ? "bc3" : "bc1";
		}

		// ktx create ingests png/jpg/exr/hdr/ktx only; anything else (tga,
		// bmp, ...) is decoded via stb and re-encoded to png into tmp.
		bool KtxIngestible(const std::string& path)
		{
			const std::string ext = ToLower(path.size() >= 4 ? path.substr(path.find_last_of('.')) : "");
			return ext == ".png" || ext == ".jpg" || ext == ".jpeg"
				|| ext == ".exr" || ext == ".hdr" || ext == ".ktx" || ext == ".ktx2";
		}

		bool ConvertForKtx(const std::string& src, const std::filesystem::path& tmp,
			std::string& outPath, std::string& errOut)
		{
			if (KtxIngestible(src))
			{
				outPath = src;
				return true;
			}
			std::vector<unsigned char> pixels;
			int w = 0, h = 0, channels = 0;
			if (!FileUtil::LoadImage(src, pixels, w, h, channels))
			{
				errOut = "cannot decode source image " + src + " for ktx conversion";
				return false;
			}
			outPath = (tmp / "source.png").string();
			if (stbi_write_png(outPath.c_str(), w, h, channels, pixels.data(), 0) == 0)
			{
				errOut = "cannot write converted png for " + src;
				return false;
			}
			return true;
		}

		// create -> encode uastc -> transcode <target>. On success resultPath
		// holds the cooked ktx2 inside tmp; on failure errOut carries the
		// failing command and the tail of its log.
		bool RunKtxPipeline(const std::string& ktx, const std::string& src, bool srgb, bool normalMode,
			const std::string& target, const std::filesystem::path& tmp, bool verbose,
			std::string& resultPath, std::string& errOut)
		{
			const auto step1 = (tmp / "step1.ktx2").string();
			const auto step2 = (tmp / "step2.ktx2").string();
			const auto result = (tmp / "out.ktx2").string();

			std::string ingestible;
			if (!ConvertForKtx(src, tmp, ingestible, errOut))
				return false;

			if (target == "rgba8" || target == "rgba16f")
			{
				const std::string vkFormat = target == "rgba16f"
					? "R16G16B16A16_SFLOAT"
					: (srgb ? "R8G8B8A8_SRGB" : "R8G8B8A8_UNORM");
				std::string cmd = ShellQuote(ktx) + " create --format " + vkFormat;
				if (!srgb || target == "rgba16f") cmd += " --assign-tf linear";
				cmd += " --generate-mipmap " + ShellQuote(ingestible) + " " + ShellQuote(result);
				if (verbose) std::cout << "[cook]   " << cmd << "\n";
				++g_CookKtxInvocations;
				if (RunShell(cmd, (tmp / "log1.txt").string()) != 0)
				{
					errOut = "ktx web create failed: " + cmd + "\n" + LogTail((tmp / "log1.txt").string());
					return false;
				}
				resultPath = result;
				return true;
			}

			std::string cmd = ShellQuote(ktx) + " create --format " + (srgb ? "R8G8B8A8_SRGB" : "R8G8B8A8_UNORM");
			if (!srgb)
				cmd += " --assign-tf linear";
			cmd += " --generate-mipmap " + ShellQuote(ingestible) + " " + ShellQuote(step1);
			if (verbose)
				std::cout << "[cook]   " << cmd << "\n";
			++g_CookKtxInvocations;
			if (RunShell(cmd, (tmp / "log1.txt").string()) != 0)
			{
				errOut = "ktx create failed: " + cmd + "\n" + LogTail((tmp / "log1.txt").string());
				return false;
			}

			cmd = ShellQuote(ktx) + " encode --codec uastc";
			if (normalMode)
				cmd += " --normal-mode";
			cmd += " " + ShellQuote(step1) + " " + ShellQuote(step2);
			if (verbose)
				std::cout << "[cook]   " << cmd << "\n";
			++g_CookKtxInvocations;
			if (RunShell(cmd, (tmp / "log2.txt").string()) != 0)
			{
				errOut = "ktx encode failed: " + cmd + "\n" + LogTail((tmp / "log2.txt").string());
				return false;
			}

			cmd = ShellQuote(ktx) + " transcode --target " + target + " " + ShellQuote(step2) + " " + ShellQuote(result);
			if (verbose)
				std::cout << "[cook]   " << cmd << "\n";
			++g_CookKtxInvocations;
			if (RunShell(cmd, (tmp / "log3.txt").string()) != 0)
			{
				errOut = "ktx transcode failed: " + cmd + "\n" + LogTail((tmp / "log3.txt").string());
				return false;
			}

			resultPath = result;
			return true;
		}

		// Harvests vkFormat/dims/mip count from the cooked ktx2.
		bool HarvestKtx2(const std::string& path, TextureEntry& entry, std::string& errOut)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
			{
				errOut = "cannot read cooked file " + path;
				return false;
			}
			std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			in.close();

			const Ktx2Image image = Ktx2Loader::Parse(bytes.data(), bytes.size());
			if (!image.m_Valid)
			{
				errOut = "cooked file " + path + " is not a valid ktx2: " + image.m_Error;
				return false;
			}

			const TextureFormat format = EnumUtil::TextureFormatFromVkFormat(image.m_VkFormat);
			if (format == TextureFormat::UNKNOW)
			{
				std::ostringstream oss;
				oss << "cooked file " << path << " has unsupported vkFormat " << image.m_VkFormat;
				errOut = oss.str();
				return false;
			}

			entry.format = ToLower(EnumUtil::TextureFormatToString(format));
			entry.width = image.m_Width;
			entry.height = image.m_Height;
			entry.mips = (unsigned int)image.m_Levels.size();
			Ktx2StreamInfo stream = InspectKtx2Stream(bytes.data(), bytes.size(), bytes.size(), 64);
			if (!stream.Valid())
			{
				errOut = "cooked file " + path + " is not streamable: " + stream.error;
				return false;
			}
			entry.baseMip = stream.baseLevel;
			entry.prefixBytes = stream.prefixResidentBytes;
			return true;
		}

		std::string ResolveCookAsset(const std::string &path)
		{
			std::error_code ec;
			if ((path.compare(0, 9, "Resource/") == 0 || path.compare(0, 7, "Engine/") == 0)
				&& std::filesystem::exists(path, ec))
				return path;
			const std::string resolved = Scene::ResolveAsset(path);
			if (std::filesystem::exists(resolved, ec))
				return resolved;
			if (path.compare(0, 9, "Resource/") == 0)
				return (std::filesystem::path(FileUtil::GetExecutablePath()).parent_path() / path).string();
			if (path.compare(0, 7, "Engine/") == 0)
				return (std::filesystem::path(FileUtil::GetExecutablePath()).parent_path()
					/ "Resource" / path.substr(7)).string();
			return resolved;
		}

		std::string CookAssetKey(const std::string &resolved)
		{
			std::string key = FileUtil::ToCanonicalAssetKey(resolved);
			if (!key.empty()) return key;
			const std::string root = FileUtil::NormalizePath(
				std::filesystem::path(FileUtil::GetExecutablePath()).parent_path().string()) + "/";
			const std::string normalized = FileUtil::NormalizePath(resolved);
			return normalized.compare(0, root.size(), root) == 0 ? normalized.substr(root.size()) : resolved;
		}

		bool ParseShaderTargets(const std::string &option, std::vector<ShaderTarget> &targets, std::string &error)
		{
			std::vector<std::string> names;
			if (option.empty())
			{
				names = { "opengl", "vulkan" };
#if PLATFORM_MACOS
				names.push_back("metal");
#endif
#if PLATFORM_WINDOWS && defined(FURY_WITH_DXC) && FURY_WITH_DXC
				names.push_back("d3d12");
#endif
			}
			else
			{
				std::stringstream stream(option);
				std::string name;
				while (std::getline(stream, name, ','))
					names.push_back(name);
			}
			for (const auto &name : names)
			{
				ShaderTarget target;
				if (!ParseShaderTarget(name, target))
				{
					error = "unknown --rhi backend '" + name + "' (expected opengl,vulkan,metal,webgpu,d3d12)";
					return false;
				}
				if (std::find(targets.begin(), targets.end(), target) == targets.end())
					targets.push_back(target);
			}
			if (targets.empty())
			{
				error = "--rhi requires at least one backend";
				return false;
			}
			return true;
		}

		bool CollectShaderWork(const std::shared_ptr<Scene> &scene, std::vector<ShaderWork> &work,
			std::vector<std::string> &pipelineSources, std::string &error)
		{
			std::vector<std::string> pipelines{ "Resource/Pipeline/DeferredLightingLambert.json" };
			const std::string scenePipeline = scene->GetRenderSettings()->GetPipelinePath();
			if (!scenePipeline.empty() && scenePipeline != pipelines.front())
				pipelines.push_back(scenePipeline);
			std::unordered_set<std::string> seen;
#if WITH_DBG_OVERLAY
			constexpr bool debugOverlay = true;
#else
			constexpr bool debugOverlay = false;
#endif
			auto addShader = [&](const std::string &path, const std::vector<std::string> &defines,
				const std::string &label, bool compute = false) -> bool {
				const std::string resolved = ResolveCookAsset(path);
				std::string signature = resolved;
				for (const auto &define : defines)
					signature += "|" + define;
				if (compute)
					signature += "|stage=compute";
				if (!seen.insert(signature).second)
					return true;
				std::string source;
				if (!LoadShaderSource(resolved, source, error))
				{
					error += " (" + label + ")";
					return false;
				}
				ShaderWork item;
				item.input = compute ? BuildComputeShaderCompileInput(label, source, defines, false, debugOverlay)
					: BuildShaderCompileInput(label, source, defines, false, debugOverlay);
				item.shader = path;
				item.resolvedPath = resolved;
				item.defines = defines;
				for (size_t i = 0; i < defines.size(); ++i)
					item.permutation += (i == 0 ? "" : ",") + defines[i];
				if (compute)
					item.permutation += (item.permutation.empty() ? "" : ",") + std::string("stage=compute");
				work.push_back(std::move(item));
				return true;
			};
			auto addSource = [&](const std::string &name, const std::string &source,
				const std::vector<std::string> &defines) -> bool {
				std::string signature = name + "|stage=compute";
				for (const auto &define : defines)
					signature += "|" + define;
				if (!seen.insert(signature).second)
					return true;
				ShaderWork item;
				item.input = BuildComputeShaderCompileInput(name, source, defines, false, debugOverlay);
				item.shader = name;
				item.defines = defines;
				item.permutation = "stage=compute";
				work.push_back(std::move(item));
				return true;
			};
			auto addInlineGraphics = [&](const std::string &name, const std::string &vsSource,
				const std::string &fsSource) -> bool {
				if (!seen.insert(name + "|inline-graphics").second)
					return true;
				ShaderWork item;
				item.input.name = name;
				item.input.vertexSource = BuildShaderStageSource(vsSource, "VERTEX_SHADER", {}, false, debugOverlay);
				item.input.fragmentSource = BuildShaderStageSource(fsSource, "FRAGMENT_SHADER", {}, false, debugOverlay);
				item.shader = name;
				work.push_back(std::move(item));
				return true;
			};
			auto loadJson = [](const std::string &path, rapidjson::Document &doc) -> bool {
				std::string text;
				if (!FileUtil::LoadString(path, text))
					return false;
				doc.Parse(text.c_str());
				return !doc.HasParseError() && doc.IsObject();
			};
			for (const auto &pipeline : pipelines)
			{
				const std::string resolved = ResolveCookAsset(pipeline);
				rapidjson::Document doc;
				if (!loadJson(resolved, doc))
				{
					error = "cannot read pipeline " + resolved;
					return false;
				}
				pipelineSources.push_back(resolved);
				if (!doc.HasMember("shaders") || !doc["shaders"].IsArray())
					continue;
				for (const auto &entry : doc["shaders"].GetArray())
				{
					if (!entry.IsObject() || !entry.HasMember("path") || !entry["path"].IsString())
						continue;
					std::vector<std::string> defines;
					if (entry.HasMember("defines") && entry["defines"].IsArray())
					{
						for (const auto &define : entry["defines"].GetArray())
							if (define.IsString()) defines.push_back(define.GetString());
					}
					const std::string label = entry.HasMember("name") && entry["name"].IsString()
						? entry["name"].GetString() : entry["path"].GetString();
					const bool compute = entry.HasMember("stage") && entry["stage"].IsString()
						&& std::string(entry["stage"].GetString()) == "compute";
					if (!addShader(entry["path"].GetString(), defines, label, compute))
						return false;
				}
			}

			const size_t pipelineWorkCount = work.size();
			for (size_t i = 0; i < pipelineWorkCount; ++i)
			{
				const ShaderWork item = work[i];
				if (item.shader.find("/GBuffer") == std::string::npos)
					continue;
				auto defines = item.defines;
				defines.push_back("CLUSTER_BASE_INSTANCE");
				if (!addShader(item.shader, defines, item.input.name + "_cluster"))
					return false;
			}

			const std::pair<const char *, std::vector<std::string>> dynamicShaders[] = {
				{ "Resource/Shader/Terrain/DrawTerrain.glsl", {} },
				{ "Resource/Shader/Lambert/Particle.glsl", {} },
				{ "Resource/Shader/Lambert/Particle.glsl", { "SHADOW" } },
				{ "Resource/Shader/Atmosphere/TransmittanceLut.glsl", {} },
				{ "Resource/Shader/Atmosphere/MultiScatterLut.glsl", {} },
				{ "Resource/Shader/Atmosphere/SkyViewLut.glsl", {} },
				{ "Resource/Shader/Atmosphere/AmbientSH.glsl", {} },
				{ "Resource/Shader/Atmosphere/CameraVolume.glsl", {} },
				{ "Resource/Shader/Atmosphere/VolumetricClouds.glsl", {} },
				{ "Resource/Shader/Atmosphere/CloudNoiseGen.glsl", {} },
				{ "Resource/Shader/GBufferPreview.glsl", {} },
				{ "Resource/Shader/Probe/SH9Golden.glsl", {} },
				{ "Resource/Shader/GameUI.glsl", {} },
				{ "Resource/Shader/ClusterGridDebug.glsl", {} },
				{ "Resource/Shader/ClusterLightCountDebug.glsl", {} }
			};
			for (const auto &item : dynamicShaders)
				if (!addShader(item.first, item.second, item.first))
					return false;
			if (!addShader("Resource/Shader/ClusterAssign.glsl", {}, "Resource/Shader/ClusterAssign.glsl", true))
				return false;
			if (!addSource("ClusterSelect", ClusterSelectShaderSource, {})
				|| !addSource("ClusterCull", ClusterCullShaderSource, {}))
				return false;
			// Compile the shared runtime-created debug/grid sources into WebGPU WGSL.
			if (!addInlineGraphics("DebugShader", DebugShaderVsSource,
				std::string(DebugShaderDepthFsSource) + DebugShaderFsSource)
				|| !addInlineGraphics("EditorGridShader", EditorGridVsSource, EditorGridFsSource))
				return false;
			const std::string postDir = ResolveCookAsset("Resource/PostProcess");
			std::error_code ec;
			for (const auto &entry : std::filesystem::directory_iterator(postDir, ec))
			{
				if (!entry.is_regular_file() || entry.path().extension() != ".json")
					continue;
				rapidjson::Document doc;
				if (!loadJson(entry.path().string(), doc) || !doc.HasMember("shader") || !doc["shader"].IsString())
					continue;
				const std::string shaderPath = doc["shader"].GetString();
				if (!addShader(shaderPath, {}, shaderPath)
					|| !addShader(shaderPath, { "LDR" }, shaderPath + "|ldr"))
					return false;
			}
			return true;
		}

		void CollectShaderSources(const std::vector<ShaderWork> &work,
			const std::vector<std::string> &pipelineSources, std::vector<PassthroughEntry> &passthrough)
		{
			std::unordered_set<std::string> seen;
			for (const auto &entry : passthrough)
				seen.insert(entry.key);
			auto add = [&](const std::filesystem::path &path, const char *reason) {
				const std::string resolved = FileUtil::NormalizePath(path.string());
				std::string key = CookAssetKey(resolved);
				if (seen.insert(key).second)
					passthrough.push_back({ key, resolved, reason, "" });
			};
			for (const auto &path : pipelineSources)
				add(path, "pipeline");
			for (const auto &item : work)
			{
				if (item.resolvedPath.empty())
					continue;
				std::string key = item.shader.compare(0, 9, "Resource/") == 0 ? item.shader
					: FileUtil::ToCanonicalAssetKey(Scene::ResolveAsset(item.shader));
				if (key.empty()) key = CookAssetKey(item.resolvedPath);
				if (seen.insert(key).second)
					passthrough.push_back({ key, item.resolvedPath, "shader-source", "" });
			}
			for (const char *dir : { "Resource/Shader", "Resource/Pipeline", "Resource/PostProcess" })
			{
				std::error_code ec;
				for (const auto &entry : std::filesystem::recursive_directory_iterator(ResolveCookAsset(dir), ec))
				{
					if (!entry.is_regular_file()) continue;
					const std::string ext = entry.path().extension().string();
					if (ext == ".glsl" || ext == ".json") add(entry.path(), "shader-source");
				}
			}
		}

		bool WriteManifest(const std::string& path, const std::string& scenePath, const std::string& target,
			const std::string& toolVersion, const std::vector<TextureEntry>& textures,
			const std::vector<ShaderManifestEntry>& shaders,
			const std::vector<PassthroughEntry>& passthrough,
			const std::vector<ClusterManifestEntry>& clusters,
			const std::vector<StreamMeshManifestEntry>& streamMeshes, const std::vector<std::string>& unresolved)
		{
			rapidjson::StringBuffer sb;
			rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(sb);
			writer.StartObject();

			writer.Key("scene");
			writer.String(scenePath.c_str());
			writer.Key("target");
			writer.String(target.c_str());
			writer.Key("tool");
			writer.String((std::string("ktx ") + toolVersion).c_str());

			writer.Key("textures");
			writer.StartArray();
			for (const TextureEntry& entry : textures)
			{
				writer.StartObject();
				writer.Key("key");
				writer.String(entry.key.c_str());
				writer.Key("ddc");
				writer.String(entry.ddcRel.c_str());
				writer.Key("format");
				writer.String(entry.format.c_str());
				writer.Key("width");
				writer.Uint(entry.width);
				writer.Key("height");
				writer.Uint(entry.height);
				writer.Key("mips");
				writer.Uint(entry.mips);
				writer.Key("streamable");
				writer.Bool(true);
				writer.Key("base_mip");
				writer.Uint(entry.baseMip);
				writer.Key("prefix_bytes");
				writer.StartArray();
				for (uint64_t bytes : entry.prefixBytes)
					writer.Uint64(bytes);
				writer.EndArray();
				writer.Key("srgb");
				writer.Bool(entry.srgb);
				writer.EndObject();
			}
			writer.EndArray();

			writer.Key("shaders");
			writer.StartArray();
			for (const ShaderManifestEntry& entry : shaders)
			{
				writer.StartObject();
				writer.Key("key");
				writer.String(entry.key.c_str());
				writer.Key("ddc");
				writer.String(entry.ddcRel.c_str());
				writer.Key("shader");
				writer.String(entry.shader.c_str());
				writer.Key("permutation");
				writer.String(entry.permutation.c_str());
				writer.Key("backend");
				writer.String(entry.backend.c_str());
				if (!entry.role.empty())
				{
					writer.Key("role");
					writer.String(entry.role.c_str());
					writer.Key("profile");
					writer.String(entry.profile.c_str());
					writer.Key("artifact_role");
					writer.String(entry.artifactRole.c_str());
				}
				writer.EndObject();
			}
			writer.EndArray();

			writer.Key("passthrough");
			writer.StartArray();
			for (const PassthroughEntry& entry : passthrough)
			{
				writer.StartObject();
				writer.Key("key");
				writer.String(entry.key.c_str());
				writer.Key("source");
				writer.String(entry.source.c_str());
				writer.Key("reason");
				writer.String(entry.reason.c_str());
				if (!entry.note.empty())
				{
					writer.Key("note");
					writer.String(entry.note.c_str());
				}
				if (!entry.contentHash.empty())
				{
					writer.Key("content_hash");
					writer.String(entry.contentHash.c_str());
					writer.Key("schema");
					writer.Uint(entry.schema);
					writer.Key("baker");
					writer.Uint(entry.baker);
					writer.Key("stale");
					writer.Bool(entry.stale);
				}
				writer.EndObject();
			}
			writer.EndArray();

			writer.Key("cluster_meshes");
			writer.StartArray();
			for (const ClusterManifestEntry &entry : clusters)
			{
				writer.StartObject();
				writer.Key("key");
				writer.String(entry.key.c_str());
				writer.Key("ddc");
				writer.String(entry.ddcRel.c_str());
				writer.Key("source_hash");
				writer.Uint64(entry.sourceHash);
				writer.Key("schema");
				writer.Uint(entry.schema);
				writer.Key("vertices");
				writer.Uint(entry.vertexCount);
				writer.Key("clusters");
				writer.Uint(entry.clusterCount);
				writer.Key("groups");
				writer.Uint(entry.groupCount);
				writer.EndObject();
			}
			writer.EndArray();

			writer.Key("stream_meshes");
			writer.StartArray();
			for (const StreamMeshManifestEntry &entry : streamMeshes)
			{
				writer.StartObject();
				writer.Key("key");
				writer.String(entry.key.c_str());
				writer.Key("ddc");
				writer.String(entry.ddcRel.c_str());
				writer.Key("schema");
				writer.Uint(entry.schema);
				writer.Key("lods");
				writer.Uint(entry.lodCount);
				writer.EndObject();
			}
			writer.EndArray();

			writer.Key("unresolved");
			writer.StartArray();
			for (const std::string& item : unresolved)
				writer.String(item.c_str());
			writer.EndArray();

			writer.EndObject();

			std::ofstream out(path);
			if (!out)
				return false;
			out.write(sb.GetString(), (std::streamsize)sb.GetSize());
			return (bool)out;
		}

		// fileBacked: missing resolved file counts as unresolved. Embedded
		// types (mesh/clip/particle content lives inside the scene file)
		// treat their path as provenance: resolve-or-skip, never unresolved.
		template<typename T>
		void CollectPassthrough(const std::shared_ptr<EntityManager>& em, const char* reason,
			bool fileBacked, std::vector<PassthroughEntry>& out, std::unordered_set<std::string>& unresolved)
		{
			em->ForEach<T>([&](const std::shared_ptr<T>& entity)
			{
				const std::string path = entity->GetPath();
				if (path.empty())
					return true;
				const std::string resolved = Scene::ResolveAsset(path);
				if (!FileUtil::FileExist(resolved))
				{
					if (fileBacked)
						unresolved.insert(path);
					return true;
				}
				std::string key = FileUtil::ToCanonicalAssetKey(resolved);
				if (key.empty())
					key = path;
				out.push_back({ key, resolved, reason, "" });
				return true;
			});
		}
	}

	CookResult ValidateSceneShaders(const std::shared_ptr<Scene>& scene, const std::string& rhi)
	{
		CookResult result;
		std::vector<ShaderTarget> targets;
		if (!ParseShaderTargets(rhi, targets, result.error))
			return result;
		const bool hasD3d12 = std::find(targets.begin(), targets.end(), ShaderTarget::D3D12) != targets.end();
#if !(defined(FURY_WITH_DXC) && FURY_WITH_DXC) || !PLATFORM_WINDOWS
		if (hasD3d12)
		{
			result.error = "shaderc --rhi=d3d12 is compiled out: requires Windows with FURY_WITH_DXC=ON";
			return result;
		}
#endif
		std::vector<ShaderWork> work;
		std::vector<std::string> pipelineSources;
		if (!CollectShaderWork(scene, work, pipelineSources, result.error))
			return result;
		result.shadersTotal = 0;
		for (const auto &item : work)
			for (ShaderTarget target : targets)
				result.shadersTotal += CookShaderSupportsTarget(item, target) ? 1 : 0;
		std::string otherTargetNames;
		for (ShaderTarget target : targets)
		{
			if (target != ShaderTarget::D3D12)
				otherTargetNames += (otherTargetNames.empty() ? "" : ",") + std::string(ShaderTargetName(target));
		}

		D3d12RoleCounts d3d12Counts;
		std::vector<std::string> d3d12ReportLines;
		std::vector<std::string> d3d12Failures;
		const char *injectFailure = std::getenv("FURY_SHADERC_INJECT_FAILURE");

		for (const auto &item : work)
		{
			for (ShaderTarget target : targets)
				AddShaderExclusion(result, item, target);

			const bool metal = std::find(targets.begin(), targets.end(), ShaderTarget::Metal) != targets.end()
				&& CookShaderSupportsTarget(item, ShaderTarget::Metal);
			const bool hasOtherSupported = std::any_of(targets.begin(), targets.end(),
				[&](ShaderTarget target) { return target != ShaderTarget::D3D12 && CookShaderSupportsTarget(item, target); });
			if (hasOtherSupported)
			{
				// Compile D3D12 separately so D3D12_ROOT_INSTANCE and per-item profiles stay exact with MSL/WGSL targets.
				ShaderCompileInput compileInput = item.input;
				compileInput.emitMsl = metal;
				compileInput.emitWgsl = std::find(targets.begin(), targets.end(), ShaderTarget::WebGPU) != targets.end()
					&& CookShaderSupportsTarget(item, ShaderTarget::WebGPU);
				compileInput.emitD3d12 = false;
				ShaderModuleCompile compiled;
				if (!CompileGlslToMSL(compileInput, compiled))
				{
					result.error = item.shader + " permutation [" + item.permutation + "] " + otherTargetNames + ": " + compiled.error;
					return result;
				}
				for (ShaderTarget target : targets)
					if (target != ShaderTarget::D3D12 && CookShaderSupportsTarget(item, target))
						++result.shadersCooked;
			}

			if (!hasD3d12 || !CookShaderSupportsTarget(item, ShaderTarget::D3D12))
				continue;

			ShaderCompileInput d3dInput = item.input;
			d3dInput.emitMsl = false;
			d3dInput.emitWgsl = false;
			d3dInput.emitD3d12 = true;
			d3dInput.d3d12ShaderModel = D3d12ShaderModelFor(item);
			ShaderModuleCompile d3dCompiled;
			if (!GetShaderCompiler().Compile(d3dInput, d3dCompiled))
			{
				const std::string stage = D3d12StageFromError(d3dInput, d3dCompiled.error);
				d3d12Failures.push_back(FormatD3d12Failure(item, stage,
					D3d12ProfileFromError(d3dCompiled.error, stage, d3dInput.d3d12ShaderModel),
					D3d12CompileOperation(d3dCompiled.error), d3dCompiled.error));
				continue;
			}

#if defined(FURY_WITH_DXC) && FURY_WITH_DXC
			// Test-only hook exercises the real validation failure path through the CLI.
			ShaderModuleCompile validatedInput = d3dCompiled;
			const bool injected = injectFailure && *injectFailure
				&& item.shader.find(injectFailure) != std::string::npos;
			if (injected)
			{
				if (item.input.computeSource.empty())
					validatedInput.fragment.dxil.clear();
				else
					validatedInput.compute.dxil.clear();
			}
			std::string vStage, vProfile, vOperation, vError;
			if (!ValidateD3d12CompiledProducts(item, d3dInput.d3d12ShaderModel, validatedInput,
				vStage, vProfile, vOperation, vError))
			{
				d3d12Failures.push_back(FormatD3d12Failure(item, vStage, vProfile, vOperation,
					(injected ? "injected failure via FURY_SHADERC_INJECT_FAILURE; " : "") + vError));
				continue;
			}

			const bool compute = !item.input.computeSource.empty();
			const std::string role = D3d12RoleFor(item);
			AccumulateD3d12RoleCounts(d3d12Counts, item, d3dInput.d3d12ShaderModel);
			++result.shadersCooked;

			std::string line = "[shaderc] d3d12 role=" + role + " shader=" + item.shader
				+ " permutation=[" + D3d12PermutationLabel(item) + "] profile="
				+ (compute ? D3d12ProfileFor("compute", d3dInput.d3d12ShaderModel)
					: D3d12ProfileFor("vertex", d3dInput.d3d12ShaderModel) + "," + D3d12ProfileFor("fragment", d3dInput.d3d12ShaderModel))
				+ " artifacts=";
			if (compute)
				line += ".comp.dxil";
			else
				line += ".vert.dxil,.frag.dxil,.vert.offscreen.dxil";
			line += ",.refl";
			d3d12ReportLines.push_back(std::move(line));
#endif
		}

		if (hasD3d12)
		{
			for (const auto &line : d3d12ReportLines)
				std::cout << line << "\n";
			std::cout << "[shaderc] d3d12 permutations: validated=" << d3d12Counts.permutations
				<< " failed=" << d3d12Failures.size()
				<< " core=" << d3d12Counts.core
				<< " feature-profile=" << d3d12Counts.featureProfile
				<< " fallback=" << d3d12Counts.fallback << "\n";
			std::cout << "[shaderc] d3d12 dxil artifacts: total=" << d3d12Counts.totalDxil()
				<< " core=" << d3d12Counts.corePrimaryDxil
				<< " orientation-offscreen=" << d3d12Counts.offscreenTotal()
				<< " (sm_6_0=" << d3d12Counts.offscreenSm60
				<< " sm_6_6=" << d3d12Counts.offscreenSm66 << ")"
				<< " feature-profile=" << d3d12Counts.featureProfilePrimaryDxil
				<< " fallback=" << d3d12Counts.fallbackPrimaryDxil << "\n";
			std::cout << "[shaderc] d3d12 sidecar artifacts: refl=" << d3d12Counts.permutations << "\n";
			if (!d3d12Failures.empty())
			{
				std::ostringstream os;
				os << "d3d12 shaderc failed for " << d3d12Failures.size() << " permutation(s)";
				for (const auto &failure : d3d12Failures)
					os << "\n  " << failure;
				result.error = os.str();
				std::sort(result.shaderExclusions.begin(), result.shaderExclusions.end());
				return result;
			}
		}
		std::sort(result.shaderExclusions.begin(), result.shaderExclusions.end());
		return result;
	}

	bool ValidateCookRhiOption(const std::string &rhi, std::string &error)
	{
		std::vector<ShaderTarget> targets;
		if (!ParseShaderTargets(rhi, targets, error))
			return false;
#if !(defined(FURY_WITH_DXC) && FURY_WITH_DXC) || !PLATFORM_WINDOWS
		if (std::find(targets.begin(), targets.end(), ShaderTarget::D3D12) != targets.end())
		{
			error = "cook --rhi=d3d12 is compiled out: requires Windows with FURY_WITH_DXC=ON";
			return false;
		}
#endif
		return true;
	}

	CookResult CookSceneAssets(const std::shared_ptr<Scene>& scene, const std::string& scenePath, const CookOptions& opts)
	{
		CookResult result;
		g_CookKtxInvocations = 0;

		std::string target = opts.target;
		if (target.empty())
			target = PLATFORM_MACOS ? "legacy" : "modern";
		if (target != "legacy" && target != "modern" && target != "web")
		{
			result.error = "unknown cook target '" + opts.target + "' (expected legacy, modern, or web)";
			return result;
		}

		const std::string ktx = ResolveKtxPath(opts);
		if (!FileUtil::FileExist(ktx))
		{
			result.error = "ktx tool not found at '" + ktx + "'; set FURY_KTX_CLI or pass CookOptions::ktxPath";
			return result;
		}
		const std::string ktxVersion = QueryKtxVersion(ktx);

		const std::string ddcRoot = DdcStore::ResolveRoot(opts.ddcRoot);
		DdcStore ddc(ddcRoot);

		std::string overridesPath = opts.overridesPath;
		if (overridesPath.empty())
		{
			const std::string candidate = StemOf(scenePath) + ".cook.json";
			std::error_code probeEc;
			if (std::filesystem::exists(candidate, probeEc))
				overridesPath = candidate;
		}
		const auto overrides = LoadOverrides(overridesPath);

		const std::shared_ptr<EntityManager> em = scene->GetEntityManager();
		const auto normalByPath = InferNormalUsage(em);

		std::vector<std::string> texturePaths;
		std::vector<std::string> probePaths;
		std::unordered_map<std::string, bool> srgbHints;
		std::unordered_set<std::string> seen;
		em->ForEach<Texture>([&](const std::shared_ptr<Texture>& texture)
		{
			if (!texture->GetPath().empty() && seen.insert(texture->GetPath()).second)
				texturePaths.push_back(texture->GetPath());
			return true;
		});

		CookArchive cook;
		cook.SetContext(scene, em);
		scene->Serialize(cook);
		if (!cook.IsValid())
		{
			result.error = cook.GetErrorPath() + ": " + cook.GetError();
			return result;
		}
		for (const auto& ref : cook.GetReferences())
		{
			if (ref.Identity != ResourceIdentity::Path)
				continue;
			if (ref.Type == typeid(ProbeVolumeAsset))
			{
				probePaths.push_back(ref.Value);
				continue;
			}
			if (ref.Type != typeid(Texture))
				continue;
			if (!seen.insert(ref.Value).second)
				continue;
			texturePaths.push_back(ref.Value);
			srgbHints[ref.Value] = cook.GetTextureSRGB(ref.Value, true);
		}

		result.texturesTotal = (int)texturePaths.size();

		std::vector<TextureEntry> textures;
		std::vector<ShaderManifestEntry> shaders;
		std::vector<PassthroughEntry> passthrough;
		std::vector<ClusterManifestEntry> clusters;
		std::unordered_set<std::string> unresolvedSet;

		for (size_t i = 0; i < texturePaths.size(); ++i)
		{
			const std::string& path = texturePaths[i];
			const std::shared_ptr<Texture> texture = em->Get<Texture>(path);

			const std::string resolved = ResolveCookAsset(path);
			if (!FileUtil::FileExist(resolved))
			{
				unresolvedSet.insert(path);
				std::cout << "[cook] " << (i + 1) << "/" << texturePaths.size()
					<< " unresolved " << path << "\n";
				continue;
			}

			std::string key = CookAssetKey(resolved);
			if (key.empty())
				key = path;

			const bool srgb = texture ? texture->IsSRGB()
				: (srgbHints.find(path) != srgbHints.end() && srgbHints.at(path));
			const bool hasOverride = overrides.find(key) != overrides.end() || overrides.find(path) != overrides.end();
			const Usage usage = hasOverride
				? (overrides.find(key) != overrides.end() ? overrides.at(key) : overrides.at(path))
				: (IsHdrSource(resolved) ? Usage::Hdr
					: (normalByPath.find(path) != normalByPath.end() && normalByPath.at(path) ? Usage::Normal
						: Usage::Color));

			// Alpha is decoded from the source only when it changes the
			// legacy format choice; other paths never need the decode.
			const bool alpha = usage == Usage::Color && target == "legacy" && !hasOverride
				? DetectAlpha(resolved)
				: (usage == Usage::ColorAlpha);

			std::string reason, note;
			const std::string format = FormatForUsage(usage, alpha, target, reason, note);
			if (format.empty())
			{
				passthrough.push_back({ key, resolved, reason, note });
				std::cout << "[cook] " << (i + 1) << "/" << texturePaths.size()
					<< " passthrough " << key << " (" << reason << ")\n";
				continue;
			}

			const std::string settings = "v1|target=" + target + "|format=" + format +
				"|srgb=" + (srgb ? "1" : "0") + "|ktx=" + ktxVersion;
			std::string sourceSha1;
			if (!HashUtil::Sha1HexOfFile(resolved, sourceSha1))
			{
				result.error = "cannot hash source texture " + resolved;
				return result;
			}
			const std::string ddcKey = DdcStore::MakeKey("TEX_", settings, sourceSha1);

			TextureEntry entry;
			entry.key = key;
			entry.srgb = srgb;

			std::string stored = ddc.Lookup(ddcKey);
			if (!stored.empty())
			{
				++result.texturesDdcHits;
				if (!HarvestKtx2(stored, entry, result.error))
					return result;
				std::cout << "[cook] " << (i + 1) << "/" << texturePaths.size()
					<< " ddc-hit " << key << " (" << entry.format << ")\n";
			}
			else
			{
				const auto tmp = MakeTempDir();
				std::string cooked;
				if (!RunKtxPipeline(ktx, resolved, srgb, usage == Usage::Normal, format, tmp, opts.verbose, cooked, result.error))
				{
					RemoveTree(tmp);
					return result;
				}
				stored = ddc.Store(ddcKey, cooked);
				RemoveTree(tmp);
				if (stored.empty())
				{
					result.error = "cannot store DDC entry for " + resolved + " under " + ddcRoot;
					return result;
				}
				++result.texturesCooked;
				if (!HarvestKtx2(stored, entry, result.error))
					return result;
				std::cout << "[cook] " << (i + 1) << "/" << texturePaths.size()
					<< " cooked " << key << " (" << entry.format << ")\n";
			}

			// DDC path relative to the store root, e.g. ab/cd/<hex>.ktx2.
			const std::string rootPrefix = ddc.Root() + "/";
			entry.ddcRel = stored.compare(0, rootPrefix.size(), rootPrefix) == 0
				? stored.substr(rootPrefix.size())
				: stored;
			textures.push_back(std::move(entry));
		}

		std::unordered_set<std::string> clusterKeys;
		em->ForEach<Mesh>([&](const std::shared_ptr<Mesh> &mesh)
		{
			const ClusterLodDescriptor *descriptor = mesh->GetClusterLodDescriptor();
			if (!descriptor)
				return true;
			if (descriptor->content_hash != MeshContentHash(mesh.get()))
			{
				result.error = "stale cluster descriptor for mesh '" + mesh->GetName() + "'";
				return false;
			}
			const std::string contentKey = MakeClusterLodPayloadKey(*descriptor);
			if (!clusterKeys.insert(contentKey).second)
				return true;
			std::string error;
			ClusterLodPayloadResult payload = LoadClusterLodPayload(*descriptor,
				mesh->Positions.Data.size() / 3, ddc, error);
			if (!payload)
			{
				result.error = "mesh '" + mesh->GetName() + "': " + error;
				return false;
			}
			const std::string stored = ddc.PathForKey(contentKey, ".clod");
			const std::string rootPrefix = ddc.Root() + "/";
			ClusterManifestEntry entry;
			entry.key = MakeClusterLodPackedKey(contentKey);
			entry.ddcRel = stored.compare(0, rootPrefix.size(), rootPrefix) == 0
				? stored.substr(rootPrefix.size()) : stored;
			entry.sourceHash = descriptor->content_hash;
			entry.schema = descriptor->schema_version;
			entry.vertexCount = payload.vertex_count;
			entry.clusterCount = payload.asset->clusters.size();
			entry.groupCount = payload.asset->groups.size();
			clusters.push_back(std::move(entry));
			return true;
		});
		if (!result.error.empty())
			return result;
		result.clusterMeshesTotal = clusters.size();
		std::sort(clusters.begin(), clusters.end(),
			[](const ClusterManifestEntry &a, const ClusterManifestEntry &b) { return a.key < b.key; });

		std::vector<StreamMeshManifestEntry> streamMeshes;
		std::unordered_set<std::string> streamKeys;
		em->ForEach<Mesh>([&](const std::shared_ptr<Mesh> &mesh)
		{
			const std::string &contentKey = mesh->GetStreamContentKey();
			if (contentKey.empty() || !streamKeys.insert(contentKey).second)
				return true;
			std::vector<MeshStreamLodData> lods;
			std::string error;
			if (!MakeMeshStreamLods(*mesh, lods, error, true) || ComputeMeshStreamContentKey(lods) != contentKey)
			{
				result.error = "stale mesh stream descriptor for mesh '" + mesh->GetName() + "'";
				return false;
			}
			MeshStreamDescriptor descriptor = LoadMeshStreamDescriptor(contentKey, ddc, error);
			if (!error.empty())
			{
				result.error = "mesh '" + mesh->GetName() + "': " + error;
				return false;
			}
			const std::string stored = ddc.PathForKey(contentKey, ".mstr");
			const std::string rootPrefix = ddc.Root() + "/";
			StreamMeshManifestEntry entry;
			entry.key = MeshStreamArtifactKey(contentKey);
			entry.ddcRel = stored.compare(0, rootPrefix.size(), rootPrefix) == 0 ? stored.substr(rootPrefix.size()) : stored;
			entry.schema = MeshStreamSchemaVersion;
			entry.lodCount = (uint32_t)descriptor.lods.size();
			streamMeshes.push_back(std::move(entry));
			return true;
		});
		if (!result.error.empty())
			return result;
		std::sort(streamMeshes.begin(), streamMeshes.end(),
			[](const StreamMeshManifestEntry &a, const StreamMeshManifestEntry &b) { return a.key < b.key; });

		CollectPassthrough<Mesh>(em, "mesh", false, passthrough, unresolvedSet);
		CollectPassthrough<Heightmap>(em, "heightmap", true, passthrough, unresolvedSet);
		CollectPassthrough<OceanWaves>(em, "ocean", true, passthrough, unresolvedSet);
		CollectPassthrough<ParticleSystem>(em, "particle", false, passthrough, unresolvedSet);
		CollectPassthrough<AnimationClip>(em, "animation", false, passthrough, unresolvedSet);

		std::unordered_map<std::string, bool> probeStale;
		std::unordered_map<std::string, std::string> probeOwners;
		std::function<void(const SceneNode::Ptr &)> collectProbeState = [&](const SceneNode::Ptr &node) {
			if (auto volume = node->GetComponent<AdaptiveProbeVolume>())
			{
				probeStale[volume->GetAssetPath()] = volume->GetStaleMask() != 0;
				probeOwners[volume->GetAssetPath()] = node->GetName();
			}
			for (unsigned int i = 0; i < node->GetChildCount(); ++i)
				collectProbeState(node->GetChildAt(i));
		};
		collectProbeState(scene->GetRootNode());
		em->ForEach<ProbeVolumeAsset>([&](const std::shared_ptr<ProbeVolumeAsset> &asset) {
			probePaths.push_back(asset->GetPath());
			return true;
		});
		std::sort(probePaths.begin(), probePaths.end());
		probePaths.erase(std::unique(probePaths.begin(), probePaths.end()), probePaths.end());
		for (const std::string &path : probePaths)
		{
			if (path.empty())
				continue;
			const std::string resolved = ResolveCookAsset(path);
			const std::string owner = probeOwners.find(path) != probeOwners.end() ? probeOwners[path] + ": " : std::string();
			if (!FileUtil::FileExist(resolved))
			{
				unresolvedSet.insert(owner + path);
				continue;
			}
			std::ifstream input(resolved, std::ios::binary);
			std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
			ProbeVolumeData decoded;
			std::string error;
			if (!DecodeProbeVolume(bytes, decoded, error))
			{
				result.error = "probe volume '" + path + "' (" + owner + "): " + error;
				return result;
			}
			PassthroughEntry entry;
			entry.key = CookAssetKey(resolved);
			if (entry.key.empty())
				entry.key = path;
			entry.source = resolved;
			entry.reason = "probe-volume";
			entry.contentHash = decoded.ContentHash;
			entry.schema = ProbeVolumeFormatVersion;
			entry.baker = ProbeVolumeBakerVersion;
			entry.stale = probeStale.find(path) != probeStale.end() && probeStale[path];
			passthrough.push_back(std::move(entry));
			if (entry.stale)
				std::cout << "[cook] stale probe volume " << path << "\n";
		}

		// Heightmap .r16 files pair with a same-stem .json sidecar read at
		// load time; pack it when it exists on disk.
		{
			const size_t base = passthrough.size();
			for (size_t i = 0; i < base; ++i)
			{
				if (passthrough[i].reason != "heightmap")
					continue;
				const std::string sidecar = StemOf(passthrough[i].source) + ".json";
				std::error_code ec;
				if (!std::filesystem::exists(sidecar, ec))
					continue;
				std::string key = FileUtil::ToCanonicalAssetKey(sidecar);
				if (key.empty())
					key = sidecar;
				passthrough.push_back({ key, sidecar, "heightmap-sidecar", "" });
			}
		}

		// Ocean wave data: ocean.json references baked payloads via *File
		// keys (dispFile/nrmFile per band), resolved against its own dir.
		{
			const size_t base = passthrough.size();
			for (size_t i = 0; i < base; ++i)
			{
				if (passthrough[i].reason != "ocean")
					continue;
				std::string text;
				if (!FileUtil::LoadString(passthrough[i].source, text))
					continue;
				rapidjson::Document doc;
				doc.Parse(text.c_str());
				if (doc.HasParseError() || !doc.IsObject())
					continue;
				const std::string dir = std::filesystem::path(passthrough[i].source).parent_path().string();

				std::vector<std::string> files;
				std::function<void(const rapidjson::Value&)> walk = [&](const rapidjson::Value& v) {
					if (v.IsObject())
					{
						for (auto it = v.MemberBegin(); it != v.MemberEnd(); ++it)
						{
							const std::string name = it->name.GetString();
							if (name.size() >= 4 && name.compare(name.size() - 4, 4, "File") == 0
								&& it->value.IsString())
								files.push_back(it->value.GetString());
							else
								walk(it->value);
						}
					}
					else if (v.IsArray())
					{
						for (auto it = v.Begin(); it != v.End(); ++it)
							walk(*it);
					}
				};
				walk(doc);

				for (const auto& f : files)
				{
					const std::string resolved = FileUtil::NormalizePath(dir + "/" + f);
					std::error_code ec;
					if (!std::filesystem::exists(resolved, ec))
					{
						unresolvedSet.insert(f);
						continue;
					}
					std::string key = FileUtil::ToCanonicalAssetKey(resolved);
					if (key.empty())
						key = resolved;
					passthrough.push_back({ key, resolved, "ocean-payload", "" });
				}
			}
		}

		if (!ValidateCookRhiOption(opts.rhi, result.error))
			return result;
		std::vector<ShaderTarget> shaderTargets;
		if (!ParseShaderTargets(opts.rhi, shaderTargets, result.error))
			return result;
		const bool hasD3d12 = std::find(shaderTargets.begin(), shaderTargets.end(), ShaderTarget::D3D12) != shaderTargets.end();
		std::vector<ShaderWork> shaderWork;
		std::vector<std::string> pipelineSources;
		if (!CollectShaderWork(scene, shaderWork, pipelineSources, result.error))
			return result;
		CollectShaderSources(shaderWork, pipelineSources, passthrough);
		result.shadersTotal = 0;
		for (const auto &item : shaderWork)
			for (ShaderTarget target : shaderTargets)
				result.shadersTotal += CookShaderSupportsTarget(item, target) ? 1 : 0;
		g_ShaderCompilerInvocations = 0;
		D3d12RoleCounts d3d12Counts;
		for (auto &item : shaderWork)
		{
			for (ShaderTarget target : shaderTargets)
				AddShaderExclusion(result, item, target);
			ShaderModuleCompile compiled;
			bool hasCompiled = false;
			for (ShaderTarget target : shaderTargets)
			{
				if (!CookShaderSupportsTarget(item, target))
					continue;
				const bool compute = !item.input.computeSource.empty();
				ShaderCompileInput targetInput = item.input;
				ShaderModuleCompile d3d12Compiled;
				if (target == ShaderTarget::D3D12)
				{
					targetInput.emitMsl = false;
					targetInput.emitWgsl = false;
					targetInput.emitD3d12 = true;
					targetInput.d3d12ShaderModel = D3d12ShaderModelFor(item);
				}
				const std::string key = MakeShaderDdcKey(targetInput, target);
				std::vector<ShaderArtifact> artifacts;
				bool loaded = LoadShaderArtifacts(ddc, key, target, artifacts, compute);
				if (loaded && target == ShaderTarget::D3D12 && !D3d12ArtifactSetComplete(artifacts, compute))
					loaded = false;
				if (loaded)
				{
					++result.shadersDdcHits;
				}
				else
				{
					if (target == ShaderTarget::D3D12)
					{
						++g_ShaderCompilerInvocations;
						if (!GetShaderCompiler().Compile(targetInput, d3d12Compiled))
						{
							const std::string stage = D3d12StageFromError(targetInput, d3d12Compiled.error);
							result.error = FormatD3d12Failure(item, stage,
								D3d12ProfileFromError(d3d12Compiled.error, stage, targetInput.d3d12ShaderModel),
								D3d12CompileOperation(d3d12Compiled.error), d3d12Compiled.error);
							return result;
						}
						artifacts = MakeShaderArtifacts(targetInput, d3d12Compiled, target);
					}
					else
					{
						if (!hasCompiled)
						{
							++g_ShaderCompilerInvocations;
							ShaderCompileInput compileInput = item.input;
							compileInput.emitMsl = CookShaderSupportsTarget(item, ShaderTarget::Metal)
								&& std::find(shaderTargets.begin(), shaderTargets.end(), ShaderTarget::Metal) != shaderTargets.end();
							compileInput.emitWgsl = CookShaderSupportsTarget(item, ShaderTarget::WebGPU)
								&& std::find(shaderTargets.begin(), shaderTargets.end(), ShaderTarget::WebGPU) != shaderTargets.end();
							if (!CompileGlslToMSL(compileInput, compiled))
							{
								result.error = compiled.error;
								return result;
							}
							hasCompiled = true;
						}
						artifacts = MakeShaderArtifacts(item.input, compiled, target);
					}
					if (target == ShaderTarget::D3D12 && !D3d12ArtifactSetComplete(artifacts, compute))
					{
						result.error = item.shader + " permutation [" + D3d12PermutationLabel(item)
							+ "] d3d12: incomplete DXIL/offscreen/reflection artifact set";
						return result;
					}
					if (!StoreShaderArtifacts(ddc, artifacts, result.error))
						return result;
					++result.shadersCooked;
				}
				if (target == ShaderTarget::D3D12)
					AccumulateD3d12RoleCounts(d3d12Counts, item, targetInput.d3d12ShaderModel);
				for (const auto &artifact : artifacts)
				{
					const std::string pakKey = ShaderArtifactPakKey(artifact, ddc);
					ShaderManifestEntry entry{ pakKey, pakKey.substr(4), item.shader,
						item.permutation, ShaderTargetName(target) };
					if (target == ShaderTarget::D3D12)
					{
						entry.role = D3d12RoleFor(item);
						entry.profile = compute ? D3d12ProfileFor("compute", targetInput.d3d12ShaderModel)
							: D3d12ProfileFor("vertex", targetInput.d3d12ShaderModel) + ","
								+ D3d12ProfileFor("fragment", targetInput.d3d12ShaderModel);
						entry.artifactRole = D3d12ArtifactRole(artifact.extension);
					}
					shaders.push_back(std::move(entry));
				}
			}
		}
		if (hasD3d12)
		{
			++result.shadersTotal;
			std::vector<unsigned char> conversionDxil;
			bool conversionCacheHit = false;
			if (!LoadD3d12IndirectConversion(conversionDxil, ddc.Root(), &conversionCacheHit, result.error))
				return result;
			if (conversionCacheHit) ++result.shadersDdcHits;
			else ++result.shadersCooked;
			ShaderArtifact artifact{ D3D12IndirectConversionCacheKey(), ".comp.dxil", std::move(conversionDxil) };
			const std::string pakKey = ShaderArtifactPakKey(artifact, ddc);
			shaders.push_back({ pakKey, pakKey.substr(4), "D3D12IndirectConversion",
				"version=" + std::to_string(D3D12IndirectConversionVersion), "d3d12",
				"native-conversion", "cs_6_0", "primary" });
			std::cout << "[cook] d3d12 backend resources: native-conversion=1 profile=cs_6_0\n";
		}
		if (hasD3d12)
		{
			std::cout << "[cook] d3d12 permutations: total=" << d3d12Counts.permutations
				<< " core=" << d3d12Counts.core
				<< " feature-profile=" << d3d12Counts.featureProfile
				<< " fallback=" << d3d12Counts.fallback << "\n";
			std::cout << "[cook] d3d12 dxil artifacts: total=" << d3d12Counts.totalDxil()
				<< " core=" << d3d12Counts.corePrimaryDxil
				<< " orientation-offscreen=" << d3d12Counts.offscreenTotal()
				<< " (sm_6_0=" << d3d12Counts.offscreenSm60
				<< " sm_6_6=" << d3d12Counts.offscreenSm66 << ")"
				<< " feature-profile=" << d3d12Counts.featureProfilePrimaryDxil
				<< " fallback=" << d3d12Counts.fallbackPrimaryDxil << "\n";
			std::cout << "[cook] d3d12 sidecar artifacts: refl=" << d3d12Counts.permutations << "\n";
		}

		for (ShaderTarget target : shaderTargets)
		{
			if (target != ShaderTarget::Metal)
				continue;
			++result.shadersTotal;
			ShaderArtifact artifact;
			artifact.key = MetalIndirectEncoderCacheKey();
			artifact.extension = ".metal";
			artifact.bytes.assign(MetalIndirectEncoderSource,
				MetalIndirectEncoderSource + std::strlen(MetalIndirectEncoderSource));
			if (ddc.Has(artifact.key, artifact.extension))
				++result.shadersDdcHits;
			else
			{
				if (!StoreShaderArtifacts(ddc, { artifact }, result.error))
					return result;
				++result.shadersCooked;
			}
			const std::string pakKey = ShaderArtifactPakKey(artifact, ddc);
			shaders.push_back({ pakKey, pakKey.substr(4), "MetalIndirectICBEncoder",
				"version=" + std::to_string(MetalIndirectEncoderVersion), "metal" });
		}

		for (ShaderTarget target : shaderTargets)
		{
			if (target != ShaderTarget::Metal)
				continue;
			const std::pair<const char *, const char *> resources[] = {
				{ "software", MetalVisibilitySoftwareSource },
				{ "hardware-vertex", MetalVisibilityHardwareVertexSource },
				{ "hardware-fragment", MetalVisibilityHardwareFragmentSource }
			};
			for (const auto &resource : resources)
			{
				++result.shadersTotal;
				ShaderArtifact artifact;
				artifact.key = MetalVisibilityCacheKey(resource.first, resource.second);
				artifact.extension = ".metal";
				artifact.bytes.assign(resource.second, resource.second + std::strlen(resource.second));
				if (ddc.Has(artifact.key, artifact.extension))
					++result.shadersDdcHits;
				else
				{
					if (!StoreShaderArtifacts(ddc, { artifact }, result.error))
						return result;
					++result.shadersCooked;
				}
				const std::string pakKey = ShaderArtifactPakKey(artifact, ddc);
				shaders.push_back({ pakKey, pakKey.substr(4), resource.first, "version=1|msl=3.1", "metal" });
			}
		}

		std::sort(shaders.begin(), shaders.end(),
			[](const ShaderManifestEntry& a, const ShaderManifestEntry& b) { return a.key < b.key; });
		std::sort(textures.begin(), textures.end(),
			[](const TextureEntry& a, const TextureEntry& b) { return a.key < b.key; });
		std::sort(passthrough.begin(), passthrough.end(),
			[](const PassthroughEntry& a, const PassthroughEntry& b) { return a.key < b.key; });
		result.unresolved.assign(unresolvedSet.begin(), unresolvedSet.end());
		std::sort(result.unresolved.begin(), result.unresolved.end());
		std::sort(result.shaderExclusions.begin(), result.shaderExclusions.end());

		std::string manifestPath = opts.manifestOut;
		if (manifestPath.empty())
			manifestPath = StemOf(scenePath) + ".cookmanifest.json";
		if (!WriteManifest(manifestPath, scenePath, target, ktxVersion, textures, shaders, passthrough, clusters, streamMeshes, result.unresolved))
		{
			result.error = "cannot write cook manifest to " + manifestPath;
			return result;
		}
		result.manifestPath = manifestPath;

		std::cout << "[cook] done: " << result.texturesCooked << " textures cooked, " << result.texturesDdcHits
			<< " ddc-hits; " << result.shadersCooked << " shader targets cooked, " << result.shadersDdcHits
			<< " ddc-hits; " << result.unresolved.size() << " unresolved, "
			<< passthrough.size() << " passthrough, " << result.clusterMeshesTotal
			<< " cluster meshes -> " << manifestPath << "\n";

		return result;
	}
}
