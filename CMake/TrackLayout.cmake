# With a localized MSVC /showIncludes prefix, different IDE/shell encodings
# can leave stale object files. Give producers and consumers the same ABI key.
function(heisenberg_track_layout definition)
    cmake_parse_arguments(PARSE_ARGV 1 layout "" "" "HEADERS;TARGETS")
    set(hashes "")
    foreach(header IN LISTS layout_HEADERS)
        get_filename_component(path "${header}" ABSOLUTE)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
        file(SHA256 "${path}" hash)
        string(APPEND hashes "${hash}")
    endforeach()

    string(SHA256 digest "${hashes}")
    foreach(target IN LISTS layout_TARGETS)
        target_compile_definitions(${target} PUBLIC ${definition}="${digest}")
    endforeach()
endfunction()
