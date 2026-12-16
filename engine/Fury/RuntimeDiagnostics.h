#ifndef _FURY_RUNTIME_DIAGNOSTICS_H_
#define _FURY_RUNTIME_DIAGNOSTICS_H_

#include <cstdint>
#include <string>
#include <vector>

#include "ConsoleManager.h"
#include "Macros.h"

namespace fury
{
	namespace Diagnostics
	{
		enum class StatValueKind
		{
			Integer,
			Bytes,
			Duration,
			Text,
			Unavailable
		};

		struct StatValue
		{
			StatValueKind kind = StatValueKind::Unavailable;
			std::uint64_t integer = 0;
			double number = 0.0;
			std::string text;

			static StatValue Integer(std::uint64_t value) { return {StatValueKind::Integer, value, 0.0, {}}; }
			static StatValue Bytes(std::uint64_t value) { return {StatValueKind::Bytes, value, 0.0, {}}; }
			static StatValue Duration(double seconds) { return {StatValueKind::Duration, 0, seconds, {}}; }
			static StatValue Text(std::string value) { return {StatValueKind::Text, 0, 0.0, std::move(value)}; }
			static StatValue Unavailable() { return {}; }
		};

		struct StatRow
		{
			std::string label;
			StatValue value;
		};

		using StatRows = std::vector<StatRow>;

		struct StatPanelSnapshot
		{
			std::string name;
			std::string title;
			float width = 0.0f;
			float height = 0.0f;
			StatRows rows;
		};

		FURY_API void EnsureRegistered();
		FURY_API ConsoleResult ToggleStat(const std::string& name);
		FURY_API bool IsStatOpen(const std::string& name);
		FURY_API std::vector<StatPanelSnapshot> SnapshotStats();
		FURY_API void SetGuiAvailable(bool available);
		FURY_API bool GuiAvailable();

		FURY_API void RenderStats(float originX, float originY, float width, float height, float scale);

		FURY_API std::string FormatBytes(std::uint64_t bytes);
		FURY_API std::string FormatDuration(double seconds);
		FURY_API std::string FormatStatValue(const StatValue& value);

		FURY_API ConsoleResult DumpMemory();
		FURY_API ConsoleResult DumpStreaming();
		FURY_API ConsoleResult DumpPak();
		FURY_API ConsoleResult DumpCluster();
	}
}

#endif // _FURY_RUNTIME_DIAGNOSTICS_H_
