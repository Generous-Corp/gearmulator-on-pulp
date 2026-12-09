// The Lua API rows of the conformance spec (lua-skin-conformance-spec.md 4.3: LUA-params-*, LUA-skinvars-*)
// on Nodal's processor and editor, unchanged, in the Pulp editor window, headless, with its data under a
// temporary TUS_DATA_FOLDER. Lua reaches the editor the way it does in real use: through a user skin. The
// test exports Nodal's built-in skin, adds a <script src> for lua_api_probe.lua to its root document and
// loads it; it then runs Lua in the editor's own state (the lane's hardened state) through
// Interpreter::DoString, the timeout-guarded path skin scripts use, and compares every answer with the
// processor's own values. Each row has a control that has to read the other way.
//
//   params   get/getText/set/getInfo with an explicit part and "current"; onChange/removeListener with
//            the upstream argument shape and current-part rebinding; getCurrentPart/onPartChanged
//   skinvars set/get/remove/onChange/removeListener; instance and global scopes; the instance scope in the
//            plugin state, the global scope through the config into a second processor; a long key and
//            value
//   midi     onNoteOn/onNoteOff/removeListener, velocity 0 as note off
//   timeouts a runaway Lua callback of each kind, in a child process the test stops at a bound
//
// Usage: pulpLuaApiTest <directory of lua_api_probe.lua>
//        pulpLuaApiTest --callback-child <directory> param|part|skinvar|midi   (internal)
// Exit 0 when every row passes, 77 when a row had to skip; each check prints ok/FAIL/SKIP.

#include "editorWindowPulp.h"
#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginEditor.h"
#include "jucePluginEditorLib/pluginEditorState.h"
#include "jucePluginEditorLib/pluginProcessor.h"

#include "jucePluginLib/controller.h"
#include "jucePluginLib/parameter.h"
#include "jucePluginLib/skinVariables.h"

#include "juceRmlUi/juceRmlComponent.h"
#include "synthLib/midiTypes.h"
#include "juceRmlUi/rmlInterfaces.h"

#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Lua/IncludeLua.h"
#include "RmlUi/Lua/Interpreter.h"

#include <pulp/platform/alert.hpp>

