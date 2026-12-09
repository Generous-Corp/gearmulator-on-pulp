# Script mode: turns a list of files into a C++ header and source that embed them.
#
#   cmake -DGM_BD_NAMESPACE=<ns> -DGM_BD_HEADER=<header name> -DGM_BD_OUT_DIR=<dir>
#         -DGM_BD_LIST=<file listing one absolute input path per line>
#         -P PulpBinaryDataGenerate.cmake
#
# Writes <dir>/<header name> and <dir>/BinaryData1.cpp. Each input becomes a byte array
# followed by one zero byte that its size does not count, so text can be read as a C string.
# Resources keep the order of the list. A file is only rewritten when its text changes, so
# an unchanged resource set does not trigger recompiles.
#
# Resource names: ASCII letters and digits are kept, '.', '_' and ' ' become '_', anything
# else is dropped. A name that would start with a digit gets a leading '_', an empty one
# becomes "resource", a name that is a C++ keyword or collides with a name this file
# declares itself gets a trailing '_' ("new" -> "new_"), and a name already taken gets
# 2, 3... appended ("a_png2").

cmake_minimum_required(VERSION 3.16)

foreach(_required GM_BD_NAMESPACE GM_BD_HEADER GM_BD_OUT_DIR GM_BD_LIST)
	if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
		message(FATAL_ERROR "PulpBinaryDataGenerate: ${_required} is not set")
	endif()
endforeach()

# Names an identifier must not take: C++ keywords and alternative tokens, and the names
# the generated files declare in the same namespace (plus the byte arrays, bytes0, bytes1...).
set(_gmBdReservedNames
	alignas alignof and and_eq asm auto bitand bitor bool break case catch char char8_t
	char16_t char32_t class compl concept const const_cast consteval constexpr constinit
	continue co_await co_return co_yield decltype default delete do double dynamic_cast
	else enum explicit export extern false float for friend goto if inline int long
	mutable namespace new noexcept not not_eq nullptr operator or or_eq private protected
	public register reinterpret_cast requires return short signed sizeof static
	static_assert static_cast struct switch template this thread_local throw true try
	typedef typeid typename union unsigned using virtual void volatile wchar_t while xor
	xor_eq
	namedResourceList namedResourceListSize originalFilenames getNamedResource
	getNamedResourceOriginalFilename Entry entries indexOf)

# Bytes per line in the generated arrays, as a pattern over the hex dump.
string(REPEAT "[0-9a-f][0-9a-f]" 16 _lineOfHex)

function(_gm_bd_make_name filename outVar)
	set(_name "")
	string(LENGTH "${filename}" _len)
	math(EXPR _last "${_len} - 1")
	if(_len GREATER 0)
		foreach(_i RANGE 0 ${_last})
			string(SUBSTRING "${filename}" ${_i} 1 _c)
			if(_c MATCHES "^[A-Za-z0-9]$")
				string(APPEND _name "${_c}")
			elseif(_c STREQUAL "." OR _c STREQUAL "_" OR _c STREQUAL " ")
				string(APPEND _name "_")
			endif()
		endforeach()
	endif()
	if(_name STREQUAL "")
		set(_name "resource")
	elseif(_name MATCHES "^[0-9]")
		set(_name "_${_name}")
	endif()
	if(_name IN_LIST _gmBdReservedNames OR _name MATCHES "^bytes[0-9]+$")
		string(APPEND _name "_")
	endif()
	set(${outVar} "${_name}" PARENT_SCOPE)
endfunction()

# Quotes text as a C++ string literal. Bytes other than '\\' and '"' are kept as they are,
# so UTF-8 names stay UTF-8.
function(_gm_bd_quote text outVar)
	string(REPLACE "\\" "\\\\" text "${text}")
	string(REPLACE "\"" "\\\"" text "${text}")
	set(${outVar} "\"${text}\"" PARENT_SCOPE)
endfunction()

function(_gm_bd_write_if_changed path content)
	if(EXISTS "${path}")
		file(READ "${path}" _old)
		if(_old STREQUAL content)
			return()
		endif()
	endif()
	file(WRITE "${path}" "${content}")
endfunction()

file(STRINGS "${GM_BD_LIST}" _inputs)
set(_files "")
foreach(_in IN LISTS _inputs)
	if(NOT _in STREQUAL "")
		if(_in MATCHES ";")
			message(FATAL_ERROR "PulpBinaryDataGenerate: input paths containing semicolons are unsupported; encode them before generation")
		endif()
		list(APPEND _files "${_in}")
	endif()
endforeach()
list(LENGTH _files _count)
if(_count EQUAL 0)
	message(FATAL_ERROR "PulpBinaryDataGenerate: ${GM_BD_LIST} names no files")
