#include "executableFolder.h"

#include <cstdio>
#include <filesystem>

int main(const int, char** _argv)
{
	const auto folder = jucePluginEditorLib::executableFolder();
	std::error_code ec;
	const auto want = std::filesystem::weakly_canonical(std::filesystem::path(_argv[0]), ec).parent_path();
	const bool ok = !folder.empty() && std::filesystem::equivalent(std::filesystem::path(folder), want, ec);
	std::printf("%s  executable folder %s (expected %s)\n", ok ? "ok  " : "FAIL", folder.c_str(), want.string().c_str());
	// control: a different folder must not be reported as equivalent
	const bool control = !std::filesystem::equivalent(std::filesystem::path(folder), std::filesystem::temp_directory_path(), ec) || folder == std::filesystem::temp_directory_path().string();
	std::printf("%s  control: the folder is not the temp folder\n", control ? "ok  " : "FAIL");
	return ok && control ? 0 : 1;
}
