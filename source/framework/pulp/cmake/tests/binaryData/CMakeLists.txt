# Compares gm_pulp_binary_data with juce_add_binary_data over the same files: identifiers, sizes, original file
# names, lookups and every data byte. Needs the framework tree, so it is part of the build only when framework is.
cmake_minimum_required(VERSION 3.20)

set(_dataDir ${CMAKE_SOURCE_DIR}/source/framework/juce/jucePluginData)
set(_odd ${CMAKE_CURRENT_BINARY_DIR}/odd)
file(MAKE_DIRECTORY ${_odd}/a ${_odd}/b)
# names that exercise the identifier rules: digits first, spaces, camel case, a C++ keyword, a duplicate name
file(WRITE "${_odd}/2 odd name.TXT" "digits and a space\n")
file(WRITE "${_odd}/camelCaseName.bin" "camel")
file(WRITE "${_odd}/new" "keyword")
file(WRITE "${_odd}/a/dup.txt" "first")
file(WRITE "${_odd}/b/dup.txt" "second")
file(WRITE "${_odd}/empty.bin" "")
file(WRITE "${_odd}/with-dash_and.dots.v2.rml" "<rml/>\n")
set(_files
	${_dataDir}/check.png ${_dataDir}/tus_default.rcss ${_dataDir}/tus_settings.rml
	${_dataDir}/Roboto-VariableFont_wdth_wght.ttf
	"${_odd}/2 odd name.TXT" ${_odd}/camelCaseName.bin ${_odd}/new ${_odd}/a/dup.txt ${_odd}/b/dup.txt
	${_odd}/empty.bin ${_odd}/with-dash_and.dots.v2.rml)

juce_add_binary_data(pulpBdReference NAMESPACE refData HEADER_NAME refData.h SOURCES ${_files})
gm_pulp_binary_data(pulpBdGenerated NAMESPACE genData HEADER_NAME genData.h SOURCES ${_files})

add_executable(pulpBinaryDataEquivalence compare.cpp)
target_link_libraries(pulpBinaryDataEquivalence PRIVATE pulpBdReference pulpBdGenerated)
add_test(NAME pulp_binarydata_equivalence COMMAND pulpBinaryDataEquivalence)
