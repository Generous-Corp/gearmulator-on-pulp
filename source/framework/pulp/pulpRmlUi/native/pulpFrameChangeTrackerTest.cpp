// Tests the frame change tracker: a frame that looks like the one on screen is dropped, a frame that differs is
// passed on in order, and a call that cannot wait puts the frame through. Each "dropped" check has a partner that
// changes one thing and must be passed on, so a tracker that never drops, or never passes, cannot pass.

#include "RmlUi/Core/Core.h"
#include "RmlUi/Core/CoreInstance.h"

#include "pulpFrameChangeTracker.h"

#include <cstdio>
#include <string>
#include <vector>

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	Rml::CoreInstance& core()
	{
		static Rml::CoreInstance instance;
		return instance;
	}

	// Records every call that reaches it, by name.
	class Recorder final : public Rml::RenderInterface
	{
	public:
		Recorder() : Rml::RenderInterface(core()) {}

		std::vector<std::string> calls;

		Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { calls.push_back("compile"); return ++m_next; }
		void RenderGeometry(Rml::CompiledGeometryHandle _g, Rml::Vector2f _t, Rml::TextureHandle) override { calls.push_back("draw" + std::to_string(_g) + "@" + std::to_string(static_cast<int>(_t.x))); }
		void ReleaseGeometry(Rml::CompiledGeometryHandle) override { calls.push_back("releaseGeometry"); }
		Rml::TextureHandle LoadTexture(Rml::Vector2i&, const Rml::String&) override { calls.push_back("load"); return ++m_next; }
		Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { calls.push_back("generate"); return ++m_next; }
		void ReleaseTexture(Rml::TextureHandle) override { calls.push_back("releaseTexture"); }
		void EnableScissorRegion(bool _e) override { calls.push_back(_e ? "scissorOn" : "scissorOff"); }
		void SetScissorRegion(Rml::Rectanglei) override { calls.push_back("scissor"); }
		Rml::LayerHandle PushLayer() override { calls.push_back("pushLayer"); return ++m_next; }
		void PopLayer() override { calls.push_back("popLayer"); }

	private:
		Rml::CompiledGeometryHandle m_next = 100;
	};

	// one frame of two draws; _x moves the second
	bool frame(juceRmlUi::FrameChangeTracker& _t, const float _x, const bool _force = false)
	{
		_t.beginFrame();
		_t.EnableScissorRegion(false);
		_t.RenderGeometry(1, {0, 0}, 0);
		_t.RenderGeometry(2, {_x, 0}, 0);
		return _t.endFrame(_force);
	}

	void testDropsAnUnchangedFrame()
	{
		Recorder target;
		juceRmlUi::FrameChangeTracker tracker(core(), target);
		check(frame(tracker, 5), "first frame: presented, nothing is on screen yet");
		check(target.calls.size() == 3 && target.calls[1] == "draw1@0" && target.calls[2] == "draw2@5", "first frame: its three commands passed on, in order");

		target.calls.clear();
		check(!frame(tracker, 5), "same frame again: dropped");
		check(target.calls.empty(), "same frame again: nothing reaches the renderer");
		check(tracker.pendingCommands() == 0, "same frame again: nothing left recorded");

		check(frame(tracker, 6), "control: the second draw moved by one point, presented");
		check(target.calls.size() == 3 && target.calls[2] == "draw2@6", "control: the changed frame reaches the renderer in order");

		target.calls.clear();
		check(!frame(tracker, 6), "after a change, the new frame is the one compared with");
		check(frame(tracker, 5), "control: going back to the earlier frame is a change");
	}

	void testForce()
	{
		Recorder target;
		juceRmlUi::FrameChangeTracker tracker(core(), target);
		frame(tracker, 1);
		target.calls.clear();
		check(frame(tracker, 1, true), "forced: an identical frame is still presented");
		check(target.calls.size() == 3, "forced: and its commands are passed on");
		check(!frame(tracker, 1), "forced frame is the one on screen: the next identical frame is dropped");

		tracker.forgetShown();
		target.calls.clear();
		check(frame(tracker, 1), "after forgetShown, an identical frame is presented (a new surface is blank)");
	}

	void testResourcesAndHandles()
	{
		Recorder target;
		juceRmlUi::FrameChangeTracker tracker(core(), target);
		frame(tracker, 1);
		target.calls.clear();

		// a resource made between frames (during layout) counts as a change, once
		Rml::Vector2i dims;
		tracker.LoadTexture(dims, "a.png");
		check(frame(tracker, 1), "a texture loaded since the last frame: the frame is presented");
		check(target.calls.size() == 4 && target.calls[0] == "load", "the load reached the renderer before the draws");
		check(!frame(tracker, 1), "and the next identical frame is dropped again");

		// a call that returns a handle inside a frame: the draws so far go first, the rest goes straight through
		target.calls.clear();
		tracker.beginFrame();
		tracker.RenderGeometry(1, {0, 0}, 0);
		tracker.PushLayer();
		tracker.RenderGeometry(2, {0, 0}, 0);
		tracker.PopLayer();
		check(tracker.endFrame(false), "a layer inside the frame: presented");
		check((target.calls == std::vector<std::string>{"draw1@0", "pushLayer", "draw2@0", "popLayer"}), "a layer inside the frame: order kept");
		check(frame(tracker, 1), "a frame that went through has nothing to compare with: the next one is presented too");
		check(!frame(tracker, 1), "and then identical frames are dropped again");

		target.calls.clear();
		tracker.ReleaseTexture(7);
		check(frame(tracker, 1), "a texture released since the last frame: presented");
	}

	void testScissorAndTransformAreCompared()
	{
		Recorder target;
		juceRmlUi::FrameChangeTracker tracker(core(), target);
		auto run = [&](const int _y1, const float _m)
		{
			tracker.beginFrame();
			tracker.SetScissorRegion(Rml::Rectanglei::FromPositionSize({0, 0}, {10, _y1}));
			Rml::Matrix4f m = Rml::Matrix4f::Identity();
			m[3][0] = _m;
			tracker.SetTransform(&m);
			tracker.RenderGeometry(1, {0, 0}, 0);
			tracker.SetTransform(nullptr);
			return tracker.endFrame(false);
		};
		run(10, 0);
		check(!run(10, 0), "scissor and transform alike: dropped");
		check(run(11, 0), "control: a scissor one pixel taller is presented");
		check(run(11, 1), "control: a transform moved by one is presented");
		check(!run(11, 1), "and identical again is dropped");
	}
}

int main()
{
	testDropsAnUnchangedFrame();
	testForce();
	testResourcesAndHandles();
	testScissorAndTransformAreCompared();
	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
