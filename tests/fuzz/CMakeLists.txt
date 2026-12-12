# Fuzzing (tools/fuzz/run_fuzz.py): the targets in FuzzTargets.cpp read inputs the way w+ reads
# files from someone else. wplus_fuzz_replay runs their seeds and every input that once failed
# (findings/<target>/) in every build; the libFuzzer program itself only with WPLUS_BUILD_FUZZERS
# (preset linux-fuzz: clang, ASan, UBSan).
add_library(wplus_fuzz_targets STATIC FuzzTargets.cpp FuzzTargets.h)
target_link_libraries(wplus_fuzz_targets PUBLIC wplus_core wplus_builtin_plugins)
target_include_directories(wplus_fuzz_targets PRIVATE "${PROJECT_SOURCE_DIR}/src")

add_executable(wplus_fuzz_replay replay_main.cpp)
target_link_libraries(wplus_fuzz_replay PRIVATE wplus_fuzz_targets)
set(seeds)
foreach(seed IN ITEMS
        archive=archives binary=binary-formats executable=binary-formats executable=disassembly executable=hashes
        disassembler=disassembly encoding=samples text=samples text=api text=markdown-demo languages=languages
        yara=languages template=templates)
    string(REPLACE "=" ";" parts "${seed}")
    list(GET parts 0 target)
    list(GET parts 1 folder)
    list(APPEND seeds "${target}=${PROJECT_SOURCE_DIR}/assets-test/${folder}")
endforeach()
add_test(NAME wplus_fuzz_replay COMMAND wplus_fuzz_replay "${CMAKE_CURRENT_SOURCE_DIR}/findings" ${seeds})
set_tests_properties(wplus_fuzz_replay PROPERTIES TIMEOUT 900
    ENVIRONMENT_MODIFICATION "WPLUS_DICTIONARY_DIR=set:none;WPLUS_SCHEMA_DIR=set:none;WPLUS_NO_NETWORK=set:1;WPLUS_ARCHIVE_TOOLS=set:none")
if(WIN32)
    set_property(TEST wplus_fuzz_replay APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")
endif()

if(WPLUS_BUILD_FUZZERS)
    add_executable(wplus_fuzz fuzz_main.cpp)
    target_link_libraries(wplus_fuzz PRIVATE wplus_fuzz_targets)
    target_link_options(wplus_fuzz PRIVATE -fsanitize=fuzzer)
endif()
