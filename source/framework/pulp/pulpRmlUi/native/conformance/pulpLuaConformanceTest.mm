// Lua conformance rows of the skin and Lua spec (LUA-doc, LUA-order, LUA-onload/onshow,
// LUA-dom, LUA-sandbox, LUA-timeout, LUA-error, LUA-lifecycle, LUA-gc) on the native lane's
// RmlComponent, with RmlUi's Lua plugin, over fixtures authored for this test. Every row
// pairs its check with a control that must read the other way, so a check that cannot
// fail is visible as a failed control.
//
// Usage: pulpLuaConformanceTest <fixture directory>
//        pulpLuaConformanceTest --gc-child <fixture directory> <root rml> [harden]   (internal)
//
// None of these rows needs the window on screen: the document loads, lays out and runs
// its onload and onshow handlers in the component's constructor, and handlers are driven
// with Element::Click().

#import <AppKit/AppKit.h>

#include "juceRmlUi/juceRmlComponent.h"
#include "juceRmlUi/rmlDataProvider.h"
#include "juceRmlUi/rmlInterfaces.h"
#include "pulpRmlInterfaces.h"

#include "RmlUi/Core/Context.h"
#include "RmlUi/Core/Element.h"
#include "RmlUi/Core/ElementDocument.h"
#include "RmlUi/Core/Property.h"
#include "RmlUi/Lua/IncludeLua.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace
{
	int g_failures = 0;

	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "PASS" : "FAIL", _what.c_str());
		std::fflush(stdout);
		if (!_ok)
			++g_failures;
	}

	double now()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	class DirectoryProvider final : public juceRmlUi::DataProvider
	{
	public:
		explicit DirectoryProvider(const std::string& _dir)
		{
			for (const auto& e : std::filesystem::directory_iterator(_dir))
			{
				if (!e.is_regular_file())
					continue;
				std::ifstream f(e.path(), std::ios::binary);
				m_files[e.path().filename().string()] = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			}
		}

		const char* getResourceByFilename(const std::string& _name, uint32_t& _dataSize) override
		{
			const auto it = m_files.find(_name);
			if (it == m_files.end())
				return nullptr;
			_dataSize = static_cast<uint32_t>(it->second.size());
			return it->second.data();
		}

		std::vector<std::string> getAllFilenames() override
		{
			std::vector<std::string> names;
			for (const auto& [name, data] : m_files)
				names.push_back(name);
			return names;
		}

		std::string text(const std::string& _name) const
		{
			const auto it = m_files.find(_name);
			return it == m_files.end() ? std::string() : it->second;
		}

	private:
		std::map<std::string, std::string> m_files;
	};

	juceRmlUi::RmlComponentConfig testConfig()
	{
		juceRmlUi::RmlComponentConfig config;
		config.includeDefaultTemplates = false;
		return config;
	}

	std::unique_ptr<juceRmlUi::RmlComponent> makeComponent(juceRmlUi::RmlInterfaces& _interfaces, juceRmlUi::DataProvider& _provider, const std::string& _root)
	{
		return std::make_unique<juceRmlUi::RmlComponent>(_interfaces, _provider, _root, 1.0f,
			[](juceRmlUi::RmlComponent&, Rml::Context&) {},
			[](juceRmlUi::RmlComponent&, Rml::Context&) {},
			testConfig());
	}

	// What RmlUi logs while _fn runs. The system interface prints every warning and error to
	// stdout ("RML WARNING: ..."), including those logged while the component loads its
	// document, whose recording the component itself consumes; so stdout is captured. The
	// LOG sink prints each message a second time ("RML LOG [warning]: ..."), so counts key on
	// the "RML WARNING: " prefix.
	std::string captureStdout(const std::function<void()>& _fn)
	{
		std::fflush(stdout);
		char path[] = "/tmp/pulp-lua-conformance-XXXXXX";
		const int fd = mkstemp(path);
		const int saved = dup(STDOUT_FILENO);
		dup2(fd, STDOUT_FILENO);
		_fn();
		std::fflush(stdout);
		dup2(saved, STDOUT_FILENO);
		close(saved);
		std::string out;
		lseek(fd, 0, SEEK_SET);
		char buf[4096];
		for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;)
			out.append(buf, static_cast<size_t>(n));
		close(fd);
		unlink(path);
		// keep the log visible in the test's own output
		std::fputs(out.c_str(), stdout);
		return out;
	}

	size_t countOf(const std::string& _haystack, const std::string& _needle)
	{
		size_t n = 0;
		for (size_t pos = _haystack.find(_needle); pos != std::string::npos; pos = _haystack.find(_needle, pos + 1))
			++n;
		return n;
	}

	// ---- reading Lua globals

	std::string globalType(lua_State* _L, const char* _name)
	{
		lua_getglobal(_L, _name);
		std::string t = luaL_typename(_L, -1);
		lua_pop(_L, 1);
		return t;
	}

	std::string globalString(lua_State* _L, const char* _name)
	{
		lua_getglobal(_L, _name);
		std::string s = lua_isstring(_L, -1) ? lua_tostring(_L, -1) : std::string("<") + luaL_typename(_L, -1) + ">";
		lua_pop(_L, 1);
		return s;
	}

	double globalNumber(lua_State* _L, const char* _name, const double _default = -1.0)
	{
		lua_getglobal(_L, _name);
		const double v = lua_isnumber(_L, -1) ? lua_tonumber(_L, -1) : _default;
		lua_pop(_L, 1);
		return v;
	}

	bool globalTrue(lua_State* _L, const char* _name)
	{
		lua_getglobal(_L, _name);
		const bool b = lua_toboolean(_L, -1);
		lua_pop(_L, 1);
		return b;
	}

	void clearGlobals(lua_State* _L, std::initializer_list<const char*> _names)
	{
		for (const auto* n : _names)
		{
			lua_pushnil(_L);
			lua_setglobal(_L, n);
		}
	}

	// fields of a global table as strings: string values as they are, numbers formatted,
	// booleans as true/false, anything else as <type>
	std::map<std::string, std::string> globalTable(lua_State* _L, const char* _name)
	{
		std::map<std::string, std::string> r;
		lua_getglobal(_L, _name);
		if (lua_istable(_L, -1))
		{
			lua_pushnil(_L);
			while (lua_next(_L, -2))
			{
				if (lua_type(_L, -2) == LUA_TSTRING)
				{
					const std::string key = lua_tostring(_L, -2);
					std::string value;
					switch (lua_type(_L, -1))
					{
					case LUA_TSTRING: value = lua_tostring(_L, -1); break;
					case LUA_TBOOLEAN: value = lua_toboolean(_L, -1) ? "true" : "false"; break;
					case LUA_TNUMBER: { char b[64]; std::snprintf(b, sizeof(b), "%.3f", lua_tonumber(_L, -1)); value = b; break; }
					default: value = std::string("<") + luaL_typename(_L, -1) + ">";
					}
					r[key] = value;
				}
				lua_pop(_L, 1);
			}
		}
		lua_pop(_L, 1);
		return r;
	}

	int conformanceClock(lua_State* _L)
	{
		lua_pushnumber(_L, now());
		return 1;
	}

	// ---- LUA-doc

	// each site recorded a userdata `document` and mutated through it
	bool documentRowHolds(lua_State* _L, Rml::ElementDocument* _doc, std::string& _detail)
	{
		auto* target = _doc ? _doc->GetElementById("target") : nullptr;
		const auto head = globalType(_L, "headDocType"), ext = globalType(_L, "extDocType"), handler = globalType(_L, "handlerDocType");
		const auto vHead = globalString(_L, "headDocType"), vExt = globalString(_L, "extDocType"), vHandler = globalString(_L, "handlerDocType");
		const bool mutated = _doc && target
			&& _doc->GetAttribute<Rml::String>("data-head", "") == "1"
			&& _doc->GetAttribute<Rml::String>("data-ext", "") == "1"
			&& target->GetAttribute<Rml::String>("data-handler", "") == "1";
		_detail = "head " + vHead + ", external " + vExt + ", handler " + vHandler + ", mutated " + (mutated ? "yes" : "no");
		return vHead == "userdata" && vExt == "userdata" && vHandler == "userdata" && mutated;
	}

	void testDocument(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		const auto run = [&](const std::string& _root, std::string& _detail)
		{
			clearGlobals(L, {"headDocType", "extDocType", "handlerDocType"});
			bool ok = false;
			captureStdout([&]
			{
				auto component = makeComponent(_interfaces, _provider, _root);
				ok = documentRowHolds(L, component->getDocument(), _detail);
			});
			return ok;
		};
		std::string detail;
		check(run("lua_doc.rml", detail), "LUA-doc: `document` is the document in a head script, an external script and an inline handler, and each mutates through it (" + detail + ")");
		check(!run("lua_doc_nil.rml", detail), "LUA-doc control: the same scripts with `document` nil fail the row (" + detail + ")");
	}

	// ---- LUA-order

	void testOrder(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		const auto run = [&](const std::string& _root)
		{
			clearGlobals(L, {"orderLog", "unusedRan"});
			captureStdout([&] { auto component = makeComponent(_interfaces, _provider, _root); });
			return std::make_pair(globalString(L, "orderLog"), globalTrue(L, "unusedRan"));
		};
		const auto holds = [](const std::pair<std::string, bool>& _r) { return _r.first == "ABC" && !_r.second; };

		const auto authored = run("lua_order.rml");
		check(holds(authored), "LUA-order: inline, external, inline run in authored order and the unreferenced .lua does not run (log " + authored.first + ", unused ran " + (authored.second ? "yes" : "no") + ")");
		const auto reordered = run("lua_order_reordered.rml");
		check(!holds(reordered), "LUA-order control: the external script moved first reads " + reordered.first + ", failing the row");
		const auto referenced = run("lua_order_refs_unused.rml");
		check(referenced.second, "LUA-order control: the same .lua does run once a document references it (the instrument sees it run)");
	}

	// ---- LUA-onload / LUA-onshow

	void testLoadShow(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		clearGlobals(L, {"loadWidth", "showWidth"});
		float truth = 0;
		captureStdout([&]
		{
			auto component = makeComponent(_interfaces, _provider, "lua_onload_onshow.rml");
			juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
			auto* box = component->getDocument() ? component->getDocument()->GetElementById("box") : nullptr;
			truth = box ? box->GetOffsetWidth() : -1.0f;
		});
		const double onload = globalNumber(L, "loadWidth"), onshow = globalNumber(L, "showWidth");
		const auto laidOut = [&](const double _w) { return truth > 0 && std::abs(_w - truth) < 0.5; };
		check(laidOut(onshow), "LUA-onshow: offset_width read in onshow is the laid-out width (" + std::to_string(onshow) + " = " + std::to_string(truth) + ")");
		check(onload == 0.0, "LUA-onload: offset_width read in onload is 0, before layout (" + std::to_string(onload) + ")");
		check(!laidOut(onload), "LUA-onload control: the onload reading fails the laid-out check that the onshow reading passes");
	}

	// ---- LUA-dom

	struct DomTruth
	{
		std::string id, attr, styleWidth, innerRml, parentId, firstChildId, ownerId;
		float offsetWidth = 0, offsetHeight = 0;
		bool classOn = false;
		std::string attrWritten, styleWritten;
		int writtenChildren = 0;
	};

	DomTruth domTruth(Rml::ElementDocument* _doc, const char* _id, const char* _writesId)
	{
		DomTruth t;
		auto* e = _doc->GetElementById(_id);
		auto* w = _doc->GetElementById(_writesId);
		if (!e || !w)
			return t;
		t.id = e->GetId();
		t.offsetWidth = e->GetOffsetWidth();
		t.offsetHeight = e->GetOffsetHeight();
		t.attr = e->GetAttribute<Rml::String>("data-x", "");
		const auto* width = e->GetProperty("width");
		t.styleWidth = width ? width->ToString(_doc->GetCoreInstance()) : "";
		t.parentId = e->GetParentNode() ? e->GetParentNode()->GetId() : "";
		t.firstChildId = e->GetFirstChild() ? e->GetFirstChild()->GetId() : "";
		t.ownerId = e->GetOwnerDocument() ? e->GetOwnerDocument()->GetId() : "";
		t.classOn = e->IsClassSet("on");
		t.attrWritten = e->GetAttribute<Rml::String>("data-y", "");
		const auto* margin = e->GetLocalProperty("margin-left");
		t.styleWritten = margin ? margin->ToString(_doc->GetCoreInstance()) : "";
		t.writtenChildren = w->GetNumChildren();
		return t;
	}

	// accessor -> whether the Lua reading agrees with the C++ value
	std::vector<std::pair<std::string, bool>> compareDom(const std::map<std::string, std::string>& _lua, const DomTruth& _t, const std::string& _innerRmlBefore)
	{
		const auto num = [&](const char* _k, const float _v)
		{
			const auto it = _lua.find(_k);
			return it != _lua.end() && std::abs(std::atof(it->second.c_str()) - _v) < 0.01;
		};
		const auto str = [&](const char* _k, const std::string& _v)
		{
			const auto it = _lua.find(_k);
			return it != _lua.end() && it->second == _v;
		};
		return {
			{"GetElementById + id", str("id", _t.id)},
			{"offset_width", num("offset_width", _t.offsetWidth)},
			{"offset_height", num("offset_height", _t.offsetHeight)},
			{"GetAttribute", str("attr", _t.attr)},
			{"style.width (read)", str("style_width", _t.styleWidth)},
			{"inner_rml (read)", str("inner_rml", _innerRmlBefore)},
			{"parent_node", str("parent_id", _t.parentId)},
			{"first_child", str("first_child_id", _t.firstChildId)},
			{"owner_document", str("owner_id", _t.ownerId)},
			{"SetAttribute", _t.attrWritten == "9"},
			{"SetClass", _t.classOn},
			{"style (write)", _t.styleWritten == "3px"},
			{"inner_rml (write)", _t.writtenChildren == 2},
		};
	}

	void testDom(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		clearGlobals(L, {"dom"});
		DomTruth box, other;
		std::string boxInner, otherInner;
		bool loaded = false;
		captureStdout([&]
		{
			auto component = makeComponent(_interfaces, _provider, "lua_dom.rml");
			juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
			auto* doc = component->getDocument();
			if (!doc)
				return;
			loaded = true;
			box = domTruth(doc, "box", "writes");
			other = domTruth(doc, "other", "otherWrites");
			// the Lua probe read inner_rml before writing anything inside #box
			boxInner = doc->GetElementById("box")->GetInnerRML();
			otherInner = doc->GetElementById("other")->GetInnerRML();
		});
		check(loaded, "LUA-dom: lua_dom.rml loads");
		const auto lua = globalTable(L, "dom");
		check(!lua.empty(), "LUA-dom: the onshow probe ran (" + std::to_string(lua.size()) + " readings)");

		const auto rows = compareDom(lua, box, boxInner);
		const auto controls = compareDom(lua, other, otherInner);
		for (size_t i = 0; i < rows.size(); ++i)
		{
			check(rows[i].second, "LUA-dom " + rows[i].first + ": the Lua value equals the element's C++ value");
			// owner_document is the one accessor both elements share, so its control cannot differ
			if (rows[i].first != "owner_document")
				check(!controls[i].second, "LUA-dom " + rows[i].first + " control: compared against a second element (#other) it disagrees");
		}
	}

	// ---- LUA-sandbox

	// absent libraries are nil, present ones are tables, and require fails
	bool sandboxHolds(const std::map<std::string, std::string>& _s, std::string& _detail)
	{
		_detail.clear();
		bool ok = true;
		for (const char* absent : {"io", "os", "package", "debug", "require"})
		{
			const auto it = _s.find(absent);
			const auto v = it == _s.end() ? std::string("<missing>") : it->second;
			_detail += std::string(absent) + "=" + v + " ";
			ok &= v == "nil";
		}
		for (const char* present : {"string", "table", "math", "coroutine", "utf8"})
		{
			const auto it = _s.find(present);
			const auto v = it == _s.end() ? std::string("<missing>") : it->second;
			_detail += std::string(present) + "=" + v + " ";
			ok &= v == "table";
		}
		const auto req = _s.find("requireOk");
		_detail += "requireOk=" + (req == _s.end() ? std::string("<missing>") : req->second);
		ok &= req != _s.end() && req->second == "false";
		return ok;
	}

	void testSandbox(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		clearGlobals(L, {"sandbox"});
		captureStdout([&] { auto component = makeComponent(_interfaces, _provider, "lua_sandbox.rml"); });
		std::string detail;
		const auto ours = globalTable(L, "sandbox");
		check(sandboxHolds(ours, detail), "LUA-sandbox: io, os, package, debug and require are nil, the safe libraries are present, require fails (" + detail + ")");

		// the base library's file loaders are not in the spec's absent list; record what they do
		const auto lf = ours.find("loadfileReads");
		std::printf("NOTE LUA-sandbox: base library dofile=%s loadfile=%s; loadfile(\"/etc/hosts\") -> %s\n",
			ours.count("dofile") ? ours.at("dofile").c_str() : "?", ours.count("loadfile") ? ours.at("loadfile").c_str() : "?",
			lf == ours.end() ? "?" : lf->second.c_str());

		// control: the same probe in a state with every standard library open
		lua_State* full = luaL_newstate();
		luaL_openlibs(full);
		const auto probe = _provider.text("lua_sandbox_probe.lua");
		const bool ran = luaL_dostring(full, probe.c_str()) == LUA_OK;
		const auto unrestricted = globalTable(full, "sandbox");
		lua_close(full);
		std::string controlDetail;
		check(ran && !sandboxHolds(unrestricted, controlDetail), "LUA-sandbox control: the same probe in a state with all standard libraries fails the row (" + controlDetail + ")");
	}

	// The Pulp lane removes every base function that reaches the filesystem (lead ruling,
	// a documented divergence). The control is the original's sandbox: the library list
	// LuaPlugin opens (base, coroutine, table, string, math, utf8), where loadfile reads.
	std::string loadfileProbe(lua_State* _L)
	{
		const char* probe =
			"local ok, chunk, err = pcall(function() return loadfile('/etc/hosts') end)\n"
			"if not ok then fsProbe = 'error: ' .. tostring(chunk)\n"
			"elseif chunk then fsProbe = 'compiled'\n"
			"else fsProbe = 'read: ' .. tostring(err) end\n"
			"local okd = pcall(function() return dofile('/etc/hosts') end)\n"
			"fsProbe = fsProbe .. ' | dofile ' .. type(dofile) .. ' | io ' .. type(io) .. ' | os ' .. type(os) .. ' | require ' .. type(require) .. ' | package ' .. type(package)\n";
		if (luaL_dostring(_L, probe) != LUA_OK)
		{
			std::string e = lua_tostring(_L, -1);
			lua_pop(_L, 1);
			return "probe failed: " + e;
		}
		return globalString(_L, "fsProbe");
	}

	void testSandboxNoFilesystem(DirectoryProvider& _provider)
	{
		std::string ours;
		{
			// the lane's Lua host: createRmlInterfaces hardens the state
			auto interfaces = juceRmlUi::createRmlInterfaces(_provider);
			ours = loadfileProbe(interfaces->getCoreInstance().lua_state);
		}
		const bool read = ours.find("/etc/hosts:") != std::string::npos || ours.find("compiled") != std::string::npos;
		check(!read && ours.find("error: ") == 0 && ours.find("dofile nil | io nil | os nil | require nil | package nil") != std::string::npos,
			"LUA-sandbox filesystem: on the Pulp lane loadfile(\"/etc/hosts\") fails without reading it, and dofile, io, os, require and package are absent (" + ours + ")");

		lua_State* original = luaL_newstate();
		for (const luaL_Reg& lib : std::initializer_list<luaL_Reg>{{LUA_GNAME, luaopen_base}, {LUA_COLIBNAME, luaopen_coroutine},
				{LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math}, {LUA_UTF8LIBNAME, luaopen_utf8}})
		{
			luaL_requiref(original, lib.name, lib.func, 1);
			lua_pop(original, 1);
		}
		const auto theirs = loadfileProbe(original);
		lua_close(original);
		check(theirs.find("read: /etc/hosts:") == 0, "LUA-sandbox filesystem control: the original's sandbox reads it (" + theirs + ")");
	}

	// ---- LUA-timeout

	void testTimeout(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		clearGlobals(L, {"boundedDone", "aliveClicks"});
		lua_pushcfunction(L, conformanceClock);
		lua_setglobal(L, "conformanceClock");

		auto component = makeComponent(_interfaces, _provider, "lua_timeout.rml");
		auto* doc = component->getDocument();
		check(doc != nullptr, "LUA-timeout: lua_timeout.rml loads");
		if (!doc)
			return;

		const auto click = [&](const char* _id, double& _seconds)
		{
			return captureStdout([&]
			{
				juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
				const double t0 = now();
				doc->GetElementById(_id)->Click();
				_seconds = now() - t0;
			});
		};

		double spin = 0;
		const auto spinLog = click("spin", spin);
		check(countOf(spinLog, "RML WARNING: script execution timeout") == 1, "LUA-timeout: the infinite loop is terminated with the timeout error");
		check(spin >= 2.9 && spin <= 4.0, "LUA-timeout: terminated at about 3 s (" + std::to_string(spin) + " s, accepted 2.9 to 4.0)");

		double alive = 0;
		click("alive", alive);
		{
			juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
			component->getContext()->Update();
		}
		check(globalNumber(L, "aliveClicks") == 1.0 && component->getDocument() == doc, "LUA-timeout: the editor is alive afterwards (a further handler runs, the context updates)");

		double bounded = 0;
		const auto boundedLog = click("bounded", bounded);
		check(globalTrue(L, "boundedDone") && countOf(boundedLog, "RML WARNING:") == 0,
			"LUA-timeout control: a handler that busy-waits 1.5 s finishes and is not terminated (" + std::to_string(bounded) + " s)");

		component.reset();
		clearGlobals(L, {"conformanceClock"});
	}

	// ---- LUA-error

	void testError(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		clearGlobals(L, {"fineRan", "aliveClicks"});
		auto component = makeComponent(_interfaces, _provider, "lua_error.rml");
		auto* doc = component->getDocument();
		check(doc != nullptr, "LUA-error: lua_error.rml loads");
		if (!doc)
			return;
		const auto click = [&](const char* _id)
		{
			return captureStdout([&]
			{
				juceRmlUi::RmlInterfaces::ScopedAccess access(*component);
				doc->GetElementById(_id)->Click();
			});
		};

		const auto log = click("boom");
				// the warning as the system interface prints it: the message, then the traceback
		const auto warning = log.find("RML WARNING: ");
		const auto block = warning == std::string::npos ? std::string() : log.substr(warning, log.find("\n\n", warning) - warning);
		check(countOf(log, "RML WARNING: lua_error_funcs.lua:4: attempt to index a nil value") == 1, "LUA-error: the runtime error is logged once, as a warning, at its line");
		check(countOf(block, "stack traceback:") == 1, "LUA-error: with a stack traceback");
		check(countOf(block, "lua_error_funcs.lua:4: in upvalue 'inner'") == 1 && countOf(block, "lua_error_funcs.lua:8: in function 'explode'") == 1,
			"LUA-error: the traceback names both of the script's frames (inner at line 4, explode at line 8)");

		click("alive");
		check(globalNumber(L, "aliveClicks") == 1.0, "LUA-error: no crash, the editor keeps running handlers");

		const auto fineLog = click("fine");
		check(globalTrue(L, "fineRan") && countOf(fineLog, "stack traceback:") == 0, "LUA-error control: an error-free handler logs no traceback");
		component.reset();
	}

	// ---- LUA-lifecycle

	// live Lua event listeners: RmlUi keeps each listener's function in the global
	// EVENTLISTENERFUNCTIONS table under a luaL_ref; a released ref leaves a number (the
	// free-list link) in its slot, so live listeners are the function-valued entries
	int liveListeners(lua_State* _L)
	{
		int n = 0;
		lua_getglobal(_L, "EVENTLISTENERFUNCTIONS");
		if (lua_istable(_L, -1))
		{
			lua_pushnil(_L);
			while (lua_next(_L, -2))
			{
				if (lua_type(_L, -1) == LUA_TFUNCTION)
					++n;
				lua_pop(_L, 1);
			}
		}
		lua_pop(_L, 1);
		return n;
	}

	double luaKilobytesAfterFullGc(lua_State* _L)
	{
		lua_gc(_L, LUA_GCCOLLECT, 0);
		lua_gc(_L, LUA_GCCOLLECT, 0);
		return lua_gc(_L, LUA_GCCOUNT, 0) + lua_gc(_L, LUA_GCCOUNTB, 0) / 1024.0;
	}

	void testLifecycle(juceRmlUi::RmlInterfaces& _interfaces, DirectoryProvider& _provider)
	{
		auto* L = _interfaces.getCoreInstance().lua_state;
		const auto openClose = [&](const std::string& _root, const bool _withWindow, int* _listenersWhileOpen)
		{
			captureStdout([&]
			{
				auto component = makeComponent(_interfaces, _provider, _root);
				NSWindow* window = nil;
				if (_withWindow)
				{
					window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 200, 100) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
					window.releasedWhenClosed = NO;
					component->setSize(200, 100);
					component->attach((__bridge void*)window.contentView);
				}
				if (_listenersWhileOpen)
					*_listenersWhileOpen = liveListeners(L);
				if (window)
				{
					component->detach();
					component.reset();
					[window close];
				}
			});
		};

		// warm-up: the first open interns strings and creates EVENTLISTENERFUNCTIONS
		openClose("lua_lifecycle.rml", false, nullptr);
		const int baseListeners = liveListeners(L);
		const double baseKb = luaKilobytesAfterFullGc(L);

		int whileOpen = 0;
		openClose("lua_lifecycle.rml", true, &whileOpen);
		check(whileOpen >= baseListeners + 3, "LUA-lifecycle control: while the editor is open its listeners are counted (" + std::to_string(whileOpen) + " live, baseline " + std::to_string(baseListeners) + ")");
		check(liveListeners(L) == baseListeners, "LUA-lifecycle: after the editor closes the listener count returns to baseline (" + std::to_string(liveListeners(L)) + " = " + std::to_string(baseListeners) + ")");

		// two documents at once, closed in the order they opened, then reopened four times
		int twoOpen = 0;
		captureStdout([&]
		{
			auto a = makeComponent(_interfaces, _provider, "lua_lifecycle.rml");
			auto b = makeComponent(_interfaces, _provider, "lua_lifecycle.rml");
			twoOpen = liveListeners(L);
			a.reset();
			b.reset();
		});
		check(twoOpen == baseListeners + 2 * (whileOpen - baseListeners), "LUA-lifecycle: two documents open at once hold twice the listeners (" + std::to_string(twoOpen) + ")");
		for (int i = 0; i < 4; ++i)
			openClose("lua_lifecycle.rml", i % 2 == 0, nullptr);
		const double afterKb = luaKilobytesAfterFullGc(L);
		check(liveListeners(L) == baseListeners, "LUA-lifecycle: after two documents and four close/reopen cycles the listener count is back at baseline (" + std::to_string(liveListeners(L)) + ")");
		check(afterKb - baseKb < 4.0, "LUA-lifecycle: Lua memory after a full collection returns to baseline (" + std::to_string(baseKb) + " -> " + std::to_string(afterKb) + " KB, allowed growth < 4 KB)");

		// control: a document whose script keeps 200 closures in a global leaks; the memory
		// instrument has to see it
		openClose("lua_lifecycle_leak.rml", false, nullptr);
		const double leakKb = luaKilobytesAfterFullGc(L);
		check(leakKb - afterKb >= 4.0, "LUA-lifecycle control: a script that keeps closures in a global reads as growth (" + std::to_string(afterKb) + " -> " + std::to_string(leakKb) + " KB)");
		clearGlobals(L, {"leaked"});

		// what the `document` global points at once its document is gone
		std::printf("NOTE LUA-lifecycle: after every editor closed, the `document` global is still a %s (RmlUi sets it per script and never clears it)\n", globalType(L, "document").c_str());
	}

	// ---- LUA-gc

	// Runs this executable as a child that opens _root, closes the editor and shuts RmlUi
	// down (lua_close). Returns the child's stdout and whether it exited 0 within _bound s;
	// a child still running at the bound is stopped with SIGTERM, then SIGKILL.
	bool runGcChild(const char* _self, const std::string& _fixtures, const std::string& _root, const double _bound, double& _seconds, std::string& _out, const bool _harden = false)
	{
		char path[] = "/tmp/pulp-lua-gc-XXXXXX";
		const int fd = mkstemp(path);
		posix_spawn_file_actions_t actions;
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO);
		posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO);
		std::vector<std::string> args = {_self, "--gc-child", _fixtures, _root};
		if (_harden)
			args.emplace_back("harden");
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

	std::string lastMarker(const std::string& _out)
	{
		std::string last = "none";
		for (const char* m : {"GC-CHILD loaded", "GC-CHILD editor closed", "GC-CHILD shutting down", "GC-CHILD closed"})
			if (_out.find(m) != std::string::npos)
				last = m;
		return last;
	}

	// The original's behaviour, the control for the bounded rows below: without the lane's
	// hardening a runaway __gc hangs lua_close (Lua runs finalizers with hooks off, so the
	// 3 s script timeout never fires). The child is stopped at the bound, so the test cannot
	// hang; a finalizer that returns closes normally.
	void testGc(const char* _self, const std::string& _fixtures)
	{
		constexpr double bound = 10.0;
		double finiteSeconds = 0, runawaySeconds = 0;
		std::string finiteOut, runawayOut;
		const bool finite = runGcChild(_self, _fixtures, "lua_gc_finite.rml", bound, finiteSeconds, finiteOut);
		check(finite && finiteOut.find("GC-CHILD closed gcRan=1") != std::string::npos,
			"LUA-gc control: without the hardening a finalizer that returns runs at lua_close and the editor shuts down (" + std::to_string(finiteSeconds) + " s)");

		const bool runaway = runGcChild(_self, _fixtures, "lua_gc_runaway.rml", bound, runawaySeconds, runawayOut);
		check(!runaway && lastMarker(runawayOut) == "GC-CHILD shutting down",
			"LUA-gc control: without the hardening a runaway __gc hangs lua_close; the watchdog stopped the child at the " + std::to_string(static_cast<int>(bound)) + " s bound (last marker '" + lastMarker(runawayOut) + "', " + std::to_string(runawaySeconds) + " s)");
	}

	// The Pulp lane bounds finalizers (lead ruling, a documented divergence): the runaway case
	// must close within the bound and a finalizer that returns must still run.
	void testGcBounded(const char* _self, const std::string& _fixtures)
	{
		// limits: 0.5 s per finalizer, 2 s for all of them at shutdown; the bound leaves margin
		constexpr double bound = 5.0;
		double seconds = 0;
		std::string out;
		const bool runaway = runGcChild(_self, _fixtures, "lua_gc_runaway.rml", bound, seconds, out, true);
		check(runaway && out.find("GC-CHILD closed gcRan=1") != std::string::npos,
			"LUA-gc bounded: with the lane's hardening a runaway __gc starts, is stopped, and the editor shuts down within " + std::to_string(static_cast<int>(bound)) + " s (" + std::to_string(seconds) + " s, last marker '" + lastMarker(out) + "')");

		const bool finite = runGcChild(_self, _fixtures, "lua_gc_finite.rml", bound, seconds, out, true);
		check(finite && out.find("GC-CHILD closed gcRan=1") != std::string::npos,
			"LUA-gc bounded: a finalizer that returns still runs at lua_close (" + std::to_string(seconds) + " s)");

		const bool mid = runGcChild(_self, _fixtures, "lua_gc_midsession.rml", bound, seconds, out, true);
		check(mid && out.find("midDone=1") != std::string::npos,
			"LUA-gc bounded: an unreachable runaway __gc collected mid-session is stopped and the script goes on (" + std::to_string(seconds) + " s, last marker '" + lastMarker(out) + "')");
	}

	bool g_gcRan = false;

	int gcMark(lua_State*)
	{
		g_gcRan = true;
		return 0;
	}

	// The child that opens _root, closes the editor and shuts RmlUi down. "harden" makes its
	// interfaces through the lane's Lua host (createRmlInterfaces); without it they are made
	// directly, with the original's unhardened state, as the control.
	template <typename Interfaces>
	int runGcChildBody(Interfaces _interfaces, DirectoryProvider& _provider, const std::string& _root)
	{
		auto* L = _interfaces->getCoreInstance().lua_state;
		// the fixtures' finalizers call gcMark() to show that they ran
		lua_pushcfunction(L, gcMark);
		lua_setglobal(L, "gcMark");
		{
			auto component = makeComponent(*_interfaces, _provider, _root);
			std::printf("GC-CHILD loaded doc=%d midDone=%d\n", component->getDocument() ? 1 : 0, globalTrue(L, "midDone") ? 1 : 0);
			std::fflush(stdout);
		}
		std::printf("GC-CHILD editor closed\n");
		std::printf("GC-CHILD shutting down\n");
		std::fflush(stdout);
		_interfaces.reset();
		std::printf("GC-CHILD closed gcRan=%d\n", g_gcRan ? 1 : 0);
		std::fflush(stdout);
		return 0;
	}

	int gcChild(const std::string& _fixtures, const std::string& _root, const bool _harden)
	{
		DirectoryProvider provider(_fixtures);
		if (_harden)
			return runGcChildBody(juceRmlUi::createRmlInterfaces(provider), provider, _root);
		return runGcChildBody(std::make_unique<juceRmlUi::RmlInterfaces>(provider), provider, _root);
	}
}

