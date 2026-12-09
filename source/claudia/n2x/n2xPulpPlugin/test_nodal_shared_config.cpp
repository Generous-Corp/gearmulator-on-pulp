// The shared settings file (nodal_shared_config.hpp) against the original's
// own format: fixtures/nodal_config_original.xml is a copy of a NodalRed2x.xml
// the original wrote (framework PropertiesFile, CRLF). The tests run on copies in a
// scratch folder, never on a user's file.

#include "nodal_shared_config.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace pulp_importer_native_nodal;

namespace {

int failures = 0;
void check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    ++failures;
  }
}

std::string read(const std::filesystem::path& path) {
  return nodal_read_text_file(path).value_or(std::string("<missing>"));
}

void write(const std::filesystem::path& path, const std::string& text) {
  std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

int count_backups(const std::filesystem::path& dir) {
  int n = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir))
    if (entry.path().filename().string().find(".pulp-backup-") != std::string::npos) ++n;
  return n;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: test_nodal_shared_config <fixtures dir>\n";
    return 2;
  }
  const std::filesystem::path fixtures = argv[1];
  const auto original = read(fixtures / "nodal_config_original.xml");
  check(original.find("<PROPERTIES>") != std::string::npos, "fixture loaded");

  const auto dir = std::filesystem::temp_directory_path() / "pulp-nodal-shared-config-test";
  std::error_code error;
  std::filesystem::remove_all(dir, error);
  std::filesystem::create_directories(dir);
  const auto path = dir / "NodalRed2x.xml";
  setenv("PULP_NODAL_CONFIG_PATH", path.c_str(), 1);

  // The original's file parses and reads as the original reads it.
  write(path, original);
  check(nodal_config_get("skinFile") == std::optional<std::string>("n2xTrancy.rml"), "string value");
  check(nodal_config_get_double("scale") == 100.0, "double value");
  check(nodal_config_get_bool("disclaimerSeen", false), "bool value");
  check(!nodal_config_get("missing"), "missing key");
  check(nodal_config_get_bool("missing", true), "bool fallback");

  // Changing one value rewrites only that value's bytes and backs the file up once.
  check(nodal_config_set_double("scale", 125.0), "set existing key");
  {
    auto expected = original;
    expected.replace(expected.find("val=\"100.0\""), 11, "val=\"125.0\"");
    check(read(path) == expected, "only the changed value differs");
  }
  check(count_backups(dir) == 1, "first write backs up");
  check(read(nodal_shared_config_log().backup) == original, "the backup is the file before the write");
  check(!std::filesystem::exists(path.string() + ".pulp-tmp"), "no temporary file left");

  // A new key is a new line before </PROPERTIES>, in the file's own CRLF layout.
  const auto before_new = read(path);
  check(nodal_config_set_bool("allow_advanced_options", true), "set new key");
  {
    auto expected = before_new;
    expected.insert(expected.find("</PROPERTIES>"), "  <VALUE name=\"allow_advanced_options\" val=\"1\"/>\r\n");
    check(read(path) == expected, "new key appended in the original's layout");
  }
  check(nodal_config_get_bool("allow_advanced_options", false), "new key reads back");
  check(count_backups(dir) == 1, "one backup per process");

  // Values with markup and control characters round-trip as framework escapes them.
  const std::string tricky = "a&b<c>\"d' e\nf";
  check(nodal_config_set("tricky", tricky), "set tricky");
  check(nodal_config_get("tricky") == std::optional<std::string>(tricky), "tricky round-trips");
  check(read(path).find("a&amp;b&lt;c&gt;&quot;d' e&#10;f") != std::string::npos, "escaped like JUCE");

  // Keys this code does not know and values that hold XML are kept as they are.
  const std::string rich =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<PROPERTIES>\r\n"
      "  <VALUE name=\"recentFiles\"><RECENT><FILE path=\"/a &amp; b\"/><FILE path='x'/></RECENT></VALUE>\r\n"
      "  <!-- written by hand -->\r\n"
      "  <VALUE name='quoted' val='one &#x41;'/>\r\n"
      "  <VALUE name=\"scale\" val=\"150.0\"/>\r\n"
      "</PROPERTIES>\r\n";
  write(path, rich);
  check(nodal_config_get("quoted") == std::optional<std::string>("one A"), "single quotes and hex entity");
  check(!nodal_config_get("recentFiles"), "an XML value has no text value");
  check(nodal_config_set_double("scale", 200.0), "set beside an XML value");
  {
    auto expected = rich;
    expected.replace(expected.find("val=\"150.0\""), 11, "val=\"200.0\"");
    check(read(path) == expected, "XML value, comment and quoting kept byte for byte");
  }
  check(!nodal_config_set("recentFiles", "x"), "a value holding XML is never overwritten");

  // A file that does not parse is never written over.
  for (const std::string bad : {
           std::string("<PROPERTIES>\r\n  <VALUE name=\"scale\" val=\"100.0\">\r\n</PROPERTIES>\r\n"),
           std::string("<PROPERTIES>\r\n  <VALUE val=\"1\"/>\r\n</PROPERTIES>\r\n"),
           std::string("<SETTINGS>\r\n</SETTINGS>\r\n"),
           std::string("<PROPERTIES>\r\n  <VALUE name=\"a\" val=\"&bogus;\"/>\r\n</PROPERTIES>\r\n"),
           std::string("<PROPERTIES>\r\n  <OTHER name=\"a\"/>\r\n</PROPERTIES>\r\n"),
           std::string("<PROPERTIES>\r\n</PROPERTIES>\r\ntrailing"),
           std::string("")}) {
    write(path, bad);
    check(!nodal_config_set_double("scale", 75.0), "unparseable file refused: " + bad);
    check(read(path) == bad, "unparseable file untouched");
    check(!nodal_shared_config_log().last_error.empty(), "the refusal says why");
    check(!nodal_config_get("scale"), "nothing read from an unparseable file");
  }

  // The framework writes a file without keys as <PROPERTIES/>.
  write(path, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<PROPERTIES/>\r\n");
  check(nodal_config_set_double("scale", 65.0), "write into an empty root");
  check(read(path) ==
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<PROPERTIES>\r\n"
            "  <VALUE name=\"scale\" val=\"65.0\"/>\r\n</PROPERTIES>\r\n",
        "empty root opened");

  // A missing file is created in the original's layout.
  std::filesystem::remove(path);
  check(nodal_config_set_double("scale", 85.0), "create");
  check(read(path) ==
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n\r\n<PROPERTIES>\r\n"
            "  <VALUE name=\"scale\" val=\"85.0\"/>\r\n</PROPERTIES>\r\n",
        "created in the original's layout");
  check(nodal_config_set_double("scale", 137.5) && nodal_config_get("scale") == std::optional<std::string>("137.5"),
        "a fraction keeps its digits");

  std::filesystem::remove_all(dir, error);
  if (failures == 0) std::cout << "native_nodal_shared_config_test: PASS\n";
  return failures == 0 ? 0 : 1;
}
