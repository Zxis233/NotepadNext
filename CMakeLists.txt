cmake_minimum_required(VERSION 3.21)

project(NotepadNext
    VERSION 0.15
    DESCRIPTION "Cross-platform text editor"
    LANGUAGES CXX
)

set(APP_DISTRIBUTION "" CACHE STRING "Distribution type")
string(TIMESTAMP CURRENT_YEAR "%Y")
set(APP_COPYRIGHT "Copyright 2019-${CURRENT_YEAR} Justin Dailey")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_definitions(SCI_OWNREGEX)

if(MSVC)
    # https://stackoverflow.com/questions/78598141/first-stdmutexlock-crashes-in-application-built-with-latest-visual-studio
    add_compile_definitions(_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
    add_compile_options(/guard:cf)
    add_link_options(/guard:cf)
endif()

if(UNIX AND NOT APPLE)
    add_compile_options(-fstack-protector-strong -D_FORTIFY_SOURCE=2)
    add_link_options(-Wl,-z,relro -Wl,-z,now)
endif()

find_package(Qt6
    REQUIRED
        COMPONENTS
            Core
            Gui
            Widgets
            Network
            PrintSupport
            Core5Compat
)

set(CMAKE_AUTORCC ON)
qt_standard_project_setup()

set(CPM_SOURCE_CACHE "${CMAKE_SOURCE_DIR}/.cpm-cache" CACHE PATH "CPM source cache directory")

add_subdirectory(thirdparty)
option(NOTEPADNEXT_BUILD_LARGE_FILE_TESTS "Build large-file GUI integration tests" OFF)
if(NOTEPADNEXT_BUILD_LARGE_FILE_TESTS)
    enable_testing()
endif()
add_subdirectory(src)

option(NOTEPADNEXT_BUILD_TAB_TESTS "Build document tab layout tests" OFF)
if(NOTEPADNEXT_BUILD_TAB_TESTS)
    enable_testing()
    add_subdirectory(tests/tabs)
endif()

option(NOTEPADNEXT_BUILD_SEARCH_TESTS "Build search text regression tests" OFF)
if(NOTEPADNEXT_BUILD_SEARCH_TESTS)
    enable_testing()
    add_executable(SearchTextTests tests/search/SearchTextTests.cpp)
    target_include_directories(SearchTextTests PRIVATE src)
    target_link_libraries(SearchTextTests PRIVATE Qt6::Core)
    add_test(NAME SearchTextTests COMMAND SearchTextTests)
endif()

option(NOTEPADNEXT_BUILD_FORMAT_TESTS "Build indentation and line ending tests" OFF)
if(NOTEPADNEXT_BUILD_FORMAT_TESTS)
    enable_testing()
    add_executable(DocumentFormatTests tests/indentation/DocumentFormatTests.cpp src/DocumentFormat.cpp)
    target_include_directories(DocumentFormatTests PRIVATE src thirdparty/scintilla/include)
    target_link_libraries(DocumentFormatTests PRIVATE Qt6::Core)
    add_test(NAME DocumentFormatTests COMMAND DocumentFormatTests)
endif()

include(${CMAKE_SOURCE_DIR}/cmake/Packaging.cmake)
