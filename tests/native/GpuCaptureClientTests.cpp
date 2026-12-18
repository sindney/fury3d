#include "Fury/GpuCaptureClient.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace
{
	using namespace fury;
	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	std::string Escape(const std::string& value)
	{
		std::string out;
		for (char c : value)
		{
			if (c == '\\' || c == '"') out += '\\';
			out += c;
		}
		return out;
	}

	void Append(const std::filesystem::path& session, const std::string& line)
	{
		std::ofstream output(session / "events.jsonl", std::ios::app | std::ios::binary);
		output << line;
		output.close();
	}

	void Event(const std::filesystem::path& session, const std::string& name, const std::string& extra = "",
		const std::string& api = "opengl")
	{
		Append(session, "{\"schema\":\"gfxrecon-desktop-session/1\",\"event\":\"" + name +
			"\",\"api\":\"" + api + "\",\"status\":\"ok\",\"session\":\"" + Escape(session.string()) + "\"" +
			(extra.empty() ? "" : "," + extra) + "}\n");
	}

	void Arm(const std::filesystem::path& session, const std::string& api = "opengl")
	{
		std::filesystem::create_directories(session / "requests");
		Event(session, "armed", "\"requests\":\"" + Escape((session / "requests").string()) +
			"\",\"stop_file\":\"" + Escape((session / "stop").string()) + "\"", api);
	}

	std::filesystem::path Artifact(const std::filesystem::path& session, const std::string& name, bool assets = true)
	{
		std::filesystem::path trace = session / (name + ".trace");
		{ std::ofstream output(trace, std::ios::binary); output << "trace"; }
		if (assets)
		{
			std::filesystem::create_directories(trace.string() + ".assets");
			{ std::ofstream output(trace.string() + ".assets/manifest.json"); output << "{}"; }
		}
		return trace;
	}

	void Complete(const std::filesystem::path& session, const std::string& id, const std::filesystem::path& trace,
		const std::string& api = "opengl")
	{
		Event(session, "capture_complete", "\"request_id\":\"" + id + "\",\"capture_path\":\"" +
			Escape(trace.string()) + "\",\"frame_range\":{\"first\":10,\"last\":12,\"count\":3}", api);
	}

	std::filesystem::path MakeSession()
	{
		static int next = 0;
		auto path = std::filesystem::temp_directory_path() /
			("fury-capture-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
				"-" + std::to_string(next++));
		std::filesystem::create_directories(path);
		return path;
	}

	void TestProtocol()
	{
		auto session = MakeSession();
		GpuCaptureClient client(session);
		std::string error;
		CHECK(!client.RequestCapture("early", error));
		Arm(session);
		client.Poll();
		CHECK(client.IsArmed());
		CHECK(client.CanCapture());
		CHECK(client.RequestCapture("first", error));
		auto request = session / "requests/first.json";
		CHECK(std::filesystem::exists(request));
		CHECK(!std::filesystem::exists(session / "requests/first.json.tmp"));
		CHECK(!client.RequestCapture("second", error));
		CHECK(!std::filesystem::exists(session / "requests/second.json"));
		Event(session, "recording", "\"request_id\":\"first\"");
		auto trace = Artifact(session, "first");
		Complete(session, "first", trace);
		client.Poll();
		client.Poll();
		CHECK(client.State() == GpuCaptureState::Complete);
		CHECK(client.LatestArtifact() == trace.string());
		CHECK(client.CanCapture());

		CHECK(client.RequestCapture("", error));
		std::string second = client.ActiveRequest();
		CHECK(!second.empty() && second != "first");
		auto secondTrace = Artifact(session, "second", false);
		Complete(session, second, secondTrace);
		client.Poll();
		CHECK(client.State() == GpuCaptureState::Failed);
		CHECK(client.LatestError().find("companion assets") != std::string::npos);
		CHECK(client.Stop(error));
		CHECK(std::filesystem::exists(session / "stop"));
		Event(session, "session_ended", "\"game_running\":true,\"close_app\":false");
		client.Poll();
		CHECK(!client.IsArmed());
		CHECK(client.State() == GpuCaptureState::Ended);
		std::filesystem::remove_all(session);
	}

	void TestValidationAndIncrementalReads()
	{
		auto session = MakeSession();
		std::filesystem::create_directories(session / "requests");
		std::string armed = "{\"schema\":\"gfxrecon-desktop-session/1\",\"event\":\"armed\",\"api\":\"opengl\",\"requests\":\"" +
			Escape((session / "requests").string()) + "\",\"stop_file\":\"" + Escape((session / "stop").string()) + "\"}\n";
		Append(session, armed.substr(0, armed.size() / 2));
		GpuCaptureClient client(session);
		client.Poll();
		CHECK(!client.IsArmed());
		Append(session, armed.substr(armed.size() / 2));
		client.Poll();
		CHECK(client.IsArmed());
		std::string error;
		CHECK(!client.RequestCapture("Bad ID", error));
		CHECK(!client.RequestCapture("UPPER", error));
		CHECK(client.RequestCapture("valid_id", error));
		auto trace = Artifact(session, "relative");
		Event(session, "capture_complete", "\"request_id\":\"valid_id\",\"capture_path\":\"relative.trace\",\"frame_range\":{\"first\":1,\"last\":3,\"count\":3}");
		client.Poll();
		CHECK(client.State() == GpuCaptureState::Failed);
		CHECK(client.LatestError().find("relative") != std::string::npos);
		std::filesystem::remove_all(session);
	}

	void TestLaunchHelpers()
	{
		CHECK(GpuCaptureWrapperPath("").empty());
		CHECK(GpuCaptureWrapperPath("/repo/examples/furye") ==
			std::filesystem::path("/repo/tools/gfxrecon_session.py"));
		std::string error;
		CHECK(!GpuCaptureCheckLaunch("/repo/tools/missing_session.py", "opengl", "/repo/examples/furye", error));
		CHECK(error.find("gfxrecon wrapper not found") != std::string::npos);
	}

#if defined(_WIN32)
	void TestVulkanCaptureWithoutCompanionAssets()
	{
		auto session = MakeSession();
		GpuCaptureClient client(session);
		Arm(session, "vulkan");
		client.Poll();
		CHECK(client.IsArmed());
		std::string error;
		CHECK(client.RequestCapture("first", error));
		auto capture = session / "first.gfxr";
		{ std::ofstream output(capture, std::ios::binary); output << "gfxr"; }
		Complete(session, "first", capture, "vulkan");
		client.Poll();
		CHECK(client.State() == GpuCaptureState::Complete);
		CHECK(client.LatestArtifact() == capture.string());
		std::filesystem::remove_all(session);
	}
#endif
}

int main()
{
	TestProtocol();
	TestValidationAndIncrementalReads();
	TestLaunchHelpers();
#if defined(_WIN32)
	TestVulkanCaptureWithoutCompanionAssets();
#endif
	if (failures != 0)
	{
		std::cerr << failures << " GPU capture checks failed" << std::endl;
		return 1;
	}
	std::cout << "GPU capture client tests passed" << std::endl;
	return 0;
}
