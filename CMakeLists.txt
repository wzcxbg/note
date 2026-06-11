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

find_program(ISCC_EXECUTABLE
    NAMES ISCC.exe iscc.exe
    HINTS
        "$ENV{LOCALAPPDATA}/Programs/Inno Setup 6"
        "C:/Program Files (x86)/Inno Setup 6"
        "C:/Program Files/Inno Setup 6"
)

if(ISCC_EXECUTABLE)
    add_custom_target(installer
        COMMAND "${ISCC_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/installer/Note.iss"
        DEPENDS Note
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        COMMENT "Building Note installer with Inno Setup"
        VERBATIM
    )
else()
    message(WARNING "Inno Setup Compiler (ISCC.exe) was not found. Install Inno Setup 6 or add ISCC.exe to PATH to enable the 'installer' target.")
    add_custom_target(installer
        COMMAND "${CMAKE_COMMAND}" -E echo "Inno Setup Compiler (ISCC.exe) was not found. Install Inno Setup 6 or add ISCC.exe to PATH."
        COMMAND "${CMAKE_COMMAND}" -E false
        COMMENT "Inno Setup Compiler not found"
        VERBATIM
    )
endif()
