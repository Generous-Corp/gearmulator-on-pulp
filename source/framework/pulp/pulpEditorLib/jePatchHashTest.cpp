// JE-8086's patch hash, through the patch manager itself: a user patch dump built with jeLib's own header and
// footer goes through jeJucePlugin::PatchManager::initializePatch, and the hash it stores must be the standard
// MD5 digest (computed here with CommonCrypto, independent of baseLib) of the bytes the original build hashed: the
// dump without its header, command, address, checksum and F7. That the standard digest is what the original framework's MD5 gave
// is tools/pulp/n6b2-md5/md5Table.cpp. Data folders live under a temporary TUS_DATA_FOLDER; no editor is opened.

#include "configPulp.h"
#include "pulpMessageBox.h"

#include "jucePluginEditorLib/pluginProcessor.h"

#include "jePatchManager.h"
#include "jeLib/state.h"

#include <CommonCrypto/CommonDigest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

std::unique_ptr<pluginLib::Processor> gmCreateProcessor();

namespace
{
	int g_failures = 0;
	void check(const bool _ok, const std::string& _what)
	{
		std::printf("%s %s\n", _ok ? "ok  " : "FAIL", _what.c_str());
		if (!_ok)
			++g_failures;
	}

	std::string hex(const uint8_t* _d, size_t _n)
	{
		static const char* x = "0123456789abcdef";
		std::string s;
		for (size_t i = 0; i < _n; ++i) { s += x[_d[i] >> 4]; s += x[_d[i] & 15]; }
		return s;
	}
}

int main()
{
	namespace fs = std::filesystem;
	const auto root = fs::temp_directory_path() / ("pulpJePatchHashTest-" + std::to_string(::getpid()));
	fs::create_directories(root);
	setenv("TUS_DATA_FOLDER", root.string().c_str(), 1);
	genericUI::MessageBox::setHeadless(true);

	{
		auto base = gmCreateProcessor();
		auto* processor = dynamic_cast<jucePluginEditorLib::Processor*>(base.get());
		auto* pm = processor ? dynamic_cast<jeJucePlugin::PatchManager*>(processor->getPatchManager()) : nullptr;
		check(pm != nullptr, "the JE-8086 patch manager exists");
		if (!pm)
			return 1;

		// a user patch dump: jeLib's header for user patch 1 (the user patch area plus the patch's offset), a payload, the name, jeLib's footer (checksum, F7)
		auto dump = jeLib::State::createHeader(jeLib::SysexByte::CommandIdDataSet1, jeLib::SysexByte::DeviceIdDefault,
			jeLib::State::toAddress(static_cast<uint32_t>(jeLib::AddressArea::UserPatch) | static_cast<uint32_t>(jeLib::UserPatchArea::UserPatch001)));
		for (int i = 0; i < 240; ++i)
			dump.push_back(static_cast<uint8_t>((i * 37 + 11) & 0x7f));
		check(jeLib::State::setName(dump, "Gate Test Patch"), "the dump takes a name");
		jeLib::State::createFooter(dump);

		// what the original build hashed: everything between the address and the checksum
		const size_t headerSize = std::size(jeLib::g_sysexHeader) + 1 + 4;
		const std::vector<uint8_t> payload(dump.begin() + static_cast<std::ptrdiff_t>(headerSize), dump.end() - 2);
		uint8_t expected[CC_MD5_DIGEST_LENGTH];
		CC_MD5(payload.data(), static_cast<CC_LONG>(payload.size()), expected);

		auto patch = pm->initializePatch(pluginLib::patchDB::Data(dump.begin(), dump.end()), {});
		check(patch != nullptr, "initializePatch accepts the dump");
		if (patch)
		{
			// the name as jeLib reads it back (16 characters, padded)
			check(patch->name == jeLib::State::getName(dump).value_or("?") && patch->name.rfind("Gate Test Patch", 0) == 0, "its name: '" + patch->name + "'");
			const auto got = hex(patch->hash.data(), patch->hash.size());
			const auto want = hex(expected, sizeof(expected));
			check(patch->hash.size() == 16 && got == want, "its hash is the standard MD5 of the patch data: " + got + " (expected " + want + ")");
		}

		// control: a payload byte changed changes the hash
		auto changed = dump;
		changed[headerSize + 20] ^= 1;
		jeLib::State::updateChecksum(changed);
		auto other = pm->initializePatch(pluginLib::patchDB::Data(changed.begin(), changed.end()), {});
		check(other && patch && other->hash != patch->hash, "control: a changed payload byte changes the hash");
	}

	std::error_code ec;
	fs::remove_all(root, ec);
	std::printf("%s\n", g_failures ? "FAILED" : "all ok");
	return g_failures ? 1 : 0;
}
