#include "tag_tree_node.h"

#include "patchmanager_ui_rml.h"
#include "tree.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

namespace pulpPatchManagerUi
{
	using jucePluginEditorLib::patchManager::toTagType;

	const std::string& TagNode::getName() const
	{
		static const std::string uncategorized = "Uncategorized";
		return m_tag.empty() ? uncategorized : m_tag;
	}

	void TagTreeElem::setNode(const rml::TreeNodePtr& _node)
	{
		TreeElem::setNode(_node);

		const auto* tagItem = dynamic_cast<TagNode*>(_node.get());
		if (!tagItem)
			return;

		const auto& tag = tagItem->getTag();
		setName(tagItem->getName());

		const auto tagType = toTagType(tagItem->getGroup());

		if (!tag.empty())
			setColor(tagItem->getPatchManager().getDB().getTagColor(tagType, tag));

		// Favourites live in the sources tree, which has no parent search to follow
		if (tagType == pluginLib::patchDB::TagType::Favourites)
		{
			pluginLib::patchDB::SearchRequest sr;
			if (tag.empty())
				sr.noTagOfType.insert(tagType);
			else
				sr.tags.add(tagType, tag);
			search(std::move(sr));
		}
	}

	void TagTreeElem::onParentSearchChanged(const pluginLib::patchDB::SearchRequest& _parentSearchRequest)
	{
		TreeElem::onParentSearchChanged(_parentSearchRequest);

		const auto tagType = getTagType();
		if (tagType == pluginLib::patchDB::TagType::Invalid)
			return;

		auto sr = _parentSearchRequest;
		const auto tag = getTag();
		if (tag.empty())
			sr.noTagOfType.insert(tagType);
		else
			sr.tags.add(tagType, tag);

		search(std::move(sr));
	}

	void TagTreeElem::openContextMenu(const Rml::Event& _event)
	{
		// a tag menu needs exactly one selected node (spec 3)
		if (getTagType() == pluginLib::patchDB::TagType::Invalid || getTree()->getTree().getSelectedNodes().size() != 1)
			return;

		auto& pm = getPatchManager();
		auto& db = getDB();
		const auto type = getTagType();
		const auto tag = getTag();

		PatchManagerUiRml::Menu menu;

		const auto s = db.getSearch(getSearchHandle());
		if (s && !s->getResultSize())
			menu.push_back({"Remove", [&db, type, tag] { db.removeTag(type, tag); }});

		menu.push_back({"Set Color...", [this, &pm, &db, type, tag]
		{
			pm.pickColor(getColor(), [this, &db, type, tag](const pluginLib::patchDB::Color _c)
			{
				db.setTagColor(type, tag, _c);
				setColor(_c);
			});
		}});

		if (getColor() != pluginLib::patchDB::g_invalidColor)
		{
			menu.push_back({"Clear Color", [this, &db, type, tag]
			{
				db.setTagColor(type, tag, pluginLib::patchDB::g_invalidColor);
				setColor(getColor());
			}});
		}

		pm.showMenu(std::move(menu), _event);
	}

	pluginLib::patchDB::Tag TagTreeElem::getTag() const
	{
		const auto* t = dynamic_cast<TagNode*>(getNode().get());
		return t ? t->getTag() : pluginLib::patchDB::Tag{};
	}

	pluginLib::patchDB::TagType TagTreeElem::getTagType() const
	{
		const auto* t = dynamic_cast<TagNode*>(getNode().get());
		return t ? toTagType(t->getGroup()) : pluginLib::patchDB::TagType::Invalid;
	}

	pluginLib::patchDB::Color TagTreeElem::getColor() const
	{
		const auto* t = dynamic_cast<TagNode*>(getNode().get());
		if (!t)
			return pluginLib::patchDB::g_invalidColor;
		return t->getPatchManager().getDB().getTagColor(getTagType(), t->getTag());
	}

	bool TagTreeElem::canDropPatchList(const Rml::Event&, const Rml::Element*, const std::vector<pluginLib::patchDB::PatchPtr>& _patches) const
	{
		for (const auto& patch : _patches)
		{
			if (patch->source.expired())
				return false;
		}
		return hasSearch() && getTagType() != pluginLib::patchDB::TagType::Invalid && !getTag().empty();
	}

	void TagTreeElem::dropPatches(const Rml::Event& _event, const PatchDragData*, const std::vector<pluginLib::patchDB::PatchPtr>& _patches)
	{
		if (getTagType() == pluginLib::patchDB::TagType::Invalid || getTag().empty())
			return;
		modifyTags(_event, getDB(), getTagType(), getTag(), _patches);
	}

	void TagTreeElem::modifyTags(const Rml::Event& _event, pluginLib::patchManager::PatchManager& _db, const pluginLib::patchDB::TagType _type,
		const std::string& _tag, const std::vector<pluginLib::patchDB::PatchPtr>& _patches)
	{
		pluginLib::patchDB::TypedTags tags;
		if (rml::helper::isShiftKey(_event))
			tags.addRemoved(_type, _tag);
		else
			tags.add(_type, _tag);
		_db.modifyTags(_patches, tags);
	}
}
