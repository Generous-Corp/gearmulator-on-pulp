#include "tree_node.h"

#include "patchmanager_ui_rml.h"
#include "tree.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <cstdio>

#include <RmlUi/Core/StringUtilities.h>

namespace pulpPatchManagerUi
{
	TreeElem::TreeElem(Tree& _tree) : m_treeRef(_tree)
	{
	}

	TreeElem::~TreeElem()
	{
		rml::DragSource::release();
		rml::DragTarget::release();
		if (m_elemAdd)
			m_elemAdd->RemoveEventListener(Rml::EventId::Click, &m_addListener);
		cancelSearch();
	}

	PatchManagerUiRml& TreeElem::getPatchManager() const
	{
		return m_treeRef.getPatchManager();
	}

	pluginLib::patchManager::PatchManager& TreeElem::getDB() const
	{
		return getPatchManager().getDB();
	}

	void TreeElem::cancelSearch()
	{
		if (m_searchHandle == pluginLib::patchDB::g_invalidSearchHandle)
			return;
		getDB().cancelSearch(m_searchHandle);
		m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;
	}

	void TreeElem::search(pluginLib::patchDB::SearchRequest&& _request)
	{
		cancelSearch();
		setCount(g_unknownCount);
		m_searchRequest = _request;
		m_searchHandle = getDB().search(std::move(_request));
	}

	void TreeElem::processSearchUpdated(const pluginLib::patchDB::Search& _search)
	{
		setCount(_search.getResultSize());
	}

	void TreeElem::setParentSearchRequest(const pluginLib::patchDB::SearchRequest& _parentSearch)
	{
		if (_parentSearch == m_parentSearchRequest)
			return;
		m_parentSearchRequest = _parentSearch;
		onParentSearchChanged(m_parentSearchRequest);
	}

	void TreeElem::setNode(const rml::TreeNodePtr& _node)
	{
		findChildren();
		ElemTreeNode::setNode(_node);
	}

	void TreeElem::findChildren()
	{
		auto* e = getElement();
		if (!e || m_elemName)
			return;

		m_elemName = rml::helper::findChild(e, "name");
		m_elemCount = rml::helper::findChild(e, "count");
		m_elemAdd = rml::helper::findChild(e, "add");

		if (m_elemCount)
		{
			m_countFormat = m_elemCount->GetAttribute<Rml::String>("countFormat", "");
			if (m_countFormat.empty())
				m_countFormat = " (%s)";
			m_countUnknown = m_elemCount->GetAttribute<Rml::String>("countUnknown", "");
			if (m_countUnknown.empty())
				m_countUnknown = " (?)";
		}

		if (m_elemAdd)
			m_elemAdd->AddEventListener(Rml::EventId::Click, &m_addListener);

		setName(m_name, true);
		setColor(m_color, true);
		setCount(m_count, true);
		setCanAdd(m_canAdd);
	}

	void TreeElem::setName(const std::string& _name, const bool _forceUpdate)
	{
		if (!_forceUpdate && m_name == _name)
			return;
		m_name = _name;
		rml::touchDom();
		if (m_elemName)
			m_elemName->SetInnerRML(Rml::StringUtilities::EncodeRml(_name));
	}

	void TreeElem::setColor(const uint32_t _color, const bool _forceUpdate)
	{
		if (!_forceUpdate && m_color == _color)
			return;
		m_color = _color;
		rml::touchDom();
		if (!m_elemName)
			return;
		if (m_color == pluginLib::patchDB::g_invalidColor)
			m_elemName->RemoveProperty(Rml::PropertyId::Color);
		else
			m_elemName->SetProperty(Rml::PropertyId::Color, Rml::Property(PatchManagerUiRml::toRmlColor(m_color), Rml::Unit::COLOUR));
	}

	void TreeElem::setCount(const size_t _count, const bool _forceUpdate)
	{
		if (!_forceUpdate && m_count == _count)
			return;

		m_count = _count;
		rml::touchDom();

		if (!m_elemCount)
			return;

		if (!m_countEnabled)
		{
			m_elemCount->SetInnerRML("");
			return;
		}

		if (m_count == g_unknownCount)
		{
			m_elemCount->SetInnerRML(Rml::StringUtilities::EncodeRml(m_countUnknown));
			return;
		}

		const auto count = std::to_string(m_count);
		char temp[64];
		(void)snprintf(temp, sizeof(temp) - 1, m_countFormat.c_str(), count.c_str());  // NOLINT(clang-diagnostic-format-nonliteral)
		m_elemCount->SetInnerRML(Rml::StringUtilities::EncodeRml(temp));
	}

	void TreeElem::setCountEnabled(const bool _enabled)
	{
		if (m_countEnabled == _enabled)
			return;
		m_countEnabled = _enabled;
		setCount(m_count, true);
	}

	void TreeElem::processDirty(const std::set<pluginLib::patchDB::SearchHandle>& _searches)
	{
		if (_searches.find(m_searchHandle) == _searches.end())
			return;
		if (const auto search = getDB().getSearch(m_searchHandle))
			processSearchUpdated(*search);
	}

	void TreeElem::onAttached()
	{
		rml::DragSource::init(getElement());
		rml::DragTarget::init(getElement());
		setAllowLocations(false, false);
	}

	std::unique_ptr<rml::DragData> TreeElem::createDragData()
	{
		return {};
	}

	bool TreeElem::canDrop(const Rml::Event& _event, const rml::DragSource* _source)
	{
		const auto patches = PatchDragData::patchesOf(_source);
		if (patches.empty())
			return rml::DragTarget::canDrop(_event, _source);
		return canDropPatchList(_event, _source->getSourceElement(), patches);
	}

	void TreeElem::drop(const Rml::Event& _event, const rml::DragSource* _source, const rml::DragData* _data)
	{
		const auto* data = PatchDragData::fromData(_data);
		if (!data || !data->hasPatches())
			return rml::DragTarget::drop(_event, _source, _data);
		dropPatches(_event, data, data->getPatchList());
	}

	void TreeElem::dropFiles(const Rml::Event& _event, const rml::FileDragData*, const std::vector<std::string>& _files)
	{
		const auto patches = getDB().loadPatchesFromFiles(_files);
		if (!patches.empty())
			dropPatches(_event, nullptr, patches);
	}

	void TreeElem::onAddPressed(Rml::Event& _event)
	{
		openContextMenu(_event);
	}

	void TreeElem::setCanAdd(const bool _enable, const std::string& _image)
	{
		m_canAdd = _enable;

		if (!m_elemAdd)
			return;

		if (_enable)
			m_elemAdd->RemoveProperty(Rml::PropertyId::Display);
		else
			m_elemAdd->SetProperty(Rml::PropertyId::Display, Rml::Property(Rml::Style::Display::None));

		if (!_image.empty())
			m_elemAdd->SetAttribute("src", _image);
	}
}
