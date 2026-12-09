// The Pulp build's half of jucePluginEditorLib::Editor (upstream pluginEditor.cpp has the rest; the framework
// build's half is pluginEditorJuce.cpp). Differences from the framework half:
// - no legacy JSON skin converter: genericUI::Editor::create already refuses a .json skin with the
//   "open it once in the original" text (pulpUiLib/editorPulp.cpp), so convertLegacySkin is not reached;
// - no debug screenshot (a framework debug-build key); the A/B harness captures the editor instead;
// - drag and drop temp files live in the system temp folder (std::filesystem::temp_directory_path).

#include "executableFolder.h"

#include "jucePluginEditorLib/pluginEditor.h"

#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <random>
#else
#include <unistd.h>
#endif


namespace jucePluginEditorLib
{
	void Editor::convertLegacySkin()
	{
		throw std::runtime_error("legacy JSON skin is not supported by this build; open it once in the original, which converts it to RML");
	}

	void Editor::saveDebugScreenshot()
	{
	}

	std::string Editor::getDefaultFileDialogFolder()
	{
		// the folder of the running application: for an app bundle the folder that holds the bundle
		return executableFolder();
	}

	std::string Editor::getTempFolder()
	{
		std::error_code ec;
		auto dir = std::filesystem::temp_directory_path(ec).string();
		while (dir.size() > 1 && dir.back() == '/')
			dir.pop_back();
		return dir;
	}

	std::string Editor::createTempFile(const std::string& _filename)
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const fs::path tempDir = getTempFolder();

		// a human-readable name first
		const auto named = tempDir / fs::u8path(_filename);
#ifdef _WIN32
		const auto writable = [](const fs::path& _p) { return ::_waccess(_p.c_str(), 2) == 0; };
#else
		const auto writable = [](const fs::path& _p) { return ::access(_p.c_str(), W_OK) == 0; };
#endif
		if (!ec && writable(tempDir) && (!fs::exists(named, ec) || writable(named)))
		{
			registerDragAndDropFile(named.string());
			return named.string();
		}

		// otherwise a unique name, removed when the editor goes
#ifdef _WIN32
		std::string pattern;
		{
			std::random_device rd;
			char token[16];
			std::snprintf(token, sizeof(token), "%08x", rd());
			pattern = (tempDir / (std::string("tus_") + token + "_" + _filename)).string();
		}
		int fd = -1;
		if (::_sopen_s(&fd, pattern.c_str(), _O_CREAT | _O_EXCL | _O_RDWR, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0)
			return named.string();
		::_close(fd);
#else
		std::string pattern = (tempDir / ("tus_XXXXXX_" + _filename)).string();
		const auto suffixLength = static_cast<int>(_filename.size() + 1);
		const int fd = ::mkstemps(pattern.data(), suffixLength);
		if (fd < 0)
			return named.string();
		::close(fd);
#endif
		const auto path = pattern;
		registerDragAndDropTempFile(std::shared_ptr<void>(new int(0), [path](void* _p)
		{
			std::remove(path.c_str());
			delete static_cast<int*>(_p);
		}));
		return path;
	}
}
