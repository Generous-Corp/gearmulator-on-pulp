#pragma once

// A tag of the tags tree (Categories, Tags, a custom group), or the Favourites
// tag. Mirrors patchManagerRml::TagNode and TagTreeElem.

#include "jucePluginEditorLib/patchmanager/types.h"
#include "jucePluginLib/patchdb/patchdbtypes.h"

#include "tree_node.h"

namespace pulpPatchManagerUi
{
	using GroupType = jucePluginEditorLib::patchManager::GroupType;

	struct TagNode : rml::TreeNode
	{
		TagNode(PatchManagerUiRml& _pm, rml::Tree& _tree, const GroupType _groupType, pluginLib::patchDB::Tag _tag)
			: TreeNode(_tree), m_patchManager(_pm), m_group(_groupType), m_tag(std::move(_tag))
		{
		}

		const auto& getGroup() const { return m_group; }
		const auto& getTag() const { return m_tag; }
		auto& getPatchManager() const { return m_patchManager; }
		const std::string& getName() const;	// "Uncategorized" for the empty tag

	private:
		PatchManagerUiRml& m_patchManager;
		GroupType m_group;
		pluginLib::patchDB::Tag m_tag;
	};

	class TagTreeElem : public TreeElem
	{
	public:
		explicit TagTreeElem(Tree& _tree) : TreeElem(_tree) {}

		void setNode(const rml::TreeNodePtr& _node) override;
		void onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _parentSearchRequest) override;
		void openContextMenu(const Rml::Event& _event) override;

		pluginLib::patchDB::Tag getTag() const;
		pluginLib::patchDB::TagType getTagType() const;
		pluginLib::patchDB::Color getColor() const;

		// patches dropped on a tag get it, or lose it with Shift
		bool canDropPatchList(const Rml::Event& _event, const Rml::Element* _source, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) const override;
		void dropPatches(const Rml::Event& _event, const PatchDragData* _data, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) override;
		static void modifyTags(const Rml::Event& _event, pluginLib::patchManager::PatchManager& _db, pluginLib::patchDB::TagType _type,
			const std::string& _tag, const std::vector<pluginLib::patchDB::PatchPtr>& _patches);
	};
}
