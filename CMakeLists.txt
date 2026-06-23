cmake_minimum_required(VERSION 3.15)
project(ScciFmEngine LANGUAGES CXX)

# =========================================================
# 本プロジェクトは2つの異なるビットネスの成果物を生成する。
#   - ScciFmEngine.dll / .lib  : 64bit (PE32+)  ライブラリ本体
#   - scci_bridge32.exe        : 32bit (PE32)   scci.dllブリッジ
#
# scci.dll が32bitバイナリのため、CMakeの1回の構成では
# 両方を同時に作れない。ビルド方法は2通り選べる。
#
# ---- 方式A: Visual Studio IDEで完結させる (推奨) ----
#   generate_sln.bat をダブルクリックすると
#   build64\ScciFmEngine.sln が生成される。これをVisual Studioで開いて
#   ソリューションのビルド(ALL_BUILD)を実行するだけで、ScciFmEngine.dll と
#   scci_bridge32.exe の両方が bin\<Config>\ にまとめて配置される。
#   (scci_bridge32.exe はソース変更時のみ自動サブビルドされる)
#
# ---- 方式B: コマンドラインで2段階に分けてビルドする ----
#   cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main
#   cmake --build build64 --config Release
#
#   cmake -B build32 -G "Visual Studio 17 2022" -A Win32 -DSCCIFM_BUILD_TARGET=bridge
#   cmake --build build32 --config Release
# =========================================================

if(NOT WIN32)
    message(WARNING "本プロジェクトは Windows(scci.dll)向けです。Windows環境でビルドしてください。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# SCCIFM_BUILD_TARGET: "main" (64bit DLL本体) または "bridge" (32bitブリッジ)
set(SCCIFM_BUILD_TARGET "main" CACHE STRING "ビルド対象: main(64bit) または bridge(32bit)")

# 出力先を bin/ lib/ に統一
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# =========================================================
# ターゲット: bridge (32bit専用)
# =========================================================
if (SCCIFM_BUILD_TARGET STREQUAL "bridge")
    if (NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
        message(FATAL_ERROR
            "SCCIFM_BUILD_TARGET=bridge は32bit構成が必須です。\n"
            "  cmake -B build32 -G \"Visual Studio 17 2022\" -A Win32 -DSCCIFM_BUILD_TARGET=bridge")
    endif()

    add_executable(scci_bridge32
        src/scci_bridge32.cpp
    )
    target_include_directories(scci_bridge32 PRIVATE include/)

    if(MSVC)
        target_compile_options(scci_bridge32 PRIVATE /utf-8 /W4 /wd4100)
    endif()

    return()
endif()

# =========================================================
# ここから先は SCCIFM_BUILD_TARGET=main (64bit) のみ
# =========================================================
if (NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR
        "SCCIFM_BUILD_TARGET=main は64bit構成が必須です。\n"
        "  cmake -B build64 -G \"Visual Studio 17 2022\" -A x64 -DSCCIFM_BUILD_TARGET=main")
endif()

# =========================================================
# ターゲット: ScciFmEngine (64bit DLL) ★ メイン成果物
# =========================================================
add_library(ScciFmEngine SHARED
    src/ScciFmEngine.cpp
)

target_include_directories(ScciFmEngine PUBLIC
    include/
)

target_compile_definitions(ScciFmEngine PRIVATE
    SCCIFM_EXPORTS
)

if(MSVC)
    target_compile_options(ScciFmEngine PRIVATE /utf-8 /W4 /wd4100)
endif()

# =========================================================
# 32bitブリッジ(scci_bridge32.exe)の自動サブビルド (方式A用)
#   scci_bridge32.cpp 等のソースに変更が無い限りスキップされる。
# =========================================================
option(SCCIFM_AUTO_BUILD_BRIDGE32
    "ALL_BUILD時に32bitブリッジ(scci_bridge32.exe)を自動サブビルドする(方式A)" ON)

if (SCCIFM_AUTO_BUILD_BRIDGE32)
    set(BRIDGE32_SUBBUILD_DIR "${CMAKE_BINARY_DIR}/_bridge32")
    set(BRIDGE32_OUTPUT_EXE   "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/scci_bridge32.exe")

    set(BRIDGE32_SOURCE_DEPS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/scci_bridge32.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/ScciBridgeProtocol.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/ScciBridgeTransport.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/scci.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/SCCIDefines.h"
    )

    add_custom_command(
        OUTPUT "${BRIDGE32_OUTPUT_EXE}"
        COMMAND ${CMAKE_COMMAND}
            -S "${CMAKE_CURRENT_SOURCE_DIR}"
            -B "${BRIDGE32_SUBBUILD_DIR}"
            -G "${CMAKE_GENERATOR}"
            -A Win32
            -DSCCIFM_BUILD_TARGET=bridge
        COMMAND ${CMAKE_COMMAND}
            --build "${BRIDGE32_SUBBUILD_DIR}"
            --config $<CONFIG>
        COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${BRIDGE32_SUBBUILD_DIR}/bin/$<CONFIG>/scci_bridge32.exe"
            "${BRIDGE32_OUTPUT_EXE}"
        DEPENDS ${BRIDGE32_SOURCE_DEPS}
        COMMENT "Sub-building 32bit scci_bridge32.exe (only when sources changed)"
        VERBATIM
    )

    add_custom_target(scci_bridge32_autobuild ALL
        DEPENDS "${BRIDGE32_OUTPUT_EXE}"
    )
endif()

# =========================================================
# 成果物の配置についての注意
# =========================================================
# 方式Aでは ScciFmEngine.dll と scci_bridge32.exe が
# bin/<Config>/ に自動的にまとめて配置されます。
#
# 方式Bでは build64/bin/<Config>/ScciFmEngine.dll と
# build32/bin/<Config>/scci_bridge32.exe を手動で
# 同一フォルダに配置してください(DLLが同フォルダの
# scci_bridge32.exe を CreateProcess で自動起動するため)。
