#include "rml_listener.h"

#include <map>
#include <mutex>
#include <vector>

namespace pulpPatchManagerUi::rml
{
	namespace
	{
		struct Pending { double due; std::function<void()> fn; };
		// never destroyed: pending calls may hold what the plug-in's static teardown frees first
		std::map<Delayed::Id, Pending>& pending() { static auto* p = new std::map<Delayed::Id, Pending>(); return *p; }
		double& lastNow() { static double now = 0.0; return now; }
		Delayed::Id& nextId() { static Delayed::Id id = 0; return id; }
		std::mutex& postedMutex() { static auto* m = new std::mutex(); return *m; }
		std::vector<std::function<void()>>& posted() { static auto* p = new std::vector<std::function<void()>>(); return *p; }
	}

	Delayed::Id Delayed::schedule(const double _seconds, std::function<void()> _fn)
	{
		const auto id = ++nextId();
		pending().emplace(id, Pending{lastNow() + _seconds, std::move(_fn)});
		return id;
	}

	void Delayed::cancel(const Id _id)
	{
		pending().erase(_id);
	}

	void Delayed::clear()
	{
		auto dropped = std::move(pending());
		pending().clear();
		std::vector<std::function<void()>> droppedPosts;
		{
			std::scoped_lock lock(postedMutex());
			droppedPosts.swap(posted());
		}
	}

	void Delayed::post(std::function<void()> _fn)
	{
		std::scoped_lock lock(postedMutex());
		posted().push_back(std::move(_fn));
	}

	void Delayed::tick(const double _now)
	{
		lastNow() = _now;
		std::vector<std::function<void()>> due;
		{
			std::scoped_lock lock(postedMutex());
			due.swap(posted());
		}
		for (auto it = pending().begin(); it != pending().end();)
		{
			if (it->second.due <= _now)
			{
				due.push_back(std::move(it->second.fn));
				it = pending().erase(it);
			}
			else
			{
				++it;
			}
		}
		for (auto& fn : due)
			fn();
	}
}
