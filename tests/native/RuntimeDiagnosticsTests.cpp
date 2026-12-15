#include "Fury/RenderMetrics.h"
#include "Fury/RuntimeDiagnostics.h"

#include <iostream>
#include <string>

namespace
{
	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)
}

int main()
{
	using namespace fury::Diagnostics;
	CHECK(FormatBytes(1536) == "1.50 KiB");
	CHECK(FormatBytes(3145728) == "3.00 MiB");
	CHECK(FormatBytes(0) == "0.00 KiB");
	CHECK(FormatDuration(0.016) == "16.00 ms");
	CHECK(FormatDuration(1.25) == "1.25 s");
	CHECK(FormatStatValue(StatValue::Integer(42)) == "42");
	CHECK(FormatStatValue(StatValue::Text("on")) == "on");
	CHECK(FormatStatValue(StatValue::Unavailable()) == "N/A");

	fury::RenderMetrics::SetGameFrameTime(0.016);
	fury::RenderMetrics::BeginFrame();
	fury::RenderMetrics::RecordDraw(6, 1, fury::RHIPrimitiveMode::TRIANGLES);
	fury::RenderMetrics::RecordDraw(4, 2, fury::RHIPrimitiveMode::LINES);
	fury::RenderMetrics::RecordPass();
	fury::RenderMetrics::RecordPass();
	fury::RenderMetrics::RecordIndirectDraw();
	fury::RenderMetrics::EndFrame(3.5);
	auto snapshot = fury::RenderMetrics::GetSnapshot();
	CHECK(snapshot.drawCalls == 3);
	CHECK(snapshot.primitives == 6);
	CHECK(snapshot.passes == 2);
	CHECK(!snapshot.primitivesComplete);
	CHECK(snapshot.gameFrameSeconds == 0.016);
	CHECK(snapshot.renderCpuMilliseconds == 3.5);
	fury::RenderMetrics::BeginFrame();
	fury::RenderMetrics::EndFrame(1.0);
	CHECK(fury::RenderMetrics::GetSnapshot().primitivesComplete);
	if (failures != 0) return 1;
	std::cout << "Runtime diagnostics formatting tests passed" << std::endl;
	return 0;
}