int main(const int _argc, char** _argv)
{
	if (_argc >= 4 && std::string(_argv[1]) == "--gc-child")
	{
		@autoreleasepool
		{
			[NSApplication sharedApplication];
			[NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
			return gcChild(_argv[2], _argv[3], _argc >= 5 && std::string(_argv[4]) == "harden");
		}
	}
	if (_argc < 2)
	{
		std::fprintf(stderr, "usage: %s <fixture directory>\n", _argv[0]);
		return 2;
	}

	@autoreleasepool
	{
		[NSApplication sharedApplication];
		[NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
		[NSApp finishLaunching];

		DirectoryProvider provider(_argv[1]);
		{
			// the lane's interfaces, as every Pulp-lane editor makes them
			auto interfacesPtr = juceRmlUi::createRmlInterfaces(provider);
			auto& interfaces = *interfacesPtr;
			testDocument(interfaces, provider);
			testOrder(interfaces, provider);
			testLoadShow(interfaces, provider);
			testDom(interfaces, provider);
			testSandbox(interfaces, provider);
			testTimeout(interfaces, provider);
			testError(interfaces, provider);
			testLifecycle(interfaces, provider);
		}
		testSandboxNoFilesystem(provider);
		testGc(_argv[0], _argv[1]);
		testGcBounded(_argv[0], _argv[1]);
	}
	std::printf("%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
	return g_failures ? 1 : 0;
}
