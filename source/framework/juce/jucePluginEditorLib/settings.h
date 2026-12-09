#pragma once

#include "settingsCategories.h"

#include <memory>

namespace Rml
{
	class Element;
}

namespace jucePluginEditorLib
{
	class Editor;

	class Settings
	{
	public:
		Settings(Editor& _editor, Rml::Element* _root);
		~Settings();

		Editor& getEditor() const { return m_editor; }

		void setSelectedCategory(const SettingsCategory* _settingsCategory) const;

		static std::unique_ptr<Settings> createFromTemplate(Editor& _editor, const std::string& _templateName, Rml::Element* _parent);

		Rml::Element* createPageButton(const std::string& _title);
		Rml::Element* getPageParent() const;

	private:
		bool hasAdvancedOptions() const;
		void enableAdvancedOptions(bool _enable) const;

		Editor& m_editor;
		Rml::Element* m_root;
		Rml::Element* m_pageButtonTemplate = nullptr;

		SettingsCategories m_categories;

		// expires with the page: a posted call checks it before touching the page
		std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
	};
}
