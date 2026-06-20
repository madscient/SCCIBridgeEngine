cmake_minimum_required(VERSION 3.15)
project(ScciFmEngine LANGUAGES CXX)

# =========================================================
# 本プロジェクトは2つの異なるビットネスの成果物を生成する。
#   - ScciFmEngine.dll / .lib  : 64bit (PE32+)  ライブラリ本体
#   - scci_bridge32.exe        : 32bit (PE32)   scci.dllブリッジ
#   - sample_app.exe           : 64bit (PE32+)  使用例(examples/main.cpp)
#
# scci.dll が32bitバイナリであるため、CMakeの1回の構成
# (cmake -B build -A x64 等)では両方を同時に作れない。
# ビルド方法は好みに応じて以下の2通りから選べる。
#
# ---- 方式A: Visual Studio IDEで完結させる (推奨) ----
#   リポジトリ直下の generate_sln.bat をダブルクリックして実行すると
#   build64/ScciFmEngine.sln が生成される。これをVisual Studioで開いて
#   ALL_BUILD(ソリューションのビルド)を実行するだけで、64bit本体に
#   加えて32bitブリッジ(scci_bridge32.exe)も自動的にビルドされ、
#   bin/<Config>/ にコピーされる。
#   (内部的には、ScciFmEngineターゲットのビルド時に
#    "cmake -B build64/_bridge32 -A Win32 -DSCCIFM_BUILD_TARGET=bridge"
#    が自動実行される。scci_bridge32.cpp等のソースに変更が無ければ
#    再ビルドはスキップされる)
#
#   generate_sln.bat
#   (→ build64\ScciFmEngine.sln をVisual Studioで開いて ALL_BUILD)
#
# ---- 方式B: コマンドラインで2段階に分けてビルドする ----
#   # 64bit側 (ライブラリ本体 + サンプルアプリ)
#   cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main
#   cmake --build build64 --config Release
#
#   # 32bit側 (ブリッジ)
#   cmake -B build32 -G "Visual Studio 17 2022" -A Win32 -DSCCIFM_BUILD_TARGET=bridge
#   cmake --build build32 --config Release
#
# どちらの方式でも生成物の配置方法は README.md の「配置方法」を参照。
# 方式Aは内部的に方式Bと同じコマンドを自動実行しているだけであり、
# どちらか一方が「正」というわけではなく、選んだ方式の成果物のみを
# 使えば良い(両方を混在させる必要はない)。
# =========================================================

if(NOT WIN32)
    message(WARNING "本プロジェクトは Windows(scci.dll)向けです。Windows環境でビルドしてください。")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# SCCIFM_BUILD_TARGET: "main" (64bit: DLL本体+サンプル) または "bridge" (32bitブリッジ)
set(SCCIFM_BUILD_TARGET "main" CACHE STRING "ビルド対象: main(64bit) または bridge(32bit)")

# 出力先を bin/ lib/ に統一
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# =========================================================
# ターゲット: bridge (32bit専用)
#   scci_bridge32.exe: scci.dllを実際にロードする32bitブリッジ。
#   -A Win32 で構成した場合のみビルドすること。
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

    return() # bridge構成では他のターゲットを定義しない
endif()

# =========================================================
# ここから先は SCCIFM_BUILD_TARGET=main (64bit) の場合のみ評価される
# =========================================================
if (NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR
        "SCCIFM_BUILD_TARGET=main は64bit構成が必須です。\n"
        "  cmake -B build64 -G \"Visual Studio 17 2022\" -A x64 -DSCCIFM_BUILD_TARGET=main")
endif()

# =========================================================
# ターゲット1: ScciFmEngine (64bit DLL) ★ メイン成果物
#   ScciFmEngine.h と関数シグネチャ互換のAPIを、SCCI(scci.dll)経由の
#   実機ハードウェア出力として実装したライブラリ本体。
#   他の任意のアプリケーションからリンクして利用できる。
# =========================================================
add_library(ScciFmEngine SHARED
    src/ScciFmEngine.cpp
)

target_include_directories(ScciFmEngine PUBLIC
    include/
)

target_compile_definitions(ScciFmEngine PRIVATE
    SCCIFM_EXPORTS   # ScciFmEngine.h: dllexport属性にする(DLL自身のビルドのみ)
)

if(MSVC)
    target_compile_options(ScciFmEngine PRIVATE /utf-8 /W4 /wd4100)
endif()

