#include "info.h"

#include "jucePluginLib/patchmanager/patchmanager.h"

#include <sstream>

namespace pulpPatchManagerUi
{
	Info::~Info()
	{
		if (m_searchHandle != pluginLib::patchDB::g_invalidSearchHandle)
			m_db.cancelSearch(m_searchHandle);
	}

	void Info::setPatch(const pluginLib::patchDB::PatchPtr& _patch)
	{
		if (!_patch)
		{
			clear();
			return;
		}

		// a search on the patch tells when it changes (tags, rename)
		if (_patch != m_patch)
		{
			m_db.cancelSearch(m_searchHandle);
			pluginLib::patchDB::SearchRequest req;
			req.patch = _patch;
			m_searchHandle = m_db.search(std::move(req));
			m_patch = _patch;
		}

		m_model.setPatchName(_patch->getName());
		m_model.setPatchDatasource(toText(_patch->source.lock()));
		m_model.setPatchCategories(toText(_patch->getTags().get(pluginLib::patchDB::TagType::Category)));
		m_model.setPatchTags(toText(_patch->getTags().get(pluginLib::patchDB::TagType::Tag)));
	}

	void Info::clear()
	{
		m_patch.reset();
		m_db.cancelSearch(m_searchHandle);
		m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;
		m_model.setPatchName({});
		m_model.setPatchDatasource({});
		m_model.setPatchCategories({});
		m_model.setPatchTags({});
	}

	std::string Info::toText(const pluginLib::patchDB::Tags& _tags)
	{
		std::stringstream ss;
		size_t i = 0;
		for (const auto& tag : _tags.getAdded())
		{
			if (i++)
				ss << ", ";
			ss << tag;
		}
		return ss.str();
	}

	std::string Info::toText(const pluginLib::patchDB::DataSourceNodePtr& _source)
	{
		if (!_source)
			return {};
		switch (_source->type)
		{
		case pluginLib::patchDB::SourceType::Rom:
		case pluginLib::patchDB::SourceType::Folder:
		case pluginLib::patchDB::SourceType::LocalStorage:
			return _source->name;
		case pluginLib::patchDB::SourceType::File:
			{
				const auto pos = _source->name.find_last_of("\\/");
				return pos != std::string::npos ? _source->name.substr(pos + 1) : _source->name;
			}
		default:
			return {};
		}
	}

	void Info::processDirty(const pluginLib::patchDB::Dirty& _dirty)
	{
		if (_dirty.searches.find(m_searchHandle) == _dirty.searches.end())
			return;
		setPatch(m_patch);
	}
}
