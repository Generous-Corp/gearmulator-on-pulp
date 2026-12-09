#pragma once

// A node of either patch manager tree: name, count, the "+" button, and the live
// search behind the count. Mirrors patchManagerRml::TreeElem.

#include <limits>
#include <string>

#include "jucePluginLib/patchdb/patchdbtypes.h"
#include "jucePluginLib/patchdb/search.h"

#include "patch_drag.h"
#include "rml_drag.h"
#include "rml_elem_tree.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	class PatchManagerUiRml;
	class Tree;

	class TreeElem : public rml::ElemTreeNode, public rml::DragSource, public rml::DragTarget
	{
	public:
		static constexpr size_t g_unknownCount = std::numeric_limits<size_t>::max();

		explicit TreeElem(Tree& _tree);
		~TreeElem() override;

		PatchManagerUiRml& getPatchManager() const;
		pluginLib::patchManager::PatchManager& getDB() const;
		Tree& getOwnerTree() const { return m_treeRef; }

		void cancelSearch();
		void search(pluginLib::patchDB::SearchRequest&& _request);

		virtual void processSearchUpdated(const pluginLib::patchDB::Search& _search);
		virtual void onParentSearchChanged(const pluginLib::patchDB::SearchRequest&) {}

		const pluginLib::patchDB::SearchRequest& getParentSearchRequest() const { return m_parentSearchRequest; }
		void setParentSearchRequest(const pluginLib::patchDB::SearchRequest& _parentSearch);

		const pluginLib::patchDB::SearchRequest& getSearchRequest() const { return m_searchRequest; }
		pluginLib::patchDB::SearchHandle getSearchHandle() const { return m_searchHandle; }
		bool hasSearch() const { return m_searchHandle != pluginLib::patchDB::g_invalidSearchHandle; }

		void setName(const std::string& _name, bool _forceUpdate = false);
		void setColor(uint32_t _color, bool _forceUpdate = false);
		void setCount(size_t _count, bool _forceUpdate = false);
		void setCountEnabled(bool _enabled);

		void setNode(const rml::TreeNodePtr& _node) override;

		void processDirty(const std::set<pluginLib::patchDB::SearchHandle>& _searches);

		virtual void onAddPressed(Rml::Event& _event);

		void setCanAdd(bool _enable, const std::string& _image = {});

		// drag and drop: a node is dropped on as a whole (no top/bottom), patches go to dropPatches, files
		// are loaded as patches first
		void onAttached() override;
		std::unique_ptr<rml::DragData> createDragData() override;
		bool canDrop(const Rml::Event& _event, const rml::DragSource* _source) override;
		void drop(const Rml::Event& _event, const rml::DragSource* _source, const rml::DragData* _data) override;
		void dropFiles(const Rml::Event& _event, const rml::FileDragData* _data, const std::vector<std::string>& _files) override;
		virtual bool canDropPatchList(const Rml::Event& /*_event*/, const Rml::Element* /*_source*/, const std::vector<pluginLib::patchDB::PatchPtr>& /*_patches*/) const { return false; }
		virtual void dropPatches(const Rml::Event& /*_event*/, const PatchDragData* /*_data*/, const std::vector<pluginLib::patchDB::PatchPtr>& /*_patches*/) {}

	private:
		class AddListener final : public Rml::EventListener
		{
		public:
			explicit AddListener(TreeElem& _owner) : m_owner(_owner) {}
			void ProcessEvent(Rml::Event& _event) override { m_owner.onAddPressed(_event); _event.StopPropagation(); }
		private:
			TreeElem& m_owner;
		};

		void findChildren();

		Tree& m_treeRef;

		pluginLib::patchDB::SearchRequest m_parentSearchRequest;
		pluginLib::patchDB::SearchRequest m_searchRequest;
		pluginLib::patchDB::SearchHandle m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;

		std::string m_name;
		uint32_t m_color = pluginLib::patchDB::g_invalidColor;
		size_t m_count = g_unknownCount;

		Rml::Element* m_elemName = nullptr;
		Rml::Element* m_elemCount = nullptr;
		Rml::Element* m_elemAdd = nullptr;
		AddListener m_addListener{*this};

		std::string m_countFormat;
		std::string m_countUnknown;

		bool m_countEnabled = true;
		bool m_canAdd = false;
	};
}
