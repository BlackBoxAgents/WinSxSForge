cmake_minimum_required(VERSION 3.28)
project(WinSxSForge CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/$<CONFIG>)
add_compile_options(/W4 /WX /permissive- /utf-8 /Zi /MP /guard:cf)
# The .pdb files read the dumps that users send. Without the path of this PC in the program
add_link_options(/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO /PDBALTPATH:%_PDB%)
# DLLs of Windows come from System32 and never from the folder of the program, where somebody could have put others
add_link_options(/DEPENDENTLOADFLAG:0x800 /GUARD:CF /CETCOMPAT)
add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)

file(GLOB CORE_SOURCES CONFIGURE_DEPENDS core/*.cpp)
set(FORGE_STUBS "" CACHE STRING "Sources that stand in for parts of core that are not there yet. Only for work on the window")
add_library(core STATIC ${CORE_SOURCES} ${FORGE_STUBS})
target_include_directories(core PUBLIC core)
target_include_directories(core SYSTEM PUBLIC third_party/wimlib)
target_link_libraries(core PUBLIC bcrypt winhttp ole32 virtdisk cabinet delayimp rstrtmgr wintrust crypt32 ${CMAKE_SOURCE_DIR}/third_party/wimlib/libwim.lib)
target_link_options(core PUBLIC /DELAYLOAD:libwim-15.dll)          # lives in Tools, loaded by full path in wim.cpp

file(GLOB TEST_SOURCES CONFIGURE_DEPENDS tests/test_*.cpp)
add_executable(forge_tests tests/unit.cpp ${TEST_SOURCES} gui/model.cpp gui/jobs.cpp gui/diag.cpp gui/flow.cpp gui/tasks.cpp gui/worker.cpp gui/ai.cpp gui/aipipe.cpp)
target_include_directories(forge_tests PRIVATE gui)
target_link_libraries(forge_tests PRIVATE core msdelta dbghelp oleaut32 shlwapi)       # CreateDeltaB makes the test deltas

add_executable(forge_cli cli/main.cpp)
target_link_libraries(forge_cli PRIVATE core)

file(GLOB GUI_SOURCES CONFIGURE_DEPENDS gui/*.cpp)
add_executable(WinSxSForge WIN32 ${GUI_SOURCES} gui/app.rc gui/app.manifest)
target_link_libraries(WinSxSForge PRIVATE core comctl32 shell32 dbghelp dwmapi uxtheme gdiplus)

# Ships next to the programs. UpdateCompression.dll does not: Windows has it
file(GLOB TOOL_DLLS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/../Tools/libwim-15.dll)
if(TOOL_DLLS)
    foreach(t forge_tests forge_cli WinSxSForge)
        add_custom_command(TARGET ${t} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:${t}>/Tools
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TOOL_DLLS} $<TARGET_FILE_DIR:${t}>/Tools)
    endforeach()
endif()
target_compile_definitions(forge_tests PRIVATE FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
