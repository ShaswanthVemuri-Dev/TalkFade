cmake_minimum_required(VERSION 3.21)

project(TalkFade VERSION 1.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

add_executable(TalkFadeLogicTests tests/quiet_gate_test.cpp)
target_include_directories(TalkFadeLogicTests PRIVATE src)
add_test(NAME TalkFadeLogicTests COMMAND TalkFadeLogicTests)

if(WIN32)
    enable_language(RC)
    add_executable(TalkFade WIN32
        src/main.cpp
        src/fade_curve.h
        src/quiet_gate.h
        src/timing_options.h
        resources/app.rc
    )
    target_compile_definitions(TalkFade PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
    )
    target_compile_options(TalkFade PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<CXX_COMPILER_ID:MSVC>:/permissive->
        $<$<CXX_COMPILER_ID:MSVC>:/EHsc>
        $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
        $<$<CXX_COMPILER_ID:MSVC>:/guard:cf>
    )
    target_link_options(TalkFade PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/guard:cf>)
    target_link_libraries(TalkFade PRIVATE
        advapi32
        comctl32
        dwmapi
        gdi32
        ole32
        oleaut32
        runtimeobject
        shell32
        user32
        uuid
        uxtheme
        winmm
    )
endif()
