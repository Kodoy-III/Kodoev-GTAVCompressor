cmake_minimum_required(VERSION 3.15)
project(KodoevGTAVCompressor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ragekit/CMakeLists.txt")
    add_subdirectory(ragekit)
else()
    include(FetchContent)
    FetchContent_Declare(
        ragekit
        GIT_REPOSITORY https://github.com/RatPrez/ragekit.git
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(ragekit)
endif()

add_compile_options($<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_executable(GTA5Compressor WIN32 src/gui_refactored.cpp)

target_include_directories(GTA5Compressor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(GTA5Compressor PRIVATE
    ragekit::ragekit
    comctl32
    comdlg32
    advapi32
    shell32
    ole32
    gdi32
    user32
    dwmapi
    uxtheme
)
