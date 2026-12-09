#pragma once

// The info panel: name, Source, Categories, Tags of the patch activated for the
// current part (spec 5). Mirrors patchManagerRml::Info.

#include "jucePluginLib/patchdb/patch.h"
#include "jucePluginLib/patchdb/patchdbtypes.h"

#include "data_model.h"

namespace pluginLib::patchManager
{
	class PatchManager;
}

namespace pulpPatchManagerUi
{
	class Info
	{
	public:
		Info(pluginLib::patchManager::PatchManager& _db, DataModel& _model) : m_db(_db), m_model(_model) {}
		~Info();

		void setPatch(const pluginLib::patchDB::PatchPtr& _patch);
		void clear();
		void processDirty(const pluginLib::patchDB::Dirty& _dirty);

		static std::string toText(const pluginLib::patchDB::Tags& _tags);
		static std::string toText(const pluginLib::patchDB::DataSourceNodePtr& _source);

	private:
		pluginLib::patchManager::PatchManager& m_db;
		DataModel& m_model;
		pluginLib::patchDB::PatchPtr m_patch;
		pluginLib::patchDB::SearchHandle m_searchHandle = pluginLib::patchDB::g_invalidSearchHandle;
	};
}