# =========================================================
# 32bitブリッジ(scci_bridge32.exe)の自動サブビルド
#   (方式A: Visual Studio IDEで ALL_BUILD した場合に使われる経路)
#
#   ネストした cmake 構成("_bridge32"サブディレクトリ、-A Win32)を
#   呼び出し、scci_bridge32.exe をビルドして bin/<Config>/ にコピーする。
#   add_custom_command の OUTPUT/DEPENDS 機構により、依存ソース
#   (scci_bridge32.cpp および共有ヘッダ群)に変更が無い限り、
#   このサブビルド自体がスキップされる(タイムスタンプ比較)。
#
#   方式B(コマンドラインで build32 を別途構成する場合)では、
#   SCCIFM_BUILD_TARGET=bridge の分岐(本ファイル冒頭)が使われるため、
#   このサブビルド機構とは独立して動作する。両者は排他ではなく、
#   どちらか選んだ方を使えばよい。
# =========================================================
option(SCCIFM_AUTO_BUILD_BRIDGE32
    "ALL_BUILD時に32bitブリッジ(scci_bridge32.exe)を自動サブビルドする(方式A)" ON)

if (SCCIFM_AUTO_BUILD_BRIDGE32)
    set(BRIDGE32_SUBBUILD_DIR "${CMAKE_BINARY_DIR}/_bridge32")
    set(BRIDGE32_OUTPUT_EXE   "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/$<CONFIG>/scci_bridge32.exe")

    # サブビルドが依存するソースファイル一覧
    # (scci_bridge32.cpp が #include しているファイルすべて。
    #  これらのいずれかが更新された場合のみ再ビルドが走る)
    set(BRIDGE32_SOURCE_DEPS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/scci_bridge32.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/ScciBridgeProtocol.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/ScciBridgeTransport.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/scci.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/SCCIDefines.h"
    )

    # CMAKE_GENERATOR を流用することで、64bit側を構成したのと同じ
    # Visual Studioバージョンで32bit側も構成する
    # (例: "Visual Studio 17 2022")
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
# ターゲット2: sample_app (64bit実行ファイル、使用例)
#   YMEngine本家の examples/main.cpp を、#include文1行のみ変更した
#   状態でコンパイルし、ScciFmEngine.lib に動的リンクする。
#   ScciFmEngine.dll の使用例として位置づける(メイン成果物ではない)。
# =========================================================
set(NLOHMANN_DIR "${CMAKE_CURRENT_SOURCE_DIR}/extern/nlohmann_json/single_include"
    CACHE PATH "nlohmann/json include dir (json.hpp を含む親ディレクトリ)")

if (NOT EXISTS "${NLOHMANN_DIR}/nlohmann/json.hpp")
    message(WARNING
        "nlohmann/json が見つかりません: ${NLOHMANN_DIR}/nlohmann/json.hpp\n"
        "  sample_app のビルドをスキップします。\n"
        "  サンプルをビルドしたい場合は以下でサブモジュールを取得してください:\n"
        "    git submodule add https://github.com/nlohmann/json extern/nlohmann_json\n"
        "    git submodule update --init --recursive")
else()
    add_executable(sample_app
        examples/main.cpp
    )

    target_include_directories(sample_app PRIVATE
        include/
        ${NLOHMANN_DIR}
    )

    target_link_libraries(sample_app PRIVATE ScciFmEngine)

    if(MSVC)
        target_compile_options(sample_app PRIVATE /utf-8 /W4 /wd4100)
    endif()

    # examples/patches/ の JSON ファイルをビルド出力ディレクトリにコピー
    set(PATCHES_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/examples/patches")
    if (EXISTS "${PATCHES_SRC_DIR}")
        file(GLOB PATCH_FILES "${PATCHES_SRC_DIR}/*.json")
        foreach(PATCH_FILE ${PATCH_FILES})
            add_custom_command(TARGET sample_app POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:sample_app>/patches"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${PATCH_FILE}"
                    "$<TARGET_FILE_DIR:sample_app>/patches/"
            )
        endforeach()
    endif()
endif()

# =========================================================
# 成果物の配置についての注意
# =========================================================
# 方式A(SCCIFM_AUTO_BUILD_BRIDGE32=ON、デフォルト)を使った場合は、
# scci_bridge32.exe が自動的に ScciFmEngine.dll / sample_app.exe と
# 同じ bin/<Config>/ フォルダにコピーされるため、追加の手作業は
# 不要です。
#
# 方式B(コマンドラインで build64 / build32 を別々に構成した場合)は、
# 64bit構成(build64)で生成される ScciFmEngine.dll / sample_app.exe と、
# 32bit構成(build32)で生成される scci_bridge32.exe を、手動で
# 同じフォルダにコピーする必要があります(ScciFmEngine.dll が同フォルダの
# scci_bridge32.exe をCreateProcessで起動するため)。
# 詳細は README.md の「配置方法」を参照してください。
