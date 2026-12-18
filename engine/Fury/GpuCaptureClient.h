#ifndef _FURY_GPU_CAPTURE_CLIENT_H_
#define _FURY_GPU_CAPTURE_CLIENT_H_

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include <rapidjson/document.h>

#include "Macros.h"

namespace fury
{
	// tools/gfxrecon_session.py under the executable's parent directory.
	FURY_API std::filesystem::path GpuCaptureWrapperPath(const std::filesystem::path& executable);

	// Validates tools and host support for `api` without starting a session.
	FURY_API bool GpuCaptureCheckLaunch(const std::filesystem::path& wrapper, const std::string& api,
		const std::filesystem::path& executable, std::string& error);

	// Starts `executable` detached in a fresh armed capture session.
	FURY_API bool GpuCaptureLaunch(const std::filesystem::path& wrapper, const std::string& api,
		const std::filesystem::path& executable, const std::vector<std::string>& arguments, std::string& error);

	enum class GpuCaptureState
	{
		WaitingForArmed,
		Armed,
		Recording,
		Complete,
		Failed,
		Ended
	};

	class FURY_API GpuCaptureClient
	{
	public:
		static std::unique_ptr<GpuCaptureClient> FromEnvironment();
		explicit GpuCaptureClient(std::filesystem::path session);

		void Poll();
		bool RequestCapture(std::string requestId, std::string& error);
		bool Stop(std::string& error);
		bool OpenCapture(const std::string& path, std::string& error) const;
		bool RevealCapture(const std::string& path, std::string& error) const;

		bool IsArmed() const { return m_Armed; }
		bool CanCapture() const;
		bool Compatible() const { return m_Compatible; }
		GpuCaptureState State() const { return m_State; }
		const std::string& Api() const { return m_Api; }
		const std::string& ActiveRequest() const { return m_ActiveRequest; }
		const std::string& LatestArtifact() const { return m_LatestArtifact; }
		const std::string& LatestError() const { return m_LatestError; }
		const std::filesystem::path& Session() const { return m_Session; }
		std::string StatusText() const;
		static std::string LaunchGuidance();

	private:
		void ProcessEvent(const std::string& line);
		bool ValidateCompletion(const rapidjson::Value& event, std::string& error);
		bool Fail(const std::string& error);
		static bool ValidRequestId(const std::string& id);
		std::string NextRequestId();

		std::filesystem::path m_Session;
		std::filesystem::path m_Inbox;
		std::filesystem::path m_StopFile;
		std::uint64_t m_ReadOffset = 0;
		std::string m_PartialLine;
		GpuCaptureState m_State = GpuCaptureState::WaitingForArmed;
		bool m_Armed = false;
		bool m_Compatible = true;
		std::string m_Api;
		std::string m_ActiveRequest;
		std::string m_LatestArtifact;
		std::string m_LatestError;
		std::string m_LastRequest;
		std::unordered_set<std::string> m_UsedRequestIds;
		std::uint64_t m_NextId = 1;
	};
}

#endif // _FURY_GPU_CAPTURE_CLIENT_H_
