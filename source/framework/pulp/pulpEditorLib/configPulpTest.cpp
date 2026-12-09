// The Pulp build's settings file against the original build's, row by row: every "set", "dset", "get", "dget",
// "legacy" and "migrate" row of the table tools/pulp/n6b2-config measured (argv[1]) must come out the same
// here. Then the file itself, when XmlPropertiesFile is in the build: values survive a save and a new load,
// an unchanged config writes nothing, and a file that does not parse is kept and never overwritten.
// Exit 0 when everything matches; every mismatch is printed.

#include "configPulp.h"
#include "configText.h"
#include "legacyConfig.h"

#include "baseLib/filesystem.h"

#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <map>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include <unistd.h>

namespace
{
	using namespace jucePluginEditorLib;

	// A program linked with -Ofast starts with denormals flushed on GCC (crtfastmath.o sets FPCR.FZ on aarch64, MXCSR
	// FTZ and DAZ on x86), which turns the stored text of the smallest doubles (4.94e-324) into 0.0 in the reader's
	// arithmetic. A plug-in is a shared library and links no crtfastmath, so its settings code runs in the host's mode;
	// the test restores the IEEE mode the table was measured in, and checks that it did.
	void restoreDenormals()
	{
#if defined(__aarch64__) && !defined(_MSC_VER)
		std::uint64_t fpcr = 0;
		asm volatile("mrs %0, fpcr" : "=r"(fpcr));
		fpcr &= ~(std::uint64_t{1} << 24);	// FZ
		asm volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__x86_64__) || defined(__i386__)
		unsigned csr = __builtin_ia32_stmxcsr();
		csr &= ~0x8040u;	// FTZ, DAZ
		__builtin_ia32_ldmxcsr(csr);
#endif
	}

	int g_failures = 0;
	int g_checks = 0;

	void check(const bool _ok, const std::string& _what)
	{
		++g_checks;
		if (!_ok)
		{
			++g_failures;
			std::printf("FAIL %s\n", _what.c_str());
		}
	}

	std::string unesc(const std::string& _s)
	{
		std::string r;
		for (size_t i = 0; i < _s.size(); ++i)
		{
			if (_s[i] == '\\' && i + 1 < _s.size())
			{
				const char c = _s[++i];
				r += c == 't' ? '\t' : c == 'n' ? '\n' : c;
			}
			else
			{
				r += _s[i];
			}
		}
		return r;
	}

	std::string num(const double _d)
	{
		char buf[64];
		std::snprintf(buf, sizeof(buf), "%.17g", _d);
		return buf;
	}

	std::vector<std::string> split(const std::string& _line)
	{
		std::vector<std::string> cols;
		std::string cur;
		for (const char c : _line)
		{
			if (c == '\t') { cols.push_back(cur); cur.clear(); }
			else cur += c;
		}
		cols.push_back(cur);
		return cols;
	}

	std::string row(const std::vector<std::string>& _c)
	{
		std::string r;
		for (const auto& s : _c) r += (r.empty() ? "" : " | ") + s;
		return r;
	}

	// the random texts of the table's "dparse" row, made the same way as tools/pulp/n6b2-config/configTable.cpp
	std::vector<std::string> randomDecimalTexts()
	{
		uint64_t state = 0x9e3779b97f4a7c15ull;
		auto next = [&state]() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; };
		std::vector<std::string> texts;
		for (int i = 0; i < 50000; ++i)
		{
			std::string t;
			if (next() % 4 == 0) t += '-';
			const int intDigits = static_cast<int>(next() % 10);
			const int fracDigits = static_cast<int>(next() % 20);
			for (int d = 0; d < intDigits; ++d) t += static_cast<char>('0' + next() % 10);
			if (intDigits == 0) t += '0';
			if (fracDigits) { t += '.'; for (int d = 0; d < fracDigits; ++d) t += static_cast<char>('0' + next() % 10); }
			if (next() % 3 == 0) { t += 'e'; const int e = static_cast<int>(next() % 80) - 40; t += std::to_string(e); }
			texts.push_back(std::move(t));
		}
		return texts;
	}

	// _legacyHere: whether this table's "legacy" rows were measured on the OS the test runs on (the main table is macOS's,
	// legacy-linux.tsv is Linux's); the other rows are platform independent
	void checkTable(const char* _path, const bool _legacyHere, const int _minRows)
	{
		std::map<std::string, std::string> parseDiffs;	// text -> the original build's value, where it is not strtod's
		int parseCount = -1, parseDiffCount = -1;
		std::ifstream in(_path);
		check(static_cast<bool>(in), std::string("table readable: ") + _path);
		std::string line;
		int rows = 0;
		const auto home = baseLib::filesystem::getHomeDirectory();
		const auto tmp = std::filesystem::temp_directory_path() / ("pulpConfigTest-" + std::to_string(::getpid()));

		while (std::getline(in, line))
		{
			const auto c = split(line);
			const auto& k = c[0];
			if (k == "set" && c.size() >= 4)
			{
				++rows;
				const auto& type = c[1];
				std::string got;
				if (type == "int") got = configText::write(std::atoi(c[2].c_str()));
				else if (type == "bool") got = configText::write(c[2] == "1");
				else if (type == "double") got = configText::write(std::strtod(c[2].c_str(), nullptr));
				else if (type == "string") got = unesc(c[2]);
				check(got == unesc(c[3]), "set " + row(c) + " -> " + got);
			}
			else if (k == "dset" && c.size() >= 3)
			{
				++rows;
				const auto got = configText::write(std::strtod(c[1].c_str(), nullptr));
				check(got == c[2], "dset " + row(c) + " -> " + got);
			}
			else if (k == "get" && c.size() >= 6)
			{
				++rows;
				auto config = createConfigPulp({});
				if (c[1] != "<missing>")
					config->setValue("g", unesc(c[1]));
				const auto b0 = config->getBoolValue("g", false) ? "1" : "0";
				const auto b1 = config->getBoolValue("g", true) ? "1" : "0";
				const auto i = std::to_string(config->getIntValue("g", 7));
				const auto d = num(config->getDoubleValue("g", 7.5));
				check(b0 == c[2] && b1 == c[3] && i == c[4] && d == c[5], "get " + row(c) + " -> " + b0 + " " + b1 + " " + i + " " + d);
			}
			else if (k == "get" && c.size() == 3 && c[1] == "<missing-string>")
			{
				++rows;
				auto config = createConfigPulp({});
				check(config->getValue("g", "dflt") == unesc(c[2]), "get " + row(c));
			}
			else if (k == "dget" && c.size() >= 3)
			{
				++rows;
				const auto d = num(configText::readDouble(unesc(c[1]), 7.5));
				check(d == c[2], "dget " + row(c) + " -> " + d);
			}
			else if ((k == "dread" || k == "dzeros") && c.size() >= 3)
			{
				++rows;
				const std::string text = k == "dread" ? unesc(c[1]) : "0." + std::string(static_cast<size_t>(std::atoi(c[1].c_str())), '0') + "1";
				const auto d = num(configText::readDouble(text, 7.5));
				check(d == c[2], k + " " + row(c) + " -> " + d);
			}
			else if (k == "dparse-diff" && c.size() >= 4)
			{
				parseDiffs[c[1]] = c[2];
			}
			else if (k == "dparse" && c.size() >= 3)
			{
				parseCount = std::atoi(c[1].c_str());
				parseDiffCount = std::atoi(c[2].c_str());
			}
			else if (k == "legacy" && c.size() >= 3)
			{
				++rows;
				if (!_legacyHere)
					continue;
				const auto o = legacyConfig::optionsFor(c[1].c_str());
				auto got = legacyConfig::defaultFile(o);
				if (!home.empty() && got.rfind(home, 0) == 0)
					got = "~" + got.substr(home.back() == '/' ? home.size() - 1 : home.size());
				check(got == unesc(c[2]), "legacy " + row(c) + " -> " + got);
			}
			else if (k == "migrate" && c.size() >= 5)
			{
				++rows;
				std::error_code ec;
				const auto root = tmp / "migrate";
				std::filesystem::remove_all(root, ec);
				const auto oldFile = root / "old" / "App.settings";
				std::filesystem::create_directories(oldFile.parent_path());
				std::ofstream(oldFile) << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\n<PROPERTIES/>\n";
				const auto newFile = root / "new" / "Product.xml";
				if (c[1] == "new-folder-exists" || c[1] == "new-file-exists")
					std::filesystem::create_directories(newFile.parent_path());
				if (c[1] == "new-file-exists")
					std::ofstream(newFile) << "new";
				const auto used = legacyConfig::migrate(oldFile.string(), newFile.string());
				const std::string usedName = used == newFile.string() ? "new" : "old";
				const std::string newState = std::filesystem::is_regular_file(newFile) ? "file" : std::filesystem::is_directory(newFile) ? "directory" : "absent";
				const std::string oldState = std::filesystem::is_regular_file(oldFile) ? "kept" : "deleted";
				std::string content = "-";
				if (std::filesystem::is_regular_file(newFile))
				{
					std::ifstream f(newFile);
					std::string first;
					std::getline(f, first);
					content = first == "new" ? "new-content" : "old-content";
				}
				const bool contentOk = c.size() < 6 || content == c[5];
				check(usedName == c[2] && newState == c[3] && oldState == c[4] && contentOk,
					"migrate " + row(c) + " -> " + usedName + " " + newState + " " + oldState + " " + content);
				std::filesystem::remove_all(root, ec);
			}
		}
		// every random text: the original build's value where the table lists it, strtod's everywhere else (the main table only)
		if (_minRows > 0)
		{
			const auto texts = randomDecimalTexts();
			check(parseCount == static_cast<int>(texts.size()), "dparse count matches the generator");
			int listed = 0, wrong = 0;
			for (const auto& t : texts)
			{
				const auto it = parseDiffs.find(t);
				const auto expected = it != parseDiffs.end() ? it->second : num(std::strtod(t.c_str(), nullptr));
				if (it != parseDiffs.end())
					++listed;
				const auto got = num(configText::readDouble(t, 7.5));
				if (got != expected && ++wrong <= 20)
					std::printf("FAIL dparse %s -> %s, expected %s\n", t.c_str(), got.c_str(), expected.c_str());
			}
			check(listed == parseDiffCount, "every listed parse difference was generated (" + std::to_string(listed) + "/" + std::to_string(parseDiffCount) + ")");
			check(wrong == 0, "random decimal texts read as the JUCE build reads them (" + std::to_string(wrong) + " wrong)");
			rows += static_cast<int>(texts.size());
		}

		std::filesystem::remove_all(tmp);
		check(rows > _minRows, "table has rows (" + std::to_string(rows) + ")");
		std::printf("table: %d rows\n", rows);
	}

	// Upstream defects the Pulp build keeps, because both builds read the same files: each is a measured
	// behaviour of the original build's settings file (measured; the same defects are in the original)
	void checkUpstreamDefects()
	{
		auto config = createConfigPulp({});
		config->setValue("b", std::string("true"));
		check(!config->getBoolValue("b", true), "upstream defect kept: a stored \"true\" reads as false (bool is int != 0)");
		config->setValue("d", "0." + std::string(18, '0') + "1");
		check(config->getDoubleValue("d", 7.5) == 0.0, "upstream defect kept: a double reads from its first 18 digits (0.<18 zeros>1 is 0)");
		config->setValue("d", 3.1415926535897935e-05);
		check(config->getValue("d") == "0.00003141592653589793", "upstream defect kept: the writer's fixed text below 1e-3");
		check(config->getDoubleValue("d", 7.5) == 3.1415926535897e-05, "upstream defect kept: that text reads back with digits lost");
	}

	void checkTestProductFile()
	{
		check(legacyConfig::testProductFolder("/a/The Usual Suspects/NodalRed2x/") == "/a/The Usual Suspects/NodalRed2x.pulp/", "test product folder beside the original");
		check(legacyConfig::testProductFolder("/a/NodalRed2x") == "/a/NodalRed2x.pulp/", "test product folder without a trailing slash");
	}

