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
# 「2回構成する」運用を前提とする:
#
#   # 64bit側 (ライブラリ本体 + サンプルアプリ)
#   cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main
#   cmake --build build64 --config Release
#
#   # 32bit側 (ブリッジ)
#   cmake -B build32 -G "Visual Studio 17 2022" -A Win32 -DSCCIFM_BUILD_TARGET=bridge
#   cmake --build build32 --config Release
#
#   # 配置方法は README.md の「配置方法」を参照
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
# 成果物の配置についての注意 (このCMakeLists.txtでは自動化していない)
# =========================================================
# 64bit構成(build64)で生成される ScciFmEngine.dll / sample_app.exe と、
# 32bit構成(build32)で生成される scci_bridge32.exe は、実行時に
# 同じフォルダに配置する必要があります(ScciFmEngine.dll が同フォルダの
# scci_bridge32.exe をCreateProcessで起動するため)。
# 詳細は README.md の「配置方法」を参照してください。
