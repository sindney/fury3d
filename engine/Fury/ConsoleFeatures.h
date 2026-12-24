#ifndef _FURY_CONSOLE_FEATURES_H_
#define _FURY_CONSOLE_FEATURES_H_

#include <string>

#include "Macros.h"
#include "ConsoleManager.h"
#include "Pipeline.h"

namespace fury
{
	namespace ConsoleFeatures
	{
		FURY_API void EnsureRegistered();

		FURY_API bool SetHDR(bool value, std::string& error);
		FURY_API bool SetCascadedShadowMap(bool value, std::string& error);

		// Between begin and end, render-state setters skip the active
		// pipeline; end pushes the final state once.
		FURY_API void BeginRenderStateBatch();
		FURY_API void EndRenderStateBatch();
		FURY_API bool SetDebugSwitch(PipelineSwitch key, bool value);
		FURY_API bool GetDebugSwitch(PipelineSwitch key);
		FURY_API void SetEditorGrid(bool value);
		FURY_API bool GetEditorGrid();
		FURY_API void SetJointDebug(bool value);
		FURY_API bool GetJointDebug();

		// Bit per engine LogLevel (EROR, WARN, INFO, DBUG) shown by the editor log panel.
		FURY_API int LogFilterMask();
		FURY_API std::string LogFilterText(int mask);

		FURY_API void MarkStreamingOptionSource(const std::string& name, ConsoleSetBy source);

		FURY_API bool GIEnabled();
		FURY_API void SetGIEnabled(bool value);
		FURY_API bool GISkyOcclusion();
		FURY_API void SetGISkyOcclusion(bool value);
		FURY_API bool GISkyOcclusionOverride(bool& value);
		FURY_API int GIDebugMode();
		FURY_API void SetGIDebugMode(int value);
		FURY_API bool GIDebugModeOverride(int& value);
	}
}

#endif // _FURY_CONSOLE_FEATURES_H_