#include <CoreFoundation/CoreFoundation.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	namespace fs = std::filesystem;
	using namespace jucePluginEditorLib;
	using Scope = pluginLib::SkinVariables::Scope;

	int g_failures = 0;
	int g_skipped = 0;
	std::string g_lockedRegion;	// the region the lock rows lock, see testLockedRegion

	void skip(const std::string& _what)
	{
		std::printf("SKIP %s\n", _what.c_str());
		std::fflush(stdout);
		++g_skipped;
	}

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	double now()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	// runs the main thread's queue (the editor's main-thread posts land there) until _done or _seconds
	void pump(const std::function<bool()>& _done, const double _seconds = 2.0)
	{
		const double end = now() + _seconds;
		while (now() < end && !(_done && _done()))
			CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.02, true);
	}

	// the test presenter, through the test guard's helper: OK on every alert except the device start error,
	// whose OK reveals the ROM folder (the guard would stop the test there)
	std::unique_ptr<genericUI::pulpMessageBox::TestDialogs> installPresenter()
	{
		return std::make_unique<genericUI::pulpMessageBox::TestDialogs>([](const pulp::platform::AlertRequest& _r, const pulp::platform::AlertButtonPlan&, std::function<void(long)> _respond)
		{
			std::printf("     alert: %s | %s\n", _r.title.c_str(), _r.message.substr(0, 160).c_str());
			if (_r.title == "Device Initialization failed")
				return;
			_respond(0);
		});
	}

	fs::path makeDataFolder()
	{
		const auto root = fs::temp_directory_path() / ("pulpLuaApiTest-" + std::to_string(::getpid()));
		fs::create_directories(root);
		setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
		// the settings file is the test product's own (NodalRed2x.pulp) or, in a build that shares the original's
		// settings (GM_PULP_SHARE_ORIGINAL_SETTINGS), the original's folder: seed both
		for (const char* suffix : {".pulp", ""})
		{
			auto seed = createConfigPulp((root / "The Usual Suspects" / (std::string("NodalRed2x") + suffix) / "config" / "NodalRed2x.xml").string());
			seed->setValue("disclaimerSeen", true);
			seed->saveIfNeeded();
		}
		return root;
	}

	std::string readFile(const fs::path& _p)
	{
		std::ifstream in(_p, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	// ---- the editor's Lua state

	lua_State* luaOf(PluginEditorState& _state)
	{
		auto* editor = _state.getEditor();
		auto* component = editor ? editor->getRmlComponent() : nullptr;
		return component ? component->getInterfaces().getCoreInstance().lua_state : nullptr;
	}

	// runs a chunk as a skin script runs, under the interfaces' lock
	bool run(PluginEditorState& _state, const std::string& _code)
	{
		auto* component = _state.getEditor()->getRmlComponent();
		juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
		return Rml::Lua::Interpreter::DoString(luaOf(_state), _code, "luaApiTest");
	}

	// a global as text: strings as they are, integers as decimals, booleans true/false, nil as <nil>
	std::string luaValue(lua_State* _L, const std::string& _expr)
	{
		const std::string code = "return " + _expr;
		if (luaL_loadstring(_L, code.c_str()) != LUA_OK || lua_pcall(_L, 0, 1, 0) != LUA_OK)
		{
			std::string e = lua_tostring(_L, -1) ? lua_tostring(_L, -1) : "?";
			lua_pop(_L, 1);
			return "<error: " + e + ">";
		}
		std::string r;
		switch (lua_type(_L, -1))
		{
		case LUA_TNIL: r = "<nil>"; break;
		case LUA_TBOOLEAN: r = lua_toboolean(_L, -1) ? "true" : "false"; break;
		case LUA_TNUMBER:
			r = lua_isinteger(_L, -1) ? std::to_string(lua_tointeger(_L, -1)) : std::to_string(lua_tonumber(_L, -1));
			break;
		case LUA_TSTRING: r = lua_tostring(_L, -1); break;
		default: r = std::string("<") + luaL_typename(_L, -1) + ">";
		}
		lua_pop(_L, 1);
		return r;
	}

	std::string str(const long long _v) { return std::to_string(_v); }

	// ---- the user skin that carries the probe script

	Skin makeProbeSkin(Processor& _processor, PluginEditorState& _state, const fs::path& _probeDir)
	{
		const auto builtIn = _state.getCurrentSkin();
		const auto folder = fs::path(_state.getUserSkinFolder()) / "luaprobe";
		fs::create_directories(folder);
		for (const auto& f : builtIn.files)
		{
			const auto r = _processor.findResource(f);
			if (r)
				std::ofstream(folder / f, std::ios::binary).write(r->first, static_cast<std::streamsize>(r->second));
		}
		auto rml = readFile(folder / builtIn.filename);
		const auto head = rml.find("<head>");
		if (head != std::string::npos)
			rml.insert(head + 6, "\n<script src=\"lua_api_probe.lua\"/>");
		std::ofstream(folder / builtIn.filename, std::ios::binary) << rml;
		fs::copy_file(_probeDir / "lua_api_probe.lua", folder / "lua_api_probe.lua", fs::copy_options::overwrite_existing);

		Skin s;
		s.displayName = PluginEditorState::createSkinDisplayName(builtIn.filename);
		s.filename = builtIn.filename;
		s.folder = folder.string() + "/";
		return s;
	}

	// ---- the parameter the rows use: per part, a range of several values, not bool

	pluginLib::Parameter* pickParameter(pluginLib::Controller& _c, std::string& _name, pluginLib::Parameter*& _other)
	{
		pluginLib::Parameter* found = nullptr;
		_other = nullptr;
		for (const auto& [index, list] : _c.getExposedParameters())
		{
			if (list.empty())
				continue;
			auto* p = list.front();
			const auto& d = p->getDescription();
			const auto span = d.range.getEnd() - d.range.getStart();
			if (d.name.empty() || d.isBool || span < 8)
				continue;
			auto* p0 = _c.getParameter(d.name, 0);
			auto* p1 = _c.getParameter(d.name, 1);
			if (!p0 || !p1 || p0 == p1)
				continue;
			if (!found)
			{
				found = p0;
				_name = d.name;
			}
			else if (!_other)
			{
				_other = p0;
				break;
			}
		}
		return found;
	}

	// ---- LUA-params

	void testParams(Processor& _processor, PluginEditorState& _state)
	{
		auto& c = _processor.getController();
		auto* L = luaOf(_state);
		std::string name;
		pluginLib::Parameter* other = nullptr;
		auto* p0 = pickParameter(c, name, other);
		check(p0 && other, "params: a per-part parameter with a range to test on: " + name);
		if (!p0 || !other)
			return;
		auto* p1 = c.getParameter(name, 1);
		const auto& desc = p0->getDescription();
		const int lo = desc.range.getStart();
		const int a = lo + 1, b = lo + 3;
		p0->setUnnormalizedValue(a, pluginLib::Parameter::Origin::HostAutomation);
		p1->setUnnormalizedValue(b, pluginLib::Parameter::Origin::HostAutomation);
		c.setCurrentPart(0);
		pump({}, 0.2);
		lua_pushstring(L, name.c_str());
		lua_setglobal(L, "P");

		// get / getText
		run(_state, "r = { get0 = params.get(P, 0), get1 = params.get(P, 1), getCur = params.get(P, 'current'), getDef = params.get(P),"
			" text0 = params.getText(P, 0), text1 = params.getText(P, 1), textCur = params.getText(P, 'current') }");
		check(luaValue(L, "r.get0") == str(a) && luaValue(L, "r.get1") == str(b),
			"LUA-params-get: explicit parts equal the processor (part 0 " + luaValue(L, "r.get0") + " = " + str(a) + ", part 1 " + luaValue(L, "r.get1") + " = " + str(b) + ")");
		check(luaValue(L, "r.getCur") == str(a) && luaValue(L, "r.getDef") == str(a), "LUA-params-get: 'current' and no part answer the current part (0)");
		check(luaValue(L, "r.text0") == p0->getCurrentValueText() && luaValue(L, "r.text1") == p1->getCurrentValueText() && luaValue(L, "r.textCur") == p0->getCurrentValueText(),
			"LUA-params-getText: equals the processor's value text ('" + luaValue(L, "r.text0") + "', '" + luaValue(L, "r.text1") + "')");
		check(luaValue(L, "r.get1") != str(a) && luaValue(L, "r.text1") != p0->getCurrentValueText(), "LUA-params-get control: part 1's answer differs from part 0's value");
		c.setCurrentPart(1);
		pump({}, 0.2);
		run(_state, "r.getCur1 = params.get(P, 'current'); r.textCur1 = params.getText(P)");
		check(luaValue(L, "r.getCur1") == str(b) && luaValue(L, "r.textCur1") == p1->getCurrentValueText(), "LUA-params-get: after the current part changes to 1, 'current' answers part 1");

		// set
		const int cv = lo + 5, dv = lo + 6;
		run(_state, "params.set(P, " + str(cv) + ", 0)");
		check(p0->getUnnormalizedValue() == cv && p1->getUnnormalizedValue() == b, "LUA-params-set: an explicit part writes that part only (" + str(p0->getUnnormalizedValue()) + ")");
		run(_state, "params.set(P, " + str(dv) + ", 'current')");
		check(p1->getUnnormalizedValue() == dv && p0->getUnnormalizedValue() == cv, "LUA-params-set: 'current' writes the current part (1) only");
		run(_state, "params.set(P, " + str(lo + 7) + ")");
		check(p1->getUnnormalizedValue() == lo + 7, "LUA-params-set: no part writes the current part");

		// getInfo
		run(_state, "i = params.getInfo(P)");
		const auto& od = other->getDescription();
		const auto infoMatches = [&](const pluginLib::Description& _d)
		{
			return luaValue(L, "i.min") == str(_d.range.getStart()) && luaValue(L, "i.max") == str(_d.range.getEnd())
				&& luaValue(L, "i.name") == _d.name && luaValue(L, "i.displayName") == _d.displayName
				&& luaValue(L, "i.defaultValue") == str(_d.defaultValue)
				&& luaValue(L, "i.isBool") == (_d.isBool ? "true" : "false") && luaValue(L, "i.isBipolar") == (_d.isBipolar ? "true" : "false");
		};
		check(infoMatches(desc), "LUA-params-getInfo: min, max, name, displayName, defaultValue, isBool, isBipolar equal the description (" +
			luaValue(L, "i.min") + ".." + luaValue(L, "i.max") + ", '" + luaValue(L, "i.displayName") + "')");
		check(!infoMatches(od), "LUA-params-getInfo control: compared with another parameter's description (" + od.name + ") it differs");

		// unknown parameter: a Lua error a script can catch
		run(_state, "u = {} for _, f in ipairs({'get', 'getText', 'set', 'getInfo', 'onChange'}) do"
			" local ok, err = pcall(params[f], 'NoSuchParameterXyz', f == 'onChange' and function() end or 1)"
			" u[f] = (not ok) and tostring(err):find(\"Parameter 'NoSuchParameterXyz' not found\", 1, true) ~= nil end"
			" u.known = pcall(params.get, P)");
		bool allCaught = true;
		for (const char* f : {"get", "getText", "set", "getInfo", "onChange"})
			allCaught &= luaValue(L, std::string("u.") + f) == "true";
		check(allCaught, "LUA-params unknown parameter: get, getText, set, getInfo and onChange raise a Lua error a pcall catches, naming it");
		check(luaValue(L, "u.known") == "true", "LUA-params unknown parameter control: the same pcall on a known parameter succeeds");
		check(_state.getEditor() != nullptr, "LUA-params: the editor is still there after the errors");

		// ---- onChange / removeListener
		c.setCurrentPart(0);
		pump({}, 0.2);
		const auto calls = [&] { return std::atoi(luaValue(L, "#paramCalls").c_str()); };
		run(_state, "paramCalls = {}; id0 = params.onChange(P, onParam, 0)");
		const int e = lo + 2;
		p0->setUnnormalizedValue(e, pluginLib::Parameter::Origin::HostAutomation);
		pump([&] { return calls() >= 1; });
		check(calls() == 1 && luaValue(L, "paramCalls[1].value") == str(e) && luaValue(L, "paramCalls[1].valueType") == "integer"
			&& luaValue(L, "paramCalls[1].text") == p0->getCurrentValueText() && luaValue(L, "paramCalls[1].textType") == "string",
			"LUA-params-onChange: a host change calls back once with (integer value, value text) (" + luaValue(L, "#paramCalls") + " call(s), " +
			luaValue(L, "paramCalls[1] and paramCalls[1].value") + ", '" + luaValue(L, "paramCalls[1] and paramCalls[1].text") + "')");
		p1->setUnnormalizedValue(lo + 4, pluginLib::Parameter::Origin::HostAutomation);
		pump({}, 0.3);
		check(calls() == 1, "LUA-params-onChange control: a change on part 1 does not call a part 0 listener");
		run(_state, "params.removeListener(id0)");
		p0->setUnnormalizedValue(lo + 1, pluginLib::Parameter::Origin::HostAutomation);
		pump({}, 0.3);
		check(calls() == 1, "LUA-params-removeListener: after removal a change calls nothing");

		// current-part rebinding
		run(_state, "paramCalls = {}; idc = params.onChange(P, onParam, 'current')");
		p0->setUnnormalizedValue(lo + 2, pluginLib::Parameter::Origin::HostAutomation);
		pump([&] { return calls() >= 1; });
		check(calls() == 1 && luaValue(L, "paramCalls[1].value") == str(lo + 2), "LUA-params-onChange 'current': a change on the current part (0) calls back");
		p1->setUnnormalizedValue(lo + 6, pluginLib::Parameter::Origin::HostAutomation);
		pump({}, 0.2);
		c.setCurrentPart(1);
		pump([&] { return calls() >= 2; });
		check(calls() == 2 && luaValue(L, "paramCalls[2].value") == str(lo + 6), "LUA-params-onChange 'current': switching to part 1, whose value differs, calls back with part 1's value");
		p1->setUnnormalizedValue(lo + 7, pluginLib::Parameter::Origin::HostAutomation);
		pump([&] { return calls() >= 3; });
		p0->setUnnormalizedValue(lo + 3, pluginLib::Parameter::Origin::HostAutomation);
		pump({}, 0.3);
		check(calls() == 3 && luaValue(L, "paramCalls[3].value") == str(lo + 7), "LUA-params-onChange 'current': the listener follows part 1, and part 0's change no longer calls it");
		run(_state, "params.removeListener(idc)");

		// ---- getCurrentPart / onPartChanged
		const auto parts = [&] { return std::atoi(luaValue(L, "#partCalls").c_str()); };
		run(_state, "partCalls = {}; pid = params.onPartChanged(onPart)");
		c.setCurrentPart(0);
		pump([&] { return parts() >= 1; });
		check(parts() == 1 && luaValue(L, "partCalls[1]") == "0" && luaValue(L, "params.getCurrentPart()") == "0",
			"LUA-params-onPartChanged: a part switch calls back with the new part, and getCurrentPart answers it");
		run(_state, "params.removeListener(pid)");
		c.setCurrentPart(1);
		pump({}, 0.3);
		check(parts() == 1 && luaValue(L, "params.getCurrentPart()") == "1", "LUA-params-onPartChanged control: after removal a switch calls nothing; getCurrentPart still follows (1)");
		c.setCurrentPart(0);
		pump({}, 0.2);
	}

	// ---- LUA-skinvars

	std::string cppVar(pluginLib::SkinVariables& _v, const std::string& _name, Scope _scope)
	{
		const auto* v = _v.get(_name, _scope);
		if (!v)
			return "<nil>";
		if (const auto* i = std::get_if<int64_t>(v))
			return std::to_string(*i);
		return std::get<std::string>(*v);
	}

	void testSkinVars(Processor& _processor, PluginEditorState& _state)
	{
		auto& vars = _processor.getSkinVariables();
		auto* L = luaOf(_state);

		run(_state, "skinvars.set('iv', 42); skinvars.set('sv', 'text'); skinvars.set('bv', true); skinvars.set('fv', 2.6)");
		check(cppVar(vars, "iv", Scope::Instance) == "42" && cppVar(vars, "sv", Scope::Instance) == "text" && cppVar(vars, "bv", Scope::Instance) == "1"
			&& cppVar(vars, "fv", Scope::Instance) == "3", "LUA-skinvars-set: integer, string, boolean (1) and number (rounded, 3) reach the processor's instance scope");
		check(luaValue(L, "skinvars.get('iv')") == "42" && luaValue(L, "math.type(skinvars.get('iv'))") == "integer" && luaValue(L, "skinvars.get('sv')") == "text",
			"LUA-skinvars-get: answers the stored values with their types");
		check(luaValue(L, "skinvars.get('nothing')") == "<nil>", "LUA-skinvars-get control: an unset name answers nil");

		// scopes
		run(_state, "skinvars.set('g', 'G', 'global')");
		check(cppVar(vars, "g", Scope::Global) == "G" && cppVar(vars, "g", Scope::Instance) == "<nil>" && luaValue(L, "skinvars.get('g')") == "G",
			"LUA-skinvars scopes: a global value is read through the plain get when the instance has none");
		run(_state, "skinvars.set('g', 7)");
		check(luaValue(L, "skinvars.get('g')") == "7" && luaValue(L, "skinvars.get('g', 'global')") == "G" && luaValue(L, "skinvars.get('g', 'instance')") == "7",
			"LUA-skinvars scopes: an instance value wins the plain get; each scope still answers its own");
		check(luaValue(L, "skinvars.get('g')") != luaValue(L, "skinvars.get('g', 'global')"), "LUA-skinvars scopes control: the plain get and the global get now differ");
		check(luaValue(L, "select(2, pcall(skinvars.set, 'x', 1, 'bogus'))").find("scope must be 'instance' or 'global'") != std::string::npos,
			"LUA-skinvars scopes: an unknown scope is a Lua error a pcall catches");

		// remove
		check(luaValue(L, "skinvars.remove('iv')") == "true" && luaValue(L, "skinvars.get('iv')") == "<nil>" && cppVar(vars, "iv", Scope::Instance) == "<nil>",
			"LUA-skinvars-remove: removes the value, in Lua and in the processor");
		check(luaValue(L, "skinvars.remove('iv')") == "false", "LUA-skinvars-remove control: removing it again answers false");

		// onChange / removeListener
		const auto calls = [&] { return std::atoi(luaValue(L, "#varCalls").c_str()); };
		run(_state, "varCalls = {}; vid = skinvars.onChange('w', onVar)");
		run(_state, "skinvars.set('w', 1)");
		pump([&] { return calls() >= 1; });
		check(calls() == 1 && luaValue(L, "varCalls[1].value") == "1" && luaValue(L, "varCalls[1].scope") == "instance",
			"LUA-skinvars-onChange: a set calls back with (value, 'instance')");
		vars.set("w", std::string("from-cpp"), Scope::Global);
		pump([&] { return calls() >= 2; });
		check(calls() == 2 && luaValue(L, "varCalls[2].value") == "1" && luaValue(L, "varCalls[2].scope") == "global",
			"LUA-skinvars-onChange: a global change made outside Lua calls back with what a plain get answers (the instance 1) and 'global'");
		run(_state, "skinvars.removeListener(vid); gid = skinvars.onChange('w', onVar, 'global')");
		run(_state, "skinvars.set('w', 2)");
		pump({}, 0.3);
		check(calls() == 2, "LUA-skinvars-removeListener: after removal, and with only a global listener left, an instance change calls nothing");
		run(_state, "skinvars.set('w', 'g2', 'global')");
		pump([&] { return calls() >= 3; });
		check(calls() == 3 && luaValue(L, "varCalls[3].value") == "g2" && luaValue(L, "varCalls[3].scope") == "global",
			"LUA-skinvars-onChange control: the global listener does fire on a global change ('g2')");
		run(_state, "skinvars.removeListener(gid)");

		// a long name and value, as an upstream script may use
		run(_state, "longKey = string.rep('k', 100); longValue = string.rep('v', 1000); skinvars.set(longKey, longValue)");
		check(luaValue(L, "skinvars.get(longKey) == longValue") == "true" && cppVar(vars, std::string(100, 'k'), Scope::Instance) == std::string(1000, 'v'),
			"LUA-skinvars: a 100-byte name and a 1000-byte value round-trip (no length caps)");
	}

	// ---- LUA-midi

	void sendMidi(Processor& _processor, const uint8_t _a, const uint8_t _b, const uint8_t _c)
	{
		_processor.getMidiNotifier().onMidiEvent(synthLib::SMidiEvent(synthLib::MidiEventSource::Host, _a, _b, _c));
	}

	// Lock regions in the plugin state (PLCK, upstream 2.2.28): a region locked through Lua is locked for the controller,
	// and the state saved afterwards carries it (checked in a second processor below)
	void testLockedRegion(Processor& _processor, PluginEditorState& _state)
	{
		const auto& regions = _processor.getController().getParameterDescriptions().getRegions();
		if (regions.empty())
		{
			check(false, "LUA-params regions: the product has lock regions");
			return;
		}
		g_lockedRegion = regions.begin()->first;
		auto& locking = _processor.getController().getParameterLocking();
		check(!locking.isRegionLocked(0, g_lockedRegion), "LUA-params regions control: region '" + g_lockedRegion + "' starts unlocked");
		check(run(_state, "params.setRegionLocked('" + g_lockedRegion + "', true, 0)") && locking.isRegionLocked(0, g_lockedRegion),
			"LUA-params regions: setRegionLocked locks the region for the controller");
		auto* L = luaOf(_state);
		check(L && luaValue(L, "params.isRegionLocked('" + g_lockedRegion + "', 0)") == "true", "LUA-params regions: isRegionLocked reads it back");
	}

	void testMidi(Processor& _processor, PluginEditorState& _state)
	{
		auto* L = luaOf(_state);
		const auto ons = [&] { return std::atoi(luaValue(L, "#noteOns").c_str()); };
		const auto offs = [&] { return std::atoi(luaValue(L, "#noteOffs").c_str()); };
		run(_state, "noteOns = {}; noteOffs = {}; mon = midi.onNoteOn(onNoteOn); moff = midi.onNoteOff(onNoteOff)");

		sendMidi(_processor, 0x92, 60, 100);
		pump([&] { return ons() >= 1; });
		check(ons() == 1 && offs() == 0 && luaValue(L, "noteOns[1]") == "60/100/3",
			"LUA-midi-on: a note on calls back with (note, velocity, channel 1-16) (" + luaValue(L, "noteOns[1]") + ")");
		sendMidi(_processor, 0x82, 60, 64);
		pump([&] { return offs() >= 1; });
		check(offs() == 1 && luaValue(L, "noteOffs[1]") == "60/3", "LUA-midi-off: a note off calls back with (note, channel) (" + luaValue(L, "noteOffs[1]") + ")");
		sendMidi(_processor, 0x90, 62, 0);
		pump([&] { return offs() >= 2; });
		check(ons() == 1 && offs() == 2 && luaValue(L, "noteOffs[2]") == "62/1", "LUA-midi: a note on with velocity 0 is delivered as a note off");
		sendMidi(_processor, 0xB0, 1, 64);
		pump({}, 0.3);
		check(ons() == 1 && offs() == 2, "LUA-midi control: a controller change is not a note and calls nothing");
		run(_state, "midi.removeListener(mon); midi.removeListener(moff)");
		sendMidi(_processor, 0x90, 64, 90);
		sendMidi(_processor, 0x80, 64, 0);
		pump({}, 0.3);
		check(ons() == 1 && offs() == 2, "LUA-midi-removeListener: after removal notes call nothing");
	}

	// ---- a runaway callback, in a child process

	int callbackChild(const fs::path& _probeDir, const std::string& _kind)
	{
		makeDataFolder();
		const auto dialogs = installPresenter();
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		EditorWindowPulp window(*processor);
		auto& state = window.getState();
		state.loadSkin(makeProbeSkin(*processor, state, _probeDir));
		auto& c = processor->getController();
		std::string name;
		pluginLib::Parameter* other = nullptr;
		auto* p0 = pickParameter(c, name, other);
		lua_pushstring(luaOf(state), name.c_str());
		lua_setglobal(luaOf(state), "P");
		c.setCurrentPart(0);
		pump({}, 0.2);

		if (_kind == "param")
			run(state, "params.onChange(P, function() while true do end end, 0)");
		else if (_kind == "part")
			run(state, "params.onPartChanged(function() while true do end end)");
		else if (_kind == "midi")
			run(state, "midi.onNoteOn(function() while true do end end)");
		else
			run(state, "skinvars.onChange('w', function() while true do end end)");
		std::printf("CHILD armed\n");
		std::fflush(stdout);

		if (_kind == "param")
			p0->setUnnormalizedValue(p0->getDescription().range.getStart() + 2, pluginLib::Parameter::Origin::HostAutomation);
		else if (_kind == "part")
			c.setCurrentPart(1);
		else if (_kind == "midi")
			sendMidi(*processor, 0x90, 60, 100);
		else
			processor->getSkinVariables().set("w", int64_t(1), Scope::Instance);
		pump({}, 1.0);
		// the editor still answers: a further chunk runs
		const bool alive = run(state, "aliveAfter = true") && luaValue(luaOf(state), "aliveAfter") == "true";
		std::printf("CHILD survived alive=%d\n", alive ? 1 : 0);
		std::fflush(stdout);
		return 0;
	}

	// the child's output, and whether it exited by itself within _bound; otherwise SIGTERM, then SIGKILL
	bool runChild(const char* _self, const std::string& _dir, const std::string& _kind, const double _bound, double& _seconds, std::string& _out)
	{
		char path[] = "/tmp/pulp-lua-api-child-XXXXXX";
		const int fd = mkstemp(path);
		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO);
		posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO);
		std::vector<std::string> args = {_self, "--callback-child", _dir, _kind};
		std::vector<char*> argv;
		for (auto& a : args)
			argv.push_back(a.data());
		argv.push_back(nullptr);
		pid_t pid = 0;
		const double t0 = now();
		const int rc = posix_spawn(&pid, _self, &actions, nullptr, argv.data(), environ);
		posix_spawn_file_actions_destroy(&actions);
		bool exited = false;
		int status = 0;
		if (rc == 0)
		{
			while (now() - t0 < _bound)
			{
				if (waitpid(pid, &status, WNOHANG) == pid)
				{
					exited = true;
					break;
				}
				usleep(20000);
			}
			_seconds = now() - t0;
			if (!exited)
			{
				kill(pid, SIGTERM);
				for (int i = 0; i < 100 && waitpid(pid, &status, WNOHANG) != pid; ++i)
					usleep(20000);
				if (waitpid(pid, &status, WNOHANG) == 0)
				{
					kill(pid, SIGKILL);
					waitpid(pid, &status, 0);
				}
			}
		}
		std::ifstream f(path);
		_out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
		close(fd);
		unlink(path);
		return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
	}

	// Every kind of Lua callback runs under the 3 s script timeout: a runaway one is stopped, logged, and the
	// editor goes on. Without the fix (params.onPartChanged, skinvars.onChange and midi callbacks called through
	// a plain lua_pcall, as the installed original does) the child hangs until the watchdog stops it.
	void testCallbackTimeouts(const char* _self, const std::string& _dir)
	{
		constexpr double bound = 20.0;
		for (const char* kind : {"param", "part", "skinvar", "midi"})
		{
			double seconds = 0;
			std::string out;
			const bool exited = runChild(_self, _dir, kind, bound, seconds, out);
			const bool armed = out.find("CHILD armed") != std::string::npos;
			const bool survived = out.find("CHILD survived alive=1") != std::string::npos;
			const bool timedOut = out.find("script execution timeout") != std::string::npos;
			check(armed && exited && survived && timedOut && seconds < 10.0,
				std::string("LUA-timeout callbacks: a runaway ") + kind + " callback is stopped by the 3 s timeout and the editor goes on (" +
				std::to_string(seconds) + " s, armed " + (armed ? "yes" : "no") + ", timeout logged " + (timedOut ? "yes" : "no") +
				", survived " + (survived ? "yes" : "no") + ")");
		}
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc >= 4 && std::string(_argv[1]) == "--callback-child")
		return callbackChild(_argv[2], _argv[3]);
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: %s <directory of lua_api_probe.lua>\n", _argv[0]);
		return 2;
	}
	const fs::path probeDir = _argv[1];
	const auto root = makeDataFolder();
	auto dialogs = installPresenter();

	std::vector<uint8_t> savedState;
	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		if (!processor)
		{
			check(false, "gmCreateProcessor gives an editor processor");
			return 1;
		}
		EditorWindowPulp window(*processor);
		auto& state = window.getState();
		const auto skin = makeProbeSkin(*processor, state, probeDir);
		check(state.loadSkin(skin) && state.getCurrentSkin().folder == skin.folder, "user skin with the probe script loaded");
		auto* L = luaOf(state);
		check(L && luaValue(L, "probeLoaded") == "true" && luaValue(L, "probeDocType") == "userdata",
			"the probe script ran as the user skin's script, with `document`");
		check(L && luaValue(L, "type(params)") == "table" && luaValue(L, "type(skinvars)") == "table" && luaValue(L, "type(midi)") == "table",
			"params, skinvars and midi are registered for the skin");
		check(L && luaValue(L, "type(loadfile)") == "nil" && luaValue(L, "type(dofile)") == "nil",
			"the editor's Lua state is the lane's hardened state (no loadfile, no dofile)");
		if (!L)
			return 1;

		testParams(*processor, state);
		testSkinVars(*processor, state);
		testMidi(*processor, state);
		testLockedRegion(*processor, state);

		processor->getConfig().saveIfNeeded();
		processor->getStateInformation(savedState);
	}

	// The global scope persists through the settings file, which this build only has when it compiled Pulp's
	// XmlPropertiesFile (GM_PULP_HAS_XML_PROPERTIES); otherwise the settings stay in memory. The file on disk
	// is checked as well, so the row does not rest on the define alone.
	// the file the processor wrote: the one of the two candidates that carries the global values
	auto configFile = root / "The Usual Suspects" / "NodalRed2x.pulp" / "config" / "NodalRed2x.xml";
	{
		const auto original = root / "The Usual Suspects" / "NodalRed2x" / "config" / "NodalRed2x.xml";
		if (fs::is_regular_file(original) && readFile(original).find("skinvar_g") != std::string::npos)
			configFile = original;
	}
