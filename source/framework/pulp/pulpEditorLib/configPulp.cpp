#include "configPulp.h"

#include "configText.h"

#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

// XmlPropertiesFile is not in every Pulp checkout yet: the build defines GM_PULP_HAS_XML_PROPERTIES when it
// compiles one, and the header must be there too
#if defined(GM_PULP_HAS_XML_PROPERTIES) && GM_PULP_HAS_XML_PROPERTIES && defined(__has_include)
#if __has_include(<pulp/state/xml_properties_file.hpp>)
#include <pulp/state/xml_properties_file.hpp>
#define GM_PULP_XML_PROPERTIES_AVAILABLE 1
#endif
#endif
#ifndef GM_PULP_XML_PROPERTIES_AVAILABLE
#define GM_PULP_XML_PROPERTIES_AVAILABLE 0
#endif

namespace jucePluginEditorLib
{
	namespace
	{
		// name/value pairs in file order: XmlPropertiesFile, or memory when the build has none
		class Store
		{
		public:
			explicit Store(const std::string& _file)
			{
#if GM_PULP_XML_PROPERTIES_AVAILABLE
				if (_file.empty())
					return;	// memory only
				pulp::state::XmlPropertiesError err;
				if (auto f = pulp::state::XmlPropertiesFile::load(_file, &err))
					m_file.emplace(std::move(*f));
				// else fail closed: load() copied the file to .bak, and with no file to save to it is never overwritten
#else
				(void)_file;
#endif
			}

			const std::string* find(const std::string& _key) const
			{
				for (const auto& e : entries())
					if (e.first == _key)
						return &e.second;
				return nullptr;
			}

			const std::vector<std::pair<std::string, std::string>>& entries() const
			{
#if GM_PULP_XML_PROPERTIES_AVAILABLE
				if (m_file)
					return m_file->entries();
#endif
				return m_memory;
			}

			void set(const std::string& _key, const std::string& _value)
			{
#if GM_PULP_XML_PROPERTIES_AVAILABLE
				if (m_file)
				{
					m_file->set(_key, _value);
					return;
				}
#endif
				for (auto& e : m_memory)
				{
					if (e.first == _key)
					{
						e.second = _value;
						return;
					}
				}
				m_memory.emplace_back(_key, _value);
			}

			void remove(const std::string& _key)
			{
#if GM_PULP_XML_PROPERTIES_AVAILABLE
				if (m_file)
				{
					m_file->remove(_key);
					return;
				}
#endif
				std::erase_if(m_memory, [&](const auto& _e) { return _e.first == _key; });
			}

			bool save()
			{
#if GM_PULP_XML_PROPERTIES_AVAILABLE
				if (m_file)
				{
					// the folder may not exist yet (a test product's own folder, a fresh install)
					std::error_code ec;
					std::filesystem::create_directories(m_file->path().parent_path(), ec);
					return m_file->save();
				}
#endif
				return false;
			}

		private:
			std::vector<std::pair<std::string, std::string>> m_memory;
#if GM_PULP_XML_PROPERTIES_AVAILABLE
			std::optional<pulp::state::XmlPropertiesFile> m_file;
#endif
		};

		class ConfigPulp final : public Config
		{
		public:
			explicit ConfigPulp(const std::string& _file) : m_store(_file) {}

			std::string getValue(const std::string& _key, const std::string& _default) const override
			{
				const auto* v = m_store.find(_key);
				return v ? *v : _default;
			}

			bool getBoolValue(const std::string& _key, const bool _default) const override
			{
				const auto* v = m_store.find(_key);
				return v ? configText::readBool(*v) : _default;
			}

			int getIntValue(const std::string& _key, const int _default) const override
			{
				const auto* v = m_store.find(_key);
				return v ? configText::readInt(*v) : _default;
			}

			double getDoubleValue(const std::string& _key, const double _default) const override
			{
				const auto* v = m_store.find(_key);
				return v ? configText::readDouble(*v, _default) : _default;
			}

			bool containsKey(const std::string& _key) const override { return m_store.find(_key) != nullptr; }

			std::vector<std::string> getKeys() const override
			{
				std::vector<std::string> keys;
				for (const auto& e : m_store.entries())
					keys.push_back(e.first);
				return keys;
			}

			using Config::setValue;
			void setValue(const std::string& _key, const std::string& _value) override { m_store.set(_key, _value); }
			void setValue(const std::string& _key, const bool _value) override { m_store.set(_key, configText::write(_value)); }
			void setValue(const std::string& _key, const int _value) override { m_store.set(_key, configText::write(_value)); }
			void setValue(const std::string& _key, const double _value) override { m_store.set(_key, configText::write(_value)); }
			void removeValue(const std::string& _key) override { m_store.remove(_key); }

			bool saveIfNeeded() override { return m_store.save(); }

		private:
			Store m_store;
		};
	}

	std::unique_ptr<Config> createConfigPulp(const std::string& _file)
	{
		return std::make_unique<ConfigPulp>(_file);
	}
}
