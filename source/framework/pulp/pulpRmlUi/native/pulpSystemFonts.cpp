// Pulp counterpart of juceRmlUi/rmlSystemFonts.cpp: the same fallback font lists,
// files mapped with mmap instead of the framework's MemoryMappedFile type.

#include "juceRmlUi/rmlSystemFonts.h"

#include "pulpSystemFontsLists.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/Log.h"

namespace juceRmlUi::systemFonts
{
	namespace
	{
		using Group = std::vector<std::filesystem::path>;

		std::vector<Group> candidateGroups()
		{
#ifdef __APPLE__
			const std::filesystem::path fonts("/System/Library/Fonts");
			return {
				// Hiragino Sans W3: Japanese first, so Japanese names get Japanese glyphs
				{fonts / "\xe3\x83\x92\xe3\x83\xa9\xe3\x82\xae\xe3\x83\x8e\xe8\xa7\x92\xe3\x82\xb4\xe3\x82\xb7\xe3\x83\x83\xe3\x82\xaf W3.ttc"},
				{fonts / "Hiragino Sans GB.ttc", fonts / "STHeiti Light.ttc"},
				{fonts / "AppleSDGothicNeo.ttc"},
				{fonts / "Supplemental/Arial Unicode.ttf", std::filesystem::path("/Library/Fonts/Arial Unicode.ttf")},
			};
#elif defined(_WIN32)
			const char* root = std::getenv("SystemRoot");
			if (!root)
				root = std::getenv("WINDIR");
			return pulpFonts::windowsGroups(std::filesystem::path(root ? root : "C:\\Windows") / "Fonts");
#else
			// Distributions keep fonts in different places, so they are looked up by file name.
			std::vector<std::filesystem::path> roots{"/usr/share/fonts", "/usr/local/share/fonts"};
			if (const char* home = std::getenv("HOME"); home && *home)
			{
				roots.push_back(std::filesystem::path(home) / ".local/share/fonts");
				roots.push_back(std::filesystem::path(home) / ".fonts");
			}
			if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
				roots.push_back(std::filesystem::path(xdg) / "fonts");
			return pulpFonts::linuxGroups(pulpFonts::scanInstalledFonts(roots));
#endif
		}

#ifdef _WIN32
		// read into memory: a face file is a few to a few tens of MB, shared by every instance that loads it
		struct MappedFile
		{
			std::vector<char> bytes;
			void* data = nullptr;
			size_t size = 0;
		};
#else
		struct MappedFile
		{
			void* data = nullptr;
			size_t size = 0;
			~MappedFile()
			{
				if (data)
					munmap(data, size);
			}
		};
#endif

		std::shared_ptr<const MappedFile> mapFile(const std::string& _path)
		{
			static std::mutex mutex;
			static std::map<std::string, std::weak_ptr<const MappedFile>> files;

			const std::lock_guard lock(mutex);
			auto file = files[_path].lock();
			if (file)
				return file;

			auto mapped = std::make_shared<MappedFile>();
#ifdef _WIN32
			std::ifstream in(std::filesystem::u8path(_path), std::ios::binary | std::ios::ate);
			if (!in)
				return nullptr;
			const auto len = static_cast<std::streamsize>(in.tellg());
			if (len > 0)
			{
				mapped->bytes.resize(static_cast<size_t>(len));
				in.seekg(0);
				if (in.read(mapped->bytes.data(), len))
				{
					mapped->data = mapped->bytes.data();
					mapped->size = mapped->bytes.size();
				}
			}
#else
			const int fd = open(_path.c_str(), O_RDONLY);
			if (fd < 0)
				return nullptr;
			struct stat st{};
			if (fstat(fd, &st) == 0 && st.st_size > 0)
			{
				void* p = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
				if (p != MAP_FAILED)
				{
					mapped->data = p;
					mapped->size = static_cast<size_t>(st.st_size);
				}
			}
			close(fd);
#endif
			if (!mapped->data)
				return nullptr;
			files[_path] = mapped;
			return mapped;
		}
	}

	std::vector<std::string> findFallbackFontFiles()
	{
		static const std::vector<std::string> files = []
		{
			std::vector<std::string> result;
			for (const auto& group : candidateGroups())
			{
				for (const auto& file : group)
				{
					std::error_code ec;
					if (!std::filesystem::is_regular_file(file, ec))
						continue;
					result.push_back(file.string());
					break;
				}
			}
			return result;
		}();
		return files;
	}

	std::vector<std::shared_ptr<const void>> loadFallbackFaces(Rml::CoreInstance& _coreInstance)
	{
		std::vector<std::shared_ptr<const void>> handles;
		for (const auto& path : findFallbackFontFiles())
		{
			auto file = mapFile(path);
			if (!file)
				continue;
			Rml::Log::Message(Rml::Log::LT_INFO, "Loading fallback font face from %s", path.c_str());
			const Rml::Span<const Rml::byte> data(static_cast<const Rml::byte*>(file->data), file->size);
			if (Rml::LoadFontFace(_coreInstance, data, {}, Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Auto, true, 0))
				handles.push_back(std::move(file));
		}
		return handles;
	}
}
