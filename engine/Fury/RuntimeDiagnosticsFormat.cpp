#include "RuntimeDiagnostics.h"

#include <iomanip>
#include <locale>
#include <sstream>

namespace fury
{
	namespace Diagnostics
	{
		namespace
		{
			std::string Fixed(double value, int precision)
			{
				std::ostringstream stream;
				stream.imbue(std::locale::classic());
				stream << std::fixed << std::setprecision(precision) << value;
				return stream.str();
			}
		}

		std::string FormatBytes(std::uint64_t bytes)
		{
			constexpr double kKiB = 1024.0;
			constexpr double kMiB = kKiB * 1024.0;
			return bytes < static_cast<std::uint64_t>(kMiB) ?
				Fixed(static_cast<double>(bytes) / kKiB, 2) + " KiB" :
				Fixed(static_cast<double>(bytes) / kMiB, 2) + " MiB";
		}

		std::string FormatDuration(double seconds)
		{
			return seconds < 1.0 ? Fixed(seconds * 1000.0, 2) + " ms" : Fixed(seconds, 2) + " s";
		}

		std::string FormatStatValue(const StatValue& value)
		{
			switch (value.kind)
			{
			case StatValueKind::Integer: return std::to_string(value.integer);
			case StatValueKind::Bytes: return FormatBytes(value.integer);
			case StatValueKind::Duration: return FormatDuration(value.number);
			case StatValueKind::Text: return value.text;
			case StatValueKind::Unavailable: return "N/A";
			}
			return "N/A";
		}
	}
}
