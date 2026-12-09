#pragma once

#include "tags.h"

namespace baseLib::json
{
	class Value;
}

namespace pluginLib::patchDB
{
	struct PatchModifications
	{
		bool modifyTags(const TypedTags& _tags);
		void updateCache();

		baseLib::json::Value serialize() const;
		bool deserialize(const baseLib::json::Value& _var);

		bool empty() const;

		void write(baseLib::BinaryStream& _outStream) const;
		bool read(baseLib::BinaryStream& _binaryStream);

		std::weak_ptr<Patch> patch;
		TypedTags tags;
		std::string name;

		// cache
		TypedTags mergedTags;
	};
}