#ifdef GM_PULP_HAS_XML_PROPERTIES
	constexpr bool fileBacked = true;
#else
	constexpr bool fileBacked = false;
#endif
	// the two global values the rows set: g = "G" (Lua), w = "g2" (Lua, after a change from C++), stored
	// as config keys skinvar_<name> with the type-prefixed text ("sG", "sg2")
	const auto configText = fs::is_regular_file(configFile) ? readFile(configFile) : std::string();
	const bool globalOnDisk = configText.find("skinvar_g") != std::string::npos && configText.find("sG") != std::string::npos
		&& configText.find("skinvar_w") != std::string::npos && configText.find("sg2") != std::string::npos;
	const bool canCheckGlobal = fileBacked && globalOnDisk;
	if (fileBacked && !globalOnDisk)
		std::printf("note: settings file %s exists=%d size=%zu\n%s\n", configFile.string().c_str(), fs::is_regular_file(configFile) ? 1 : 0, configText.size(), configText.c_str());
	if (fileBacked)
		check(globalOnDisk, "LUA-skinvars persistence: both global values (skinvar_g = sG, skinvar_w = sg2) are in the settings file on disk");

	// ---- persistence: the instance scope in the plugin state, the global scope through the config
	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		processor->setStateInformation(savedState.data(), static_cast<int>(savedState.size()));
		EditorWindowPulp window(*processor);
		auto& state = window.getState();
		auto* L = luaOf(state);
		check(L && luaValue(L, "skinvars.get('g', 'instance')") == "7" && luaValue(L, "skinvars.get('sv')") == "text",
			"LUA-skinvars persistence: a new processor given the saved plugin state has the instance values");
		check(!g_lockedRegion.empty() && processor->getController().getParameterLocking().isRegionLocked(0, g_lockedRegion),
			"PLCK persistence: the region locked before the save is locked in a new processor given the saved plugin state");
		if (canCheckGlobal)
			check(L && luaValue(L, "skinvars.get('g', 'global')") == "G" && luaValue(L, "skinvars.get('w', 'global')") == "g2",
				"LUA-skinvars persistence: it reads the global values from the settings file (g '" + luaValue(L, "skinvars.get('g', 'global')") +
				"', w '" + luaValue(L, "skinvars.get('w', 'global')") + "')");
		else
			skip("LUA-skinvars persistence of the global scope: this build keeps settings in memory (no XmlPropertiesFile), so nothing reaches a second processor");
	}
	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<Processor*>(base.get());
		EditorWindowPulp window(*processor);
		auto* L = luaOf(window.getState());
		check(L && luaValue(L, "skinvars.get('g', 'instance')") == "<nil>",
			"LUA-skinvars cross-instance control: a second instance without that state does not have the instance value");
		check(!g_lockedRegion.empty() && !processor->getController().getParameterLocking().isRegionLocked(0, g_lockedRegion),
			"PLCK control: a processor without that state has the region unlocked");
		if (canCheckGlobal)
			check(L && luaValue(L, "skinvars.get('g')") == "G" && luaValue(L, "skinvars.get('w')") == "g2",
				"LUA-skinvars cross-instance: the second instance's plain get answers the shared global values (g '" + luaValue(L, "skinvars.get('g')") + "', w '" +
				luaValue(L, "skinvars.get('w')") + "')");
		else
			skip("LUA-skinvars cross-instance global value: settings in memory only in this build");
	}

	testCallbackTimeouts(_argv[0], probeDir.string());

	dialogs.reset();
	std::error_code ec;
	if (std::getenv("PULP_LUA_API_KEEP_DIR"))
		std::printf("kept data folder %s\n", root.string().c_str());
	else
		fs::remove_all(root, ec);
	std::printf("%s (%d skipped)\n", g_failures ? "FAILED" : (g_skipped ? "ok with skips" : "all ok"), g_skipped);
	return g_failures ? 1 : (g_skipped ? 77 : 0);
}
