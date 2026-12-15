#include "GpuCaptureClient.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <spawn.h>
extern char** environ;
#endif

namespace fury
{
	namespace
	{
		std::string JsonString(const rapidjson::Value& event, const char* name)
		{
			auto found = event.FindMember(name);
			return found != event.MemberEnd() && found->value.IsString() ? found->value.GetString() : "";
		}

		std::string CaptureError(const rapidjson::Value& event)
		{
			auto found = event.FindMember("error");
			if (found == event.MemberEnd() || !found->value.IsObject()) return "capture failed without controller diagnostics";
			std::string code = JsonString(found->value, "code");
			std::string message = JsonString(found->value, "message");
			return code.empty() ? message : code + ": " + message;
		}

		bool HasRegularFile(const std::filesystem::path& directory)
		{
			std::error_code error;
			for (std::filesystem::recursive_directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
				if (it->is_regular_file()) return true;
			return false;
		}

		bool SpawnDetached(const std::vector<std::string>& arguments, std::string& error)
		{
			if (arguments.empty()) return false;
			std::vector<char*> argv;
			argv.reserve(arguments.size() + 1);
			for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
			argv.push_back(nullptr);
#if defined(_WIN32)
			intptr_t result = _spawnv(_P_DETACH, arguments[0].c_str(), argv.data());
			if (result == -1)
			{
				error = "failed to launch '" + arguments[0] + "'";
				return false;
			}
#else
			pid_t pid = 0;
			int result = posix_spawn(&pid, arguments[0].c_str(), nullptr, nullptr, argv.data(), environ);
			if (result != 0)
			{
				error = "failed to launch '" + arguments[0] + "': " + std::to_string(result);
				return false;
			}
#endif
			return true;
		}
	}

	std::unique_ptr<GpuCaptureClient> GpuCaptureClient::FromEnvironment()
	{
		const char* session = std::getenv("FURY_GPU_CAPTURE_SESSION");
		if (!session || !*session) return nullptr;
		std::filesystem::path path(session);
		std::error_code error;
		if (!path.is_absolute() || !std::filesystem::is_directory(path, error)) return nullptr;
		return std::make_unique<GpuCaptureClient>(std::move(path));
	}

	GpuCaptureClient::GpuCaptureClient(std::filesystem::path session)
		: m_Session(std::filesystem::absolute(std::move(session)).lexically_normal())
	{
	}

	bool GpuCaptureClient::Fail(const std::string& error)
	{
		m_LatestError = error;
		m_State = GpuCaptureState::Failed;
		return false;
	}

