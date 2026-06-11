cmake_minimum_required(VERSION 3.25)

project(NoteEditor LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

add_executable(Note WIN32
    src/main.cpp
    src/app.rc
)

target_compile_definitions(Note PRIVATE
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
)

if(MSVC)
    target_compile_options(Note PRIVATE /W4 /permissive- /utf-8)
    set_property(TARGET Note PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

target_link_libraries(Note PRIVATE
    comctl32
    comdlg32
    gdi32
    user32
    shell32
    ole32
)
