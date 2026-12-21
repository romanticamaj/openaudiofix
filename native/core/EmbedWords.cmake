# Turn a binary file into a C++ source that defines it as an array of 32-bit words.
#
#   cmake -DINPUT=<file> -DOUTPUT=<file.cpp> -DNAMESPACE=<a::b> -DSYMBOL=<name> -P EmbedWords.cmake
#
# The file is read as little-endian words, so its length must be a multiple of four bytes. The source
# defines `const std::uint32_t <name>[]` and `const std::size_t <name>Words` in the namespace. Word values,
# not bytes, are written: the array is the same on a big-endian target.
foreach(required INPUT OUTPUT NAMESPACE SYMBOL)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "EmbedWords.cmake needs -D${required}=...")
    endif()
endforeach()

file(READ "${INPUT}" hex HEX)
string(LENGTH "${hex}" digits)
math(EXPR rest "${digits} % 8")
if(rest)
    message(FATAL_ERROR "${INPUT} is not a whole number of 32-bit words")
endif()
math(EXPR words "${digits} / 8")
string(REGEX REPLACE "(..)(..)(..)(..)" "0x\\4\\3\\2\\1u," body "${hex}")
string(REGEX REPLACE "(0x........u,0x........u,0x........u,0x........u,0x........u,0x........u,0x........u,0x........u,)"
    "\\1\n" body "${body}")
get_filename_component(name "${INPUT}" NAME)
file(WRITE "${OUTPUT}" "// Generated from ${name} by EmbedWords.cmake. Do not edit.
#include <cstddef>
#include <cstdint>

namespace ${NAMESPACE} {
extern const std::uint32_t ${SYMBOL}[];
extern const std::size_t ${SYMBOL}Words;
const std::uint32_t ${SYMBOL}[] = {
${body}
};
const std::size_t ${SYMBOL}Words = ${words};
} // namespace ${NAMESPACE}
")
