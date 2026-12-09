// A document that loads with RmlUi warnings or errors reports them in a message box titled "Error loading
// RMLUI document", as the original does (juceRmlComponent's load path), not only on stderr. Headless
// MessageBox: the dialog is recorded, not shown. Control: a clean document records no dialog.

#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlInterfaces.h"
#include "pulpRmlInterfaces.h"

#include "juceUiLib/messageBox.h"

#import <AppKit/AppKit.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;
	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	class DirectoryProvider final : public juceRmlUi::DataProvider
	{
	public:
		explicit DirectoryProvider(const std::string& _dir)
		{
			for (const auto& e : std::filesystem::directory_iterator(_dir))
			{
				if (!e.is_regular_file())
					continue;
				std::ifstream f(e.path(), std::ios::binary);
				m_files[e.path().filename().string()] = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			}
		}
		const char* getResourceByFilename(const std::string& _name, uint32_t& _dataSize) override
		{
			const auto it = m_files.find(_name);
			if (it == m_files.end())
				return nullptr;
			_dataSize = static_cast<uint32_t>(it->second.size());
			return it->second.data();
		}
		std::vector<std::string> getAllFilenames() override
		{
			std::vector<std::string> names;
			for (const auto& [name, data] : m_files)
				names.push_back(name);
			return names;
		}
	private:
		std::map<std::string, std::string> m_files;
	};

	size_t loadErrorDialogs()
	{
		size_t n = 0;
		for (const auto& d : genericUI::MessageBox::getDialogs())
			n += d.header == "Error loading RMLUI document";
		return n;
	}

	size_t load(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider, const std::string& _root)
	{
		const auto before = loadErrorDialogs();
		juceRmlUi::RmlComponentConfig config;
		config.includeDefaultTemplates = false;
		auto c = std::make_unique<juceRmlUi::RmlComponent>(_interfaces, _provider, _root, 1.0f,
			[](juceRmlUi::RmlComponent&, Rml::Context&) {}, [](juceRmlUi::RmlComponent&, Rml::Context&) {}, config);
		const bool loaded = c->getDocument() != nullptr;
		c.reset();
		check(loaded, _root + " loads");
		return loadErrorDialogs() - before;
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc < 2)
		return 2;
	@autoreleasepool
	{
		[NSApplication sharedApplication];
		genericUI::MessageBox::setHeadless(true);
		DirectoryProvider provider(_argv[1]);
		auto interfaces = juceRmlUi::createRmlInterfaces(provider);

		const auto clean = load(*interfaces, provider, "component_box.rml");
		check(clean == 0, "control: a clean document shows no load-error message box");
		const auto warned = load(*interfaces, provider, "component_warn.rml");
		check(warned == 1, "a document with an RmlUi warning shows one \"Error loading RMLUI document\" message box (" + std::to_string(warned) + ")");
		for (const auto& d : genericUI::MessageBox::getDialogs())
			if (d.header == "Error loading RMLUI document")
				check(d.icon == genericUI::MessageBox::Icon::Warning && d.message.find("component_warn.rml") != std::string::npos,
					"it is a warning that names the document");
	}
	std::printf("%s (%d failures)\n", g_failures ? "FAIL" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
