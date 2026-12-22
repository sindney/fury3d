#ifndef _FURY_RHI_WEBGPU_SPIKE_H_
#define _FURY_RHI_WEBGPU_SPIKE_H_

namespace fury
{
	class PlatformWindow;
	int RunWebGPUSpike(PlatformWindow& window);
	int RunWebGPUBindingSpike(PlatformWindow& window, const char* artifactDirectory);
}

#endif