endif()

set(_ns "${GM_BD_NAMESPACE}")
set(_decls "")
set(_arrays "")
set(_pointers "")
set(_nameList "")
set(_fileList "")
set(_table "")
set(_taken "")
set(_index 0)

foreach(_path IN LISTS _files)
	if(NOT EXISTS "${_path}" OR IS_DIRECTORY "${_path}")
		message(FATAL_ERROR "PulpBinaryDataGenerate: cannot read ${_path}")
	endif()

	get_filename_component(_original "${_path}" NAME)
	_gm_bd_make_name("${_original}" _name)
	set(_base "${_name}")
	set(_suffix 2)
	while("${_name}" IN_LIST _taken OR "${_name}Size" IN_LIST _taken)
		set(_name "${_base}${_suffix}")
		math(EXPR _suffix "${_suffix} + 1")
	endwhile()
	list(APPEND _taken "${_name}" "${_name}Size")

	file(SIZE "${_path}" _size)
	file(READ "${_path}" _hex HEX)

	# "0a1b..." -> lines of "0x0a,0x1b,...". The terminating zero is added below.
	string(REGEX REPLACE "(${_lineOfHex})" "\\1\n\t" _bytes "${_hex}")
	string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_bytes}")

	_gm_bd_quote("${_name}" _quotedName)
	_gm_bd_quote("${_original}" _quotedFile)

	string(APPEND _decls
		"\textern const char* ${_name};\n"
		"\tconst int ${_name}Size = ${_size};\n\n")
	string(APPEND _arrays
		"\tconst unsigned char bytes${_index}[] =\n\t{\n\t${_bytes}0\n\t};\n\n")
	string(APPEND _pointers "const char* ${_name} = reinterpret_cast<const char*>(bytes${_index});\n")
	string(APPEND _nameList "\t${_quotedName},\n")
	string(APPEND _fileList "\t${_quotedFile},\n")
	string(APPEND _table "\t\t{ &${_name}, ${_name}Size },\n")

	math(EXPR _index "${_index} + 1")
endforeach()

set(_header "// Generated by PulpBinaryDataGenerate.cmake. Edits are overwritten on the next build.

#pragma once

namespace ${_ns}
{
${_decls}\t// Resource names, their original file names (same order) and lookup by name.
\tconst int namedResourceListSize = ${_count};
\textern const char* namedResourceList[];
\textern const char* originalFilenames[];

\t// Returns the data of the named resource and stores its size, or returns nullptr
\t// and stores 0 when there is no resource of that name.
\tconst char* getNamedResource (const char* resourceNameUTF8, int& dataSizeInBytes);

\t// Returns the original file name of the named resource, or nullptr.
\tconst char* getNamedResourceOriginalFilename (const char* resourceNameUTF8);
}
")

set(_source "// Generated by PulpBinaryDataGenerate.cmake. Edits are overwritten on the next build.

#include \"${GM_BD_HEADER}\"

#include <cstring>

namespace ${_ns}
{
namespace
{
${_arrays}}

${_pointers}
const char* namedResourceList[] =
{
${_nameList}};

const char* originalFilenames[] =
{
${_fileList}};

namespace
{
\tstruct Entry
\t{
\t\tconst char* const* data;
\t\tint size;
\t};

\tconst Entry entries[] =
\t{
${_table}\t};

\tint indexOf (const char* name)
\t{
\t\tif (name == nullptr)
\t\t\treturn -1;
\t\tfor (int i = 0; i < namedResourceListSize; ++i)
\t\t\tif (std::strcmp (name, namedResourceList[i]) == 0)
\t\t\t\treturn i;
\t\treturn -1;
\t}
}

const char* getNamedResource (const char* resourceNameUTF8, int& dataSizeInBytes)
{
\tconst int i = indexOf (resourceNameUTF8);
\tif (i < 0)
\t{
\t\tdataSizeInBytes = 0;
\t\treturn nullptr;
\t}
\tdataSizeInBytes = entries[i].size;
\treturn *entries[i].data;
}

const char* getNamedResourceOriginalFilename (const char* resourceNameUTF8)
{
\tconst int i = indexOf (resourceNameUTF8);
\treturn i < 0 ? nullptr : originalFilenames[i];
}
}
")

file(MAKE_DIRECTORY "${GM_BD_OUT_DIR}")
_gm_bd_write_if_changed("${GM_BD_OUT_DIR}/${GM_BD_HEADER}" "${_header}")
_gm_bd_write_if_changed("${GM_BD_OUT_DIR}/BinaryData1.cpp" "${_source}")
