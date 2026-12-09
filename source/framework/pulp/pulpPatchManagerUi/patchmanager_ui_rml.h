#pragma once

// The patch manager page: both trees, their search inputs, the list (and grid),
// the info panel and the status. Mirrors patchManagerRml::PatchManagerUiRml and
// the UI half of jucePluginEditorLib::patchManager::PatchManager (attach,
// group setup). Product specifics come in through Config and Host.

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "jucePluginEditorLib/patchmanager/types.h"
#include "jucePluginLib/patchmanager/uiInterface.h"
#include "jucePluginLib/patchdb/patchdbtypes.h"

#include <RmlUi/Core/Types.h>

#include "data_model.h"
#include "info.h"
#include "list_model.h"
#include "status.h"
#include "tree.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace Rml
{
	class Element;
	class Event;
}

namespace pulpPatchManagerUi
{
	std::string lowercase(const std::string& _s);

	class PatchManagerUiRml final : public pluginLib::patchManager::UiInterface
	{
	public:
		enum class LayoutType { List, Grid };

		// one menu entry; no label = separator, children = submenu
		struct MenuEntry
		{
			std::string label;
			std::function<void()> action;
			std::vector<MenuEntry> children;
			bool checked = false;
			bool enabled = true;
		};
		using Menu = std::vector<MenuEntry>;

		// the defaults of Host::showMenu and Host::editInPlace: an rml::Menu at the mouse position,
		// an rml::InplaceEditor over the element (what the upstream UI uses)
		static void openMenu(Menu&& _menu, const Rml::Event& _event);
		// the same menu at a point of _anyElement's document (context coordinates)
		static void openMenuAt(Menu&& _menu, Rml::Element* _anyElement, float _x, float _y);
		static void openInplaceEditor(Rml::Element* _element, const std::string& _initial, std::function<void(const std::string&)> _done);
		// a menu, colour picker or in-place editor of this module is open
		static bool overlayActive();
		// the default of Host::pickColor: the skin's colour picker template over the document;
		// `_done` runs on Confirm only
		static void openColorPicker(Rml::Element* _anyElement, const std::string& _templateFile, pluginLib::patchDB::Color _initial,
			std::function<void(pluginLib::patchDB::Color)> _done);

		struct Config
		{
			std::vector<GroupType> groupTypes;	// sources tree groups, in order
			std::vector<std::pair<pluginLib::patchDB::TagType, std::string>> tagGroups;	// extra tag groups of the tags tree
			std::string colorPickerTemplate = "tus_colorpicker.rml";	// the skin's "colorpicker" template file
		};

		// What only the host can do. Every default does nothing, so a host without, for example, a file
		// dialog leaves that entry inert rather than pretending.
		class Host
		{
		public:
			virtual ~Host() = default;
			virtual int getConfigInt(const std::string&, const int _default) const { return _default; }
			virtual void setConfigInt(const std::string&, int) {}
			virtual void showMenu(Menu&& _menu, const Rml::Event& _event) { openMenu(std::move(_menu), _event); }
			virtual void editInPlace(Rml::Element* _element, const std::string& _initial, std::function<void(const std::string&)> _done)
			{
				openInplaceEditor(_element, _initial, std::move(_done));
			}
			virtual void chooseFiles(const std::string& /*_title*/, bool /*_folders*/, std::function<void(const std::vector<std::string>&)>) {}
			virtual void confirm(const std::string& /*_title*/, const std::string& /*_message*/, std::function<void()>) {}
			virtual void revealFile(const std::string&) {}
			virtual void pickColor(Rml::Element* _anyElement, const std::string& _templateFile, const pluginLib::patchDB::Color _initial,
				std::function<void(pluginLib::patchDB::Color)> _done)
			{
				openColorPicker(_anyElement, _templateFile, _initial, std::move(_done));
			}
			virtual MenuEntry exportMenu(const std::string& _label, std::vector<pluginLib::patchDB::PatchPtr>) { return {_label, {}, {}, false, false}; }
			virtual void bringToFront() {}
			virtual void showErrors(const std::vector<std::string>&) {}
			// the product's name, as exported files are named after it
			virtual std::string productName() const { return {}; }
			// writes the patches of a drag that leaves the editor to a temporary .mid named _fileName
			virtual bool writeDragFile(const std::string& /*_fileName*/, const std::vector<pluginLib::patchDB::PatchPtr>&, std::string& /*_path*/) { return false; }
			// the text on the system clipboard ("Paste from Clipboard" reads patches from it), and writing it
			virtual std::string clipboardText() const { return {}; }
			virtual void setClipboardText(const std::string&) {}
			// the product's version, as its clipboard copies carry it ("2.2.26", 20226)
			virtual std::string productVersion() const { return {}; }
			virtual uint32_t productVersionNumber() const { return 0; }
			// a message with OK
			virtual void showMessage(const std::string& /*_title*/, const std::string& /*_message*/) {}
		};

		PatchManagerUiRml(pluginLib::patchManager::PatchManager& _db, Host& _host, Rml::Element* _root, DataModel& _dataModel, const Config& _config);
		~PatchManagerUiRml() override;

