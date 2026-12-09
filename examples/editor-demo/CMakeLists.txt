# A separate project that uses the installed w+ libraries, to show (and check)
# that the editor widget can be used outside w+:
#   cmake -S examples/editor-demo -B build/editor-demo -DCMAKE_PREFIX_PATH="<w+ install dir>;<Qt dir>"
cmake_minimum_required(VERSION 3.25)
project(wplus_editor_demo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(WPlus 0.1 REQUIRED)

add_executable(editor_demo main.cpp)
target_link_libraries(editor_demo PRIVATE WPlus::editor)
