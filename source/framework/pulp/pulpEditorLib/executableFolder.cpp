#include "executableFolder.h"

#include <filesystem>
#include <system_error>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace jucePluginEditorLib
{
	std::string executableFolder()
	{
#if defined(__APPLE__)
		char buf[4096];
		uint32_t size = sizeof(buf);
		if (_NSGetExecutablePath(buf, &size) != 0)
			return {};
		std::error_code ec;
		auto exe = std::filesystem::weakly_canonical(std::filesystem::path(buf), ec);
		if (ec)
			exe = std::filesystem::path(buf);
		for (auto p = exe; p.has_parent_path() && p != p.parent_path(); p = p.parent_path())
		{
			if (p.extension() == ".app")
				return p.parent_path().string();
		}
		return exe.parent_path().string();
#elif defined(_WIN32)
		wchar_t buf[32768];
		const DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
		if (n == 0 || n >= sizeof(buf) / sizeof(buf[0]))
			return {};
		const auto utf8 = std::filesystem::path(std::wstring(buf, n)).parent_path().u8string();
		return std::string(utf8.begin(), utf8.end());
#else
		std::error_code ec;
		return std::filesystem::read_symlink("/proc/self/exe", ec).parent_path().string();
#endif
	}
}