		// What jucePluginEditorLib's PatchManager::attachUi() does: register with the patch manager, show
		// everything the database has and the patch of the current part. Detaches in the destructor.
		void attach();

		// once per frame on the UI thread
		void tick(double _now);

		pluginLib::patchManager::PatchManager& getDB() const { return m_db; }
		DataModel& getDataModel() const { return m_dataModel; }

		// UiInterface
		void processDirty(const pluginLib::patchDB::Dirty& _dirty) override;
		void setSelectedPatch(const pluginLib::patchDB::PatchPtr& _patch) override;
		void setSelectedPatches(const std::set<pluginLib::patchDB::PatchPtr>& _patches) override;
		bool setSelectedPatches(const std::set<pluginLib::patchDB::PatchKey>& _patches) override;
		void setCustomSearch(pluginLib::patchDB::SearchHandle _sh) override;
		void bringToFront() override;
		pluginLib::patchDB::SearchHandle getSearchHandle(const pluginLib::patchDB::DataSource& _ds, bool _selectTreeItem) override;

		bool setSelectedDataSource(const pluginLib::patchDB::DataSourceNodePtr& _ds);
		bool createTag(GroupType _group, const std::string& _name);
		std::string getGroupName(GroupType _type) const;

		void addSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node);
		void removeSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node);
		void setSelectedItem(const Tree& _tree, const rml::TreeNodePtr& _node);
		void onSelectedItemsChanged();

		void setLayout(LayoutType _layout);
		LayoutType getLayout() const { return m_layout; }
		ListModel& getListModel();

		void setListStatus(uint32_t _selected, uint32_t _total);

		pluginLib::patchDB::Color getPatchColor(const pluginLib::patchDB::PatchPtr& _patch) const;
		static Rml::Colourb toRmlColor(pluginLib::patchDB::Color _color);

		Tree& getDatasourceTree() { return m_treeDS; }
		Tree& getTagsTree() { return m_treeTags; }

		// pass-through to the host
		int getConfigInt(const std::string& _key, const int _default) const { return m_host.getConfigInt(_key, _default); }
		void setConfigInt(const std::string& _key, const int _value) { m_host.setConfigInt(_key, _value); }
		void showMenu(Menu&& _menu, const Rml::Event& _event) { m_host.showMenu(std::move(_menu), _event); }
		void editInPlace(Rml::Element* _e, const std::string& _initial, std::function<void(const std::string&)> _done) { m_host.editInPlace(_e, _initial, std::move(_done)); }
		void chooseFiles(const std::string& _title, const bool _folders, std::function<void(const std::vector<std::string>&)> _done) { m_host.chooseFiles(_title, _folders, std::move(_done)); }
		void confirm(const std::string& _title, const std::string& _message, std::function<void()> _yes) { m_host.confirm(_title, _message, std::move(_yes)); }
		void revealFile(const std::string& _path) { m_host.revealFile(_path); }
		void pickColor(const pluginLib::patchDB::Color _c, std::function<void(pluginLib::patchDB::Color)> _done) { m_host.pickColor(m_root, m_colorPickerTemplate, _c, std::move(_done)); }
		MenuEntry exportMenu(const std::string& _label, std::vector<pluginLib::patchDB::PatchPtr> _patches) { return m_host.exportMenu(_label, std::move(_patches)); }
		std::string getProductName() const { return m_host.productName(); }
		// the patches on the system clipboard, read as the original reads them
		std::vector<pluginLib::patchDB::PatchPtr> getClipboardPatches() const;
		void setClipboardText(const std::string& _text) { m_host.setClipboardText(_text); }
		std::string getProductVersion() const { return m_host.productVersion(); }
		uint32_t getProductVersionNumber() const { return m_host.productVersionNumber(); }
		void showMessage(const std::string& _title, const std::string& _message) { m_host.showMessage(_title, _message); }
		bool writeDragFile(const std::string& _fileName, const std::vector<pluginLib::patchDB::PatchPtr>& _patches, std::string& _path) { return m_host.writeDragFile(_fileName, _patches, _path); }

		// a selected node is scrolled into view once it has a layout
		void scrollIntoViewAfterLayout(rml::TreeNode* _node);

	private:
		class SearchInput;

		pluginLib::patchManager::PatchManager& m_db;
		Host& m_host;
		DataModel& m_dataModel;
		Rml::Element* m_root = nullptr;
		std::string m_colorPickerTemplate;

		Tree m_treeDS;
		Tree m_treeTags;
		std::unique_ptr<ListModel> m_list;
		std::unique_ptr<ListModel> m_grid;

		std::vector<std::unique_ptr<SearchInput>> m_searchInputs;

		Status m_status;
		Info m_info;

		Rml::Element* m_rootLayoutList = nullptr;
		Rml::Element* m_rootLayoutGrid = nullptr;

		std::unordered_map<GroupType, std::string> m_customGroupNames;
		std::map<const Tree*, std::set<rml::TreeNodePtr>> m_selectedItems;

		LayoutType m_layout = LayoutType::List;
		bool m_attached = false;
		bool m_destroying = false;
		rml::TreeNode* m_scrollTarget = nullptr;
	};
}
