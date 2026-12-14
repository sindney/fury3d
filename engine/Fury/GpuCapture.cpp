#include "GpuCapture.h"

#include "Log.h"

namespace fury
{
	namespace GpuCapture
	{
		namespace
		{
			std::unique_ptr<GpuCaptureClient> s_Client;
			bool s_Initialized = false;
		}

		GpuCaptureClient* Client()
		{
			if (!s_Initialized)
			{
				s_Client = GpuCaptureClient::FromEnvironment();
				s_Initialized = true;
			}
			return s_Client.get();
		}

#if defined(FURY_UI_TEST_HOST)
		void SetClientForTesting(std::unique_ptr<GpuCaptureClient> client)
		{
			s_Client = std::move(client);
			s_Initialized = true;
		}
#endif

		void Poll()
		{
			auto* client = Client();
			if (!client) return;
			static std::string artifact;
			static std::string error;
			client->Poll();
			if (!client->LatestArtifact().empty() && client->LatestArtifact() != artifact)
			{
				artifact = client->LatestArtifact();
				FURYI << "GPU capture complete: " << artifact << "; open with `gpucapture.open`";
			}
			if (!client->LatestError().empty() && client->LatestError() != error)
			{
				error = client->LatestError();
				FURYE << "GPU capture failed: " << error;
			}
		}
	}
}