#if GM_PULP_HAS_XML_PROPERTIES
	std::string readAll(const std::filesystem::path& _p)
	{
		std::ifstream in(_p, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	void checkFile()
	{
		namespace fs = std::filesystem;
		const auto dir = fs::temp_directory_path() / ("pulpConfigTestFile-" + std::to_string(::getpid()));
		fs::create_directories(dir);
		const auto file = dir / "Product.xml";

		{
			auto config = createConfigPulp(file.string());
			config->setValue("scale", 150.0);
			config->setValue("disclaimerSeen", true);
			config->setValue("latencyBlocks", 1);
			config->setValue("skinFile", std::string("n2xTrancy.rml"));
			check(config->saveIfNeeded(), "first save writes");
		}
		{
			auto config = createConfigPulp(file.string());
			check(config->getDoubleValue("scale", 0) == 150.0, "scale survives");
			check(config->getValue("scale") == "150.0", "scale text");
			check(config->getBoolValue("disclaimerSeen", false), "bool survives");
			check(config->getIntValue("latencyBlocks", 0) == 1, "int survives");
			check(config->getKeys() == std::vector<std::string>{"scale", "disclaimerSeen", "latencyBlocks", "skinFile"}, "file order kept");
			const auto before = fs::last_write_time(file);
			check(config->saveIfNeeded(), "unchanged save reports success");
			check(fs::last_write_time(file) == before, "unchanged save writes nothing");
		}

		// a file that does not parse is kept: never overwritten by a save
		const auto broken = dir / "Broken.xml";
		std::ofstream(broken) << "<PROPERTIES><VALUE name=\"a\" val=\"1\"";
		const auto brokenBytes = readAll(broken);
		{
			auto config = createConfigPulp(broken.string());
			check(!config->containsKey("a"), "broken file reads empty");
			config->setValue("x", 1);
			check(!config->saveIfNeeded(), "broken file is not saved over");
		}
		check(readAll(broken) == brokenBytes, "broken file bytes kept");
		std::error_code ec;
		fs::remove_all(dir, ec);
	}

	// A file the original wrote, copied into the Pulp lane's file: same values, the same bytes back when
	// nothing changes, and the original's bytes after the same change
	void checkOriginalWrittenFile(const std::filesystem::path& _receipts)
	{
		namespace fs = std::filesystem;
		const auto original = _receipts / "original-written.xml";
		const auto originalChanged = _receipts / "original-written-scale.xml";
		check(fs::is_regular_file(original) && fs::is_regular_file(originalChanged), "original-written files present in " + _receipts.string());
		if (!fs::is_regular_file(original))
			return;

		const auto dir = fs::temp_directory_path() / ("pulpConfigTestParity-" + std::to_string(::getpid()));
		fs::create_directories(dir);
		const auto file = dir / "NodalRed2x.pulp.xml";
		fs::copy_file(original, file, fs::copy_options::overwrite_existing);
		const auto originalBytes = readAll(original);
		{
			auto config = createConfigPulp(file.string());
			check(config->getDoubleValue("scale", 100) == 150.0, "parity: scale 150 from the original's file");
			check(config->getValue("skinFile") == "n2xTrancy.rml" && config->getValue("skinDisplayName") == "n2xTrancy" && config->getValue("skinFolder", "x").empty(), "parity: skin from the original's file");
			check(config->getIntValue("latencyBlocks", 1) == 2, "parity: latency blocks from the original's file");
			check(config->getBoolValue("disclaimerSeen", false), "parity: disclaimer flag from the original's file");
			config->setValue("scale", 150.0);	// the same value again, as the editor does on open
			check(config->saveIfNeeded(), "parity: unchanged save succeeds");
		}
		check(readAll(file) == originalBytes, "parity: unchanged save leaves the original's bytes");
		{
			auto config = createConfigPulp(file.string());
			config->setValue("scale", 125.0);
			check(config->saveIfNeeded(), "parity: changed save succeeds");
		}
		check(readAll(file) == readAll(originalChanged), "parity: after scale 125 the bytes are the original's after the same change");
		std::error_code ec;
		fs::remove_all(dir, ec);
	}
#endif
}

int main(const int _argc, char** _argv)
{
	restoreDenormals();
	{
		// the mode really is IEEE now: the smallest double times one is not flushed
		volatile double smallest = 4.9406564584124654e-324;
		volatile double times = smallest * 1.0;
		if (times == 0.0)
		{
			std::printf("FAIL denormals are still flushed to zero in this process\n");
			return 1;
		}
	}
	if (_argc < 2)
	{
		std::printf("usage: pulpConfigTest <config-table.tsv>\n");
		return 2;
	}

#ifdef __APPLE__
	constexpr bool macLegacy = true;
#else
	constexpr bool macLegacy = false;
#endif
	checkTable(_argv[1], macLegacy, 100);
	// the legacy rows measured on Linux (tools/pulp/n6b2-config/legacyPath.cpp), the second table where there is one
	if (_argc > 2)
	{
#ifdef __linux__
		checkTable(_argv[2], true, 0);
#else
		checkTable(_argv[2], false, 0);
#endif
	}
	checkUpstreamDefects();
	checkTestProductFile();
#if GM_PULP_HAS_XML_PROPERTIES
	checkFile();
	checkOriginalWrittenFile(std::filesystem::path(_argv[1]).parent_path());
	std::printf("settings file: XmlPropertiesFile\n");
#else
	std::printf("settings file: not in this build (memory only), file checks skipped\n");
#endif

	std::printf("%d checks, %d failed\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
