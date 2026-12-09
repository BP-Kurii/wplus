# The translations as users get them: the .ts files without <location> lines (paths of
# w+'s sources), a starting point for their own. cmake -DIN=<dir> -DOUT=<dir> -P StripTsLocations.cmake
file(GLOB _ts "${IN}/wplus_*.ts")
file(MAKE_DIRECTORY "${OUT}")
foreach(_file IN LISTS _ts)
    get_filename_component(_name "${_file}" NAME)
    if(_name STREQUAL "wplus_en.ts")
        continue() # only the English plural forms
    endif()
    file(READ "${_file}" _text)
    string(REGEX REPLACE "[ \t]*<location [^>]*/>\r?\n" "" _text "${_text}")
    file(WRITE "${OUT}/${_name}.tmp" "${_text}")
    file(COPY_FILE "${OUT}/${_name}.tmp" "${OUT}/${_name}" ONLY_IF_DIFFERENT)
    file(REMOVE "${OUT}/${_name}.tmp")
endforeach()
