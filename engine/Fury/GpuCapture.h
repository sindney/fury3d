#ifndef _FURY_GPU_CAPTURE_H_
#define _FURY_GPU_CAPTURE_H_

#include "GpuCaptureClient.h"

namespace fury
{
	namespace GpuCapture
	{
		FURY_API GpuCaptureClient* Client();
		FURY_API void Poll();
#if defined(FURY_UI_TEST_HOST)
		FURY_API void SetClientForTesting(std::unique_ptr<GpuCaptureClient> client);
#endif
	}
}

#endif // _FURY_GPU_CAPTURE_H_
