#include <algorithm>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#else
#include <direct.h>
#include <windows.h>
#endif

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include "Fury/FileUtil.h"
#include "Fury/Log.h"

namespace fury
{
	std::string FileUtil::m_AbsPath = "";

	std::string FileUtil::GetAbsPath()
	{
		if (m_AbsPath.empty())
		{
			char cwdPath[1024];
#if defined(_WIN32)
			if (_getcwd(cwdPath, sizeof(cwdPath)) != nullptr)
#else
			if (getcwd(cwdPath, sizeof(cwdPath)) != nullptr)
#endif
				m_AbsPath = std::string(cwdPath) + '/';
			else
				FURYE << "getcwd failed; absolute path resolution may misbehave";
		}
		return m_AbsPath;
	}

	std::string FileUtil::GetAbsPath(const std::string& source, bool toForwardSlash)
	{
		std::string clone = source;
		if (toForwardSlash)
			std::replace(clone.begin(), clone.end(), '\\', '/');
		if (!clone.empty() && (clone[0] == '/' || clone[0] == '~' ||
			(clone.size() > 2 && clone[1] == ':' && (clone[2] == '/' || clone[2] == '\\'))))
			return clone;
		return GetAbsPath() + clone;
	}

	std::string FileUtil::GetExecutablePath()
	{
#if defined(__APPLE__)
		char buffer[1024];
		uint32_t size = sizeof(buffer);
		return _NSGetExecutablePath(buffer, &size) == 0 ? std::string(buffer) : std::string();
#elif defined(__linux__)
		char buffer[1024];
		ssize_t size = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
		if (size <= 0) return {};
		buffer[size] = '\0';
		return std::string(buffer);
#elif defined(_WIN32)
		char buffer[MAX_PATH];
		DWORD size = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
		return size == 0 ? std::string() : std::string(buffer, size);
#else
		return {};
#endif
	}

	std::string FileUtil::NormalizePath(const std::string& path)
	{
		std::string in = path;
		std::replace(in.begin(), in.end(), '\\', '/');
		std::vector<std::string> out;
		bool absolute = !in.empty() && in[0] == '/';
		size_t i = absolute ? 1 : 0;
		while (i <= in.size())
		{
			size_t next = in.find('/', i);
			if (next == std::string::npos)
				next = in.size();
			std::string segment = in.substr(i, next - i);
			if (segment.empty() || segment == ".")
			{
			}
			else if (segment == "..")
			{
				if (!out.empty())
					out.pop_back();
			}
			else
				out.push_back(segment);
			i = next + 1;
		}
		std::string result = absolute ? "/" : "";
		for (size_t k = 0; k < out.size(); ++k)
		{
			if (k > 0)
				result += '/';
			result += out[k];
		}
		return result;
	}

	std::string FileUtil::ToCanonicalAssetKey(const std::string& resolvedPath)
	{
		if (resolvedPath.empty())
			return "";
		std::string absolute = NormalizePath(GetAbsPath(resolvedPath, true));
		std::string root = NormalizePath(GetAbsPath());
		if (!root.empty() && root.back() != '/')
			root += '/';
		if (absolute.compare(0, root.size(), root) != 0)
			return "";
		return absolute.substr(root.size());
	}
}
