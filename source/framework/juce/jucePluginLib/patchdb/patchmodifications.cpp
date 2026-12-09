#include "patchmodifications.h"

#include "patch.h"

#include "baseLib/json.h"

#include "baseLib/binarystream.h"

namespace pluginLib::patchDB
{
	bool PatchModifications::modifyTags(const TypedTags& _tags)
	{
		bool res = false;

		for (const auto& it : _tags.get())
		{
			const auto type = it.first;
			const auto& t = it.second;

			const auto p = patch.lock();

			for (const auto& tag : t.getAdded())
			{
				if (!p->tags.containsAdded(type, tag))
					res |= tags.add(type, tag);
				else if(tags.containsRemoved(type, tag))
					res |= tags.erase(type, tag);
			}

			for (const auto& tag : t.getRemoved())
			{
				if (p->tags.containsAdded(type, tag))
					res |= tags.addRemoved(type, tag);
				else if (tags.containsAdded(type, tag))
					res |= tags.erase(type, tag);
			}
		}

		if (!res)
			return false;

		updateCache();
		return true;
	}

	void PatchModifications::updateCache()
	{
		const auto p = patch.lock();
		if (!p)
		{
			mergedTags = tags;
			return;
		}

		mergedTags = p->tags;

		for (const auto& it : tags.get())
		{
			const auto& type = it.first;
			const auto & t = it.second;

			for (const auto& tag: t.getAdded())
				mergedTags.add(type, tag);

			for (const auto& tag : t.getRemoved())
				mergedTags.addRemoved(type, tag);
		}
	}

	baseLib::json::Value PatchModifications::serialize() const
	{
		auto o = baseLib::json::Value::makeObject();

		o.setProperty("tags", tags.serialize());

		if(!name.empty())
		{
			const auto p = patch.lock();
			if (!p || name != p->name)
				o.setProperty("name", name);
		}

		return o;
	}

	bool PatchModifications::deserialize(const baseLib::json::Value& _var)
	{
		name.clear();
		tags.clear();

		const auto n = _var["name"].toString();
		if (!n.empty())
			name = n;

		const auto& t = _var["tags"];

		if(t.isObject())
		{
			tags.deserialize(t);
		}

		return true;
	}

	bool PatchModifications::empty() const
	{
		return name.empty() && tags.empty();
	}

	void PatchModifications::write(baseLib::BinaryStream& _outStream) const
	{
		baseLib::ChunkWriter cw(_outStream, chunks::g_patchModification, 1);
		_outStream.write(name);
		tags.write(_outStream);
	}

	bool PatchModifications::read(baseLib::BinaryStream& _binaryStream)
	{
		auto in = _binaryStream.tryReadChunk(chunks::g_patchModification, 1);
		if(!in)
			return false;

		name = in.readString();

		if(!tags.read(in))
			return false;

		return true;
	}
}
