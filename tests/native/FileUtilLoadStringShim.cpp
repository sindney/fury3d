#include "Fury/FileUtil.h"

#include <fstream>
#include <sstream>

namespace fury
{
	int g_FileUtilLoadStringCalls = 0;

	bool FileUtil::LoadString(const std::string &path, std::string &output)
	{
		++g_FileUtilLoadStringCalls;
		std::ifstream stream(path, std::ios::binary);
		if (!stream)
			return false;
		std::ostringstream ss;
		ss << stream.rdbuf();
		output = ss.str();
		return true;
	}
}