	void GpuCaptureClient::Poll()
	{
		std::filesystem::path eventsPath = m_Session / "events.jsonl";
		std::error_code filesystemError;
		uintmax_t size = std::filesystem::file_size(eventsPath, filesystemError);
		if (filesystemError) return;
		if (size < m_ReadOffset)
		{
			m_ReadOffset = 0;
			m_PartialLine.clear();
		}
		if (size == m_ReadOffset) return;
		std::ifstream input(eventsPath, std::ios::binary);
		input.seekg(static_cast<std::streamoff>(m_ReadOffset));
		std::string appended((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		m_ReadOffset += appended.size();
		m_PartialLine += appended;
		size_t start = 0;
		for (;;)
		{
			size_t end = m_PartialLine.find('\n', start);
			if (end == std::string::npos) break;
			std::string line = m_PartialLine.substr(start, end - start);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			if (!line.empty()) ProcessEvent(line);
			start = end + 1;
		}
		m_PartialLine.erase(0, start);
	}

	void GpuCaptureClient::ProcessEvent(const std::string& line)
	{
		rapidjson::Document event;
		event.Parse(line.c_str(), line.size());
		if (event.HasParseError() || !event.IsObject())
		{
			Fail("invalid capture controller JSONL event");
			return;
		}
		std::string schema = JsonString(event, "schema");
		if (schema != "gfxrecon-desktop-session/1")
		{
			Fail("unsupported capture controller schema '" + schema + "'");
			return;
		}
		std::string name = JsonString(event, "event");
		std::string api = JsonString(event, "api");
		if (!api.empty()) m_Api = api;
		if (name == "armed")
		{
			m_Inbox = JsonString(event, "requests");
			m_StopFile = JsonString(event, "stop_file");
			m_Compatible = (m_Api == "opengl");
#if defined(_WIN32)
			m_Compatible = m_Compatible || m_Api == "vulkan";
#endif
			if (m_Inbox.is_absolute() && m_StopFile.is_absolute() && m_Compatible)
			{
				m_Armed = true;
				m_State = GpuCaptureState::Armed;
			}
			else
			{
				m_Armed = false;
				Fail(m_Compatible ? "armed event has invalid request or stop paths" : "capture API '" + m_Api + "' is unsupported on this host");
			}
			return;
		}
		if (name == "recording")
		{
			std::string request = JsonString(event, "request_id");
			if (m_ActiveRequest.empty() || request == m_ActiveRequest)
			{
				m_ActiveRequest = request;
				m_UsedRequestIds.insert(request);
				m_State = GpuCaptureState::Recording;
			}
			return;
		}
		if (name == "capture_complete")
		{
			std::string request = JsonString(event, "request_id");
			if (request != m_ActiveRequest) return;
			std::string error;
			if (!ValidateCompletion(event, error))
			{
				Fail(error);
				return;
			}
			m_LatestArtifact = JsonString(event, "capture_path");
			m_LastRequest = request;
			m_ActiveRequest.clear();
			m_LatestError.clear();
			m_State = GpuCaptureState::Complete;
			return;
		}
		if (name == "capture_failed")
		{
			std::string request = JsonString(event, "request_id");
			if (!request.empty() && request != m_ActiveRequest) return;
			m_LastRequest = request;
			m_ActiveRequest.clear();
			Fail((request.empty() ? "" : request + ": ") + CaptureError(event));
			return;
		}
		if (name == "session_ended")
		{
			m_Armed = false;
			m_ActiveRequest.clear();
			m_State = GpuCaptureState::Ended;
		}
	}

	bool GpuCaptureClient::ValidateCompletion(const rapidjson::Value& event, std::string& error)
	{
		std::filesystem::path capture(JsonString(event, "capture_path"));
		std::error_code filesystemError;
		if (!capture.is_absolute() || !std::filesystem::is_regular_file(capture, filesystemError) ||
			std::filesystem::file_size(capture, filesystemError) == 0)
		{
			error = "capture artifact is missing, relative, or empty: " + capture.string();
			return false;
		}
		auto range = event.FindMember("frame_range");
		if (range == event.MemberEnd() || !range->value.IsObject())
		{
			error = "capture completion has no frame range";
			return false;
		}
		auto first = range->value.FindMember("first");
		auto last = range->value.FindMember("last");
		auto count = range->value.FindMember("count");
		if (first == range->value.MemberEnd() || last == range->value.MemberEnd() || count == range->value.MemberEnd() ||
			!first->value.IsUint64() || !last->value.IsUint64() || !count->value.IsUint64() ||
			first->value.GetUint64() == 0 || last->value.GetUint64() < first->value.GetUint64() || count->value.GetUint64() == 0)
		{
			error = "capture completion has an invalid frame range";
			return false;
		}
		// Vulkan .gfxr captures embed their resources; only apitrace traces carry an adjacent assets manifest.
		if (m_Api != "vulkan")
		{
			std::filesystem::path assets(capture.string() + ".assets");
			if (!std::filesystem::is_directory(assets, filesystemError) || !HasRegularFile(assets))
			{
				error = "capture companion assets are missing or empty: " + assets.string();
				return false;
			}
		}
		return true;
	}

	bool GpuCaptureClient::ValidRequestId(const std::string& id)
	{
		if (id.empty() || id.size() > 64) return false;
		for (unsigned char c : id)
			if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-' && c != '_') return false;
		return true;
	}

	std::string GpuCaptureClient::NextRequestId()
	{
		auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		return "capture-" + std::to_string(stamp) + "-" + std::to_string(m_NextId++);
	}

	bool GpuCaptureClient::CanCapture() const
	{
		return m_Armed && m_Compatible && m_ActiveRequest.empty();
	}

	bool GpuCaptureClient::RequestCapture(std::string requestId, std::string& error)
	{
		Poll();
		error.clear();
		if (!CanCapture())
		{
			error = m_ActiveRequest.empty() ? "no armed compatible capture session; " + LaunchGuidance() :
				"capture request '" + m_ActiveRequest + "' is already active";
			return false;
		}
		if (requestId.empty()) requestId = NextRequestId();
		if (!ValidRequestId(requestId) || m_UsedRequestIds.find(requestId) != m_UsedRequestIds.end())
		{
			error = "request ID must be unique and use 1..64 lowercase letters, digits, hyphens, or underscores";
			return false;
		}
		std::filesystem::path finalPath = m_Inbox / (requestId + ".json");
		std::filesystem::path temporaryPath = m_Inbox / (requestId + ".json.tmp");
		{
			std::ofstream output(temporaryPath, std::ios::binary | std::ios::trunc);
			output << "{}\n";
			output.close();
			if (!output)
			{
				error = "cannot write capture request: " + temporaryPath.string();
				return false;
			}
		}
		std::error_code filesystemError;
		std::filesystem::rename(temporaryPath, finalPath, filesystemError);
		if (filesystemError)
		{
			std::filesystem::remove(temporaryPath);
			error = "cannot publish capture request: " + filesystemError.message();
			return false;
		}
		m_UsedRequestIds.insert(requestId);
		m_ActiveRequest = requestId;
		m_LastRequest = requestId;
		m_LatestError.clear();
		m_State = GpuCaptureState::Recording;
		return true;
	}

	bool GpuCaptureClient::Stop(std::string& error)
	{
		Poll();
		error.clear();
		if (m_StopFile.empty() || !m_StopFile.is_absolute())
		{
			error = "no armed capture session; " + LaunchGuidance();
			return false;
		}
		std::ofstream output(m_StopFile, std::ios::binary | std::ios::trunc);
		output.close();
		if (!output)
		{
			error = "cannot create capture stop file: " + m_StopFile.string();
			return false;
		}
		return true;
	}

	bool GpuCaptureClient::OpenCapture(const std::string& path, std::string& error) const
	{
		error.clear();
		std::filesystem::path capture = path.empty() ? std::filesystem::path(m_LatestArtifact) : std::filesystem::absolute(path);
		if (capture.empty() || !std::filesystem::is_regular_file(capture))
		{
			error = "capture file is unavailable: " + capture.string();
			return false;
		}
		const char* guiEnvironment = std::getenv("FURY_GFXRECON_GUI");
		if (!guiEnvironment || !*guiEnvironment)
		{
			error = "FURY_GFXRECON_GUI is not set; launch through tools/gfxrecon_session.py or set the GUI path";
			return false;
		}
		std::filesystem::path gui(guiEnvironment);
		if (gui.empty() || !std::filesystem::exists(gui))
		{
			error = "gfxrecon-gui not found: " + gui.string();
			return false;
		}
#if defined(__APPLE__)
		if (std::filesystem::is_directory(gui)) gui /= "Contents/MacOS/gfxrecon-gui";
#endif
		std::vector<std::string> arguments = { gui.string() };
		if (const char* settings = std::getenv("FURY_GFXRECON_SETTINGS_DIR"); settings && *settings)
			arguments.insert(arguments.end(), { "--settings-dir", settings });
		arguments.insert(arguments.end(), { "--open", capture.string() });
		return SpawnDetached(arguments, error);
	}

	bool GpuCaptureClient::RevealCapture(const std::string& path, std::string& error) const
	{
		error.clear();
		std::filesystem::path capture = path.empty() ? std::filesystem::path(m_LatestArtifact) : std::filesystem::absolute(path);
		if (capture.empty() || !std::filesystem::is_regular_file(capture))
		{
			error = "capture file is unavailable: " + capture.string();
			return false;
		}
#if defined(_WIN32)
		return SpawnDetached({ "explorer.exe", "/select," + capture.string() }, error);
#elif defined(__APPLE__)
		return SpawnDetached({ "/usr/bin/open", "-R", capture.string() }, error);
#else
		error = "folder reveal is unsupported on this host";
		return false;
#endif
	}

	std::string GpuCaptureClient::StatusText() const
	{
		std::ostringstream output;
		output << "session: " << m_Session.string() << "\nstate: ";
		switch (m_State)
		{
		case GpuCaptureState::WaitingForArmed: output << "waiting_for_armed"; break;
		case GpuCaptureState::Armed: output << "armed"; break;
		case GpuCaptureState::Recording: output << "recording"; break;
		case GpuCaptureState::Complete: output << "complete"; break;
		case GpuCaptureState::Failed: output << "failed"; break;
		case GpuCaptureState::Ended: output << "ended"; break;
		}
		if (!m_Api.empty()) output << "\napi: " << m_Api;
		if (!m_ActiveRequest.empty()) output << "\nactive request: " << m_ActiveRequest;
		if (!m_LatestArtifact.empty()) output << "\nartifact: " << m_LatestArtifact;
		if (!m_LatestError.empty()) output << "\nerror: " << m_LatestError;
		return output.str();
	}

	std::string GpuCaptureClient::LaunchGuidance()
	{
		return "relaunch with `python3 tools/gfxrecon_session.py --api opengl -- examples/furye --rhi=opengl`; capture cannot attach to an uninstrumented process";
	}
}
