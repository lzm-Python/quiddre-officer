cmake_minimum_required(VERSION 3.20)
project(QuiddreOfficer C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(SOURCES src/main.c src/qdoc.c src/qref.c src/qsl.c src/layout.c src/docx.c)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/build/icon.ico)
    list(APPEND SOURCES src/app.rc)
endif()

add_executable(QuiddreOfficer WIN32 ${SOURCES})

target_include_directories(QuiddreOfficer PRIVATE src)

if(MINGW)
    target_link_libraries(QuiddreOfficer PRIVATE gdi32 user32 shell32 comdlg32 imm32 ole32 oleaut32 uuid windowscodecs msimg32)
    target_link_options(QuiddreOfficer PRIVATE -municode -mwindows -static)
elseif(MSVC)
    target_link_libraries(QuiddreOfficer PRIVATE gdi32 user32 shell32 comdlg32 imm32 ole32 oleaut32 uuid windowscodecs msimg32)
    target_link_options(QuiddreOfficer PRIVATE /SUBSYSTEM:WINDOWS)
endif()

