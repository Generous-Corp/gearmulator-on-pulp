#pragma once

// A lambda attached to an element as an event listener; it deletes itself when the
// element goes or the listener is removed. Mirrors juceRmlUi::EventListener::Add.

#include <functional>

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>

namespace pulpPatchManagerUi::rml
{
	class LambdaListener final : public Rml::EventListener
	{
	public:
		using Fn = std::function<void(Rml::Event&)>;

		static LambdaListener* add(Rml::Element* _element, const Rml::EventId _id, Fn _fn, const bool _capture = false)
		{
			auto* l = new LambdaListener(std::move(_fn));
			_element->AddEventListener(_id, l, _capture);
			return l;
		}

		void ProcessEvent(Rml::Event& _event) override
		{
			// the callable may remove this listener's element; run a copy
			const auto fn = m_fn;
			fn(_event);
		}

		void OnDetach(Rml::Element*) override { delete this; }

	private:
		explicit LambdaListener(Fn _fn) : m_fn(std::move(_fn)) {}
		Fn m_fn;
	};

	// Calls run from the UI module's tick: what juceRmlUi::DelayedCall does with a framework timer.
	class Delayed
	{
	public:
		using Id = uint64_t;
		static Id schedule(double _seconds, std::function<void()> _fn);
		static void cancel(Id _id);
		static void tick(double _now);
		static void clear();	// drops every pending call (the UI that scheduled them goes away)
		// from any thread: run _fn on the UI thread with the next tick (what the framework's MessageManager type's callAsync does)
		static void post(std::function<void()> _fn);
	};
}
