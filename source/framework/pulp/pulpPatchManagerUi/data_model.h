#pragma once

// The values the patch manager template binds (data-model "patchmanager"):
// patchName, patchDatasource, patchCategories, patchTags, status. Mirrors
// patchManagerRml::PatchManagerDataModel; the host binds these to its RmlUi
// data model and re-reads them whenever getGeneration() changes.

#include <cstdint>
#include <string>

namespace pulpPatchManagerUi
{
	class DataModel
	{
	public:
		void setStatus(const std::string& _v) { set(m_status, _v); }
		void setPatchName(const std::string& _v) { set(m_patchName, _v); }
		void setPatchDatasource(const std::string& _v) { set(m_patchDatasource, _v); }
		void setPatchCategories(const std::string& _v) { set(m_patchCategories, _v); }
		void setPatchTags(const std::string& _v) { set(m_patchTags, _v); }

		const std::string& getStatus() const { return m_status; }
		const std::string& getPatchName() const { return m_patchName; }
		const std::string& getPatchDatasource() const { return m_patchDatasource; }
		const std::string& getPatchCategories() const { return m_patchCategories; }
		const std::string& getPatchTags() const { return m_patchTags; }

		// the field by its template name, nullptr for an unknown one
		const std::string* get(const std::string& _field) const
		{
			if (_field == "status") return &m_status;
			if (_field == "patchName") return &m_patchName;
			if (_field == "patchDatasource") return &m_patchDatasource;
			if (_field == "patchCategories") return &m_patchCategories;
			if (_field == "patchTags") return &m_patchTags;
			return nullptr;
		}

		uint64_t getGeneration() const { return m_generation; }

	private:
		void set(std::string& _field, const std::string& _v)
		{
			if (_field == _v)
				return;
			_field = _v;
			++m_generation;
		}

		std::string m_status, m_patchName, m_patchDatasource, m_patchCategories, m_patchTags;
		uint64_t m_generation = 1;
	};
}
