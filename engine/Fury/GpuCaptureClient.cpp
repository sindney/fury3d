#include "GpuCaptureClient.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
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
			// The editor ignores SIGCHLD after Play, which breaks waitpid in spawned tools.
			posix_spawnattr_t attributes;
			posix_spawnattr_init(&attributes);
			sigset_t signals;
			sigemptyset(&signals);
			sigaddset(&signals, SIGCHLD);
			posix_spawnattr_setsigdefault(&attributes, &signals);
			posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF);
			pid_t pid = 0;
			int result = posix_spawn(&pid, arguments[0].c_str(), nullptr, &attributes, argv.data(), environ);
			posix_spawnattr_destroy(&attributes);
			if (result != 0)
			{
				error = "failed to launch '" + arguments[0] + "': " + std::to_string(result);
				return false;
			}
#endif
			return true;
		}

		std::vector<std::string> SessionCommand(const std::filesystem::path& wrapper, const std::string& api,
			const std::filesystem::path& executable, const std::vector<std::string>& arguments, bool check)
		{
#if defined(_WIN32)
			std::vector<std::string> command = { "python" };
#else
			std::vector<std::string> command = { "/usr/bin/env", "python3" };
#endif
			command.insert(command.end(), { wrapper.string(), "--api", api, "--cwd", std::filesystem::current_path().string() });
			if (check) command.push_back("--check");
			command.push_back("--");
			command.push_back(executable.string());
			command.insert(command.end(), arguments.begin(), arguments.end());
			return command;
		}

		// Runs the command to completion with stdout and stderr merged into `output`.
		int RunCapture(const std::vector<std::string>& arguments, std::string& output)
		{
#if defined(_WIN32)
			std::string commandLine;
			for (const std::string& argument : arguments)
				commandLine += (commandLine.empty() ? "\"" : " \"") + argument + "\"";
			std::vector<char> commandBuffer(commandLine.begin(), commandLine.end());
			commandBuffer.push_back('\0');
			SECURITY_ATTRIBUTES inheritable{};
			inheritable.nLength = sizeof(inheritable);
			inheritable.bInheritHandle = TRUE;
			HANDLE readEnd = nullptr;
			HANDLE writeEnd = nullptr;
			if (!CreatePipe(&readEnd, &writeEnd, &inheritable, 0)) return -1;
			SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);
			STARTUPINFOA startup{};
			startup.cb = sizeof(startup);
			startup.dwFlags = STARTF_USESTDHANDLES;
			startup.hStdOutput = writeEnd;
			startup.hStdError = writeEnd;
			PROCESS_INFORMATION process{};
			if (!CreateProcessA(arguments[0].c_str(), commandBuffer.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process))
			{
				CloseHandle(readEnd);
				CloseHandle(writeEnd);
				return -1;
			}
			CloseHandle(writeEnd);
			char buffer[4096];
			DWORD count = 0;
			while (ReadFile(readEnd, buffer, sizeof(buffer), &count, nullptr) && count > 0) output.append(buffer, buffer + count);
			CloseHandle(readEnd);
			WaitForSingleObject(process.hProcess, INFINITE);
			DWORD code = 0;
			GetExitCodeProcess(process.hProcess, &code);
			CloseHandle(process.hProcess);
			CloseHandle(process.hThread);
			return static_cast<int>(code);
#else
			int pipeFds[2] = { -1, -1 };
			if (pipe(pipeFds) != 0) return -1;
			std::vector<char*> argv;
			argv.reserve(arguments.size() + 1);
			for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
			argv.push_back(nullptr);
			// The editor ignores SIGCHLD after Play, which discards the exit status.
			struct sigaction previous{};
			struct sigaction reset{};
			reset.sa_handler = SIG_DFL;
			sigemptyset(&reset.sa_mask);
			sigaction(SIGCHLD, &reset, &previous);
			posix_spawn_file_actions_t actions;
			posix_spawn_file_actions_init(&actions);
			posix_spawn_file_actions_addclose(&actions, pipeFds[0]);
			posix_spawn_file_actions_adddup2(&actions, pipeFds[1], STDOUT_FILENO);
			posix_spawn_file_actions_adddup2(&actions, pipeFds[1], STDERR_FILENO);
			posix_spawn_file_actions_addclose(&actions, pipeFds[1]);
			pid_t pid = 0;
			int result = posix_spawn(&pid, arguments[0].c_str(), &actions, nullptr, argv.data(), environ);
			posix_spawn_file_actions_destroy(&actions);
			close(pipeFds[1]);
			if (result != 0)
			{
				sigaction(SIGCHLD, &previous, nullptr);
				close(pipeFds[0]);
				return -1;
			}
			char buffer[4096];
			ssize_t count = 0;
			while ((count = read(pipeFds[0], buffer, sizeof(buffer))) > 0) output.append(buffer, buffer + count);
			close(pipeFds[0]);
			int status = 0;
			const bool exited = waitpid(pid, &status, 0) >= 0 && WIFEXITED(status);
			sigaction(SIGCHLD, &previous, nullptr);
			return exited ? WEXITSTATUS(status) : -1;
#endif
		}
	}

	std::filesystem::path GpuCaptureWrapperPath(const std::filesystem::path& executable)
	{
		if (executable.empty()) return {};
		return (executable.parent_path().parent_path() / "tools" / "gfxrecon_session.py").lexically_normal();
	}

	bool GpuCaptureCheckLaunch(const std::filesystem::path& wrapper, const std::string& api,
		const std::filesystem::path& executable, std::string& error)
	{
		error.clear();
		std::error_code filesystemError;
		if (wrapper.empty() || !std::filesystem::is_regular_file(wrapper, filesystemError))
		{
			error = "gfxrecon wrapper not found: " + wrapper.string();
			return false;
		}
		std::string output;
		const int code = RunCapture(SessionCommand(wrapper, api, executable, {}, true), output);
		const size_t first = output.find_first_not_of(" \t\r\n");
		const size_t last = output.find_last_not_of(" \t\r\n");
		output = first == std::string::npos ? std::string() : output.substr(first, last - first + 1);
		if (code == 0) return true;
		error = output.empty() ? "gfxrecon preflight failed (exit code " + std::to_string(code) + ")" : output;
		return false;
	}

	bool GpuCaptureLaunch(const std::filesystem::path& wrapper, const std::string& api,
		const std::filesystem::path& executable, const std::vector<std::string>& arguments, std::string& error)
	{
		if (!GpuCaptureCheckLaunch(wrapper, api, executable, error)) return false;
		return SpawnDetached(SessionCommand(wrapper, api, executable, arguments, false), error);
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
