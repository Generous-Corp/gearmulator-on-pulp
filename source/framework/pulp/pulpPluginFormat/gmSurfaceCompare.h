#pragma once

// Compares a GmFormatProcessor's host surface with the measured surface of the original
// (a rows file), matched by AU id. Used by the adapter tests.

#include "gmFormatProcessor.h"

#include "jucePluginLib/parameter.h"

#include "baseLib/json.h"

#include <cstdio>
#include <map>
#include <vector>

namespace pulpPluginLib::test
{
	// rows that differ between the adapter's surface and the measured one, matched by AU id (the rows
	// file is not in host list order; the AU surface gate compares the order against the original's dump)
	inline size_t surfaceMismatches(const std::vector<pulpPluginLib::GmFormatProcessor::HostParameter>& _ours, const baseLib::json::Value& _rows, const bool _print)
	{
		const auto& rows = *_rows.getArray();
		std::map<uint32_t, const pulpPluginLib::GmFormatProcessor::HostParameter*> byId;
		for(const auto& o : _ours)
			byId[o.id] = &o;
		size_t bad = 0;
		if(byId.size() != _ours.size() || rows.size() != _ours.size())
		{
			++bad;
			if(_print)
				std::printf("  count: ours %zu (%zu distinct ids), original %zu\n", _ours.size(), byId.size(), rows.size());
		}
		for(size_t i = 0; i < rows.size(); ++i)
		{
			const auto& r = rows[i];
			const auto id = static_cast<uint32_t>(r["id"].toInt64());
			const auto it = byId.find(id);
			const auto* o = it == byId.end() ? nullptr : it->second;
			const bool same = o
				&& r["name"].toString() == o->parameter->getName()
				&& r["min"].toInt64() == o->minimum && r["max"].toInt64() == o->maximum
				&& r["default"].toInt64() == o->defaultValue
				&& r["is_discrete"].toBool() == o->discrete;
			if(!same)
			{
				++bad;
				if(_print && bad <= 10)
				{
					if(!o)
						std::printf("  id %u (%s): missing from ours\n", id, r["name"].toString().c_str());
					else
						std::printf("  id %u: original %s [%lld..%lld] def %lld disc %d; ours %s [%d..%d] def %d disc %d\n", id,
							r["name"].toString().c_str(), static_cast<long long>(r["min"].toInt64()), static_cast<long long>(r["max"].toInt64()),
							static_cast<long long>(r["default"].toInt64()), r["is_discrete"].toBool() ? 1 : 0,
							o->parameter->getName().c_str(), o->minimum, o->maximum, o->defaultValue, o->discrete ? 1 : 0);
				}
			}
		}
		return bad;
	}

}
