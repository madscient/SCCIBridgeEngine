#pragma once
// ScciFmEngine.h
// ScciFmEngine.dll が公開する C 互換ファサード API。
//
// YMEngine (https://github.com/madscient/YMEngine) の FmEngineApi.h と
// 関数シグネチャ互換(同名の関数・構造体・enum)を持つ。SCCI(scci.dll)
// 経由で実機ハードウェアに発音させる点が本家との違い。
//
// 本家のFmEngineApi.hを使ったアプリケーションは、#includeをこのヘッダに
// 差し替え、リンク先をScciFmEngine.lib(インポートライブラリ)に変更
// するだけで、ソースコード上の呼び出し自体は変更せずに利用できる。
//
// MSVC 対応:
//   typedef enum は extern "C" ブロックの外で定義する。
//   extern "C" 内で enum を定義すると MSVC C2143/C2059 が発生する。

#ifndef SCCIFM_API_H
#define SCCIFM_API_H

#include <stdint.h>

// =========================================================
//  エクスポート属性マクロ
//
//  SCCIFM_STATIC   … 静的リンクしたい場合に呼び出し側で定義する
//                     (dllexport/dllimport属性なしの通常関数になる)
//  SCCIFM_EXPORTS  … ScciFmEngine.dll 自身のビルド時にのみ定義される
//                     (このヘッダをインクルードするアプリケーション側
//                      では定義しないこと)
// =========================================================
#if defined(_WIN32) || defined(_WIN64)
#  if defined(SCCIFM_STATIC)
#    define SCCIFM_API
#  elif defined(SCCIFM_EXPORTS)
#    define SCCIFM_API __declspec(dllexport)
#  else
#    define SCCIFM_API __declspec(dllimport)
#  endif
#  define SCCIFM_CALL __cdecl
#else
#  define SCCIFM_API  __attribute__((visibility("default")))
#  define SCCIFM_CALL
#endif

// =========================================================
//  エラーコード
//  ※ extern "C" の外で定義 (MSVC C2143 回避)
// =========================================================
typedef enum FmResult {
    FM_OK               =  0,
    FM_ERR_INVALID_ARG  = -1,
    FM_ERR_COM          = -2,
    FM_ERR_AUDIO        = -3,
    FM_ERR_EXCEPTION    = -4,
} FmResult;

// =========================================================
//  チップ種別
//  ※ extern "C" の外で定義 (MSVC C2143 回避)
//  YMEngine本家の FmChip.h ChipType と順序・値を一致させている。
// =========================================================
typedef enum FmChipType {
    FM_CHIP_Y8950  =  0,
    FM_CHIP_OPL    =  1,
    FM_CHIP_OPL2   =  2,
    FM_CHIP_OPL3   =  3,
    FM_CHIP_OPL4   =  4,
    FM_CHIP_OPN    =  5,
    FM_CHIP_OPNA   =  6,
    FM_CHIP_OPNB   =  7,
    FM_CHIP_OPNBB  =  8,
    FM_CHIP_OPN2   =  9,
    FM_CHIP_OPM    = 10,
    FM_CHIP_OPLL   = 11,
    FM_CHIP_OPLLP  = 12,
    FM_CHIP_OPLLX  = 13,
    FM_CHIP_OPZ    = 14,
    FM_CHIP_VRC7   = 15,
} FmChipType;

// =========================================================
//  外部ライブラリチップ種別
//  ※ extern "C" の外で定義 (MSVC C2143 回避)
// =========================================================
typedef enum FmChipTypeExt {
    FM_CHIP_EXT_SSG  = 100,  // YM2149 (SSG)
    FM_CHIP_EXT_DCSG = 101,  // SN76489
    FM_CHIP_EXT_SCC  = 102,  // SCC/K051649 (SCCI非対応)
    FM_CHIP_EXT_SAA  = 103,  // SAA1099     (SCCI非対応)
} FmChipTypeExt;

// =========================================================
//  外部メモリアクセス種別
//  ※ extern "C" の外で定義 (MSVC C2143 回避)
// =========================================================
typedef enum FmMemoryType {
    FM_MEM_IO      = 0,  // 汎用 I/O (通常は使わない)
    FM_MEM_ADPCM_A = 1,  // ADPCM-A ROM (OPNB/OPNBB)
    FM_MEM_ADPCM_B = 2,  // ADPCM-B ROM/RAM (OPNA/OPNB/OPNBB/Y8950)
    FM_MEM_PCM     = 3,  // PCM ROM (OPL4)
} FmMemoryType;

// =========================================================
//  不透明ハンドル前方宣言
//  ※ extern "C" の外に置く
// =========================================================
struct FmEngineOpaque;
struct WasapiOpaque;

// =========================================================
//  ハンドル typedef と関数宣言のみ extern "C" に入れる
// =========================================================
#ifdef __cplusplus
extern "C" {
#endif

typedef struct FmEngineOpaque*  FmEngineHandle;
typedef struct WasapiOpaque*    WasapiHandle;

SCCIFM_API FmEngineHandle SCCIFM_CALL FmEngine_Create(uint32_t sample_rate);
SCCIFM_API void           SCCIFM_CALL FmEngine_Destroy(FmEngineHandle engine);
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_AddChip(
    FmEngineHandle engine, FmChipType type, uint32_t clock, uint32_t* out_id);

// 外部ライブラリチップ追加 (PSG/SN76489/SCC/SAA1099)
// ※ SCCI実装では SCC/SAA1099 は非対応 (FM_ERR_INVALID_ARG を返す)
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_AddExtChip(
    FmEngineHandle engine, FmChipTypeExt type, uint32_t clock, uint32_t* out_id);
SCCIFM_API const char*    SCCIFM_CALL FmEngine_GetChipName(
    FmEngineHandle engine, uint32_t chip_id);
SCCIFM_API uint32_t       SCCIFM_CALL FmEngine_GetNativeRate(
    FmEngineHandle engine, uint32_t chip_id);
SCCIFM_API uint32_t       SCCIFM_CALL FmEngine_GetSampleRate(
    FmEngineHandle engine);
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_Write(
    FmEngineHandle engine, uint32_t chip_id, uint8_t reg, uint8_t value, uint32_t port);

// ゲイン制御。SCCI(実機)経路にはソフトウェアゲインの概念が無いため
// no-op(常にFM_OKを返すのみ)。GetGainは常に1.0を返す。
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_SetGain(
    FmEngineHandle engine, uint32_t chip_id, float gain_l, float gain_r);
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_GetGain(
    FmEngineHandle engine, uint32_t chip_id, float* out_gain_l, float* out_gain_r);

// 外部メモリ設定 (ADPCM/PCM ROM/RAM)
// SCCI(実機)経路ではROM搭載状況はハードウェア側に依存するため no-op。
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_SetMemory(
    FmEngineHandle engine, uint32_t chip_id,
    FmMemoryType mem_type, const uint8_t* data, uint32_t size);

// 設定済みメモリサイズを取得。本実装では常に0を返す。
SCCIFM_API uint32_t       SCCIFM_CALL FmEngine_GetMemorySize(
    FmEngineHandle engine, uint32_t chip_id, FmMemoryType mem_type);

// PCMサンプル生成。SCCI(実機)経路には対応する概念が無いため、
// 常に FM_ERR_INVALID_ARG を返す。
SCCIFM_API FmResult       SCCIFM_CALL FmEngine_Generate(
    FmEngineHandle engine, float* out_l, float* out_r, uint32_t samples);

// ---------------------------------------------------------
// Wasapi_* : SCCI(実機)経路では音声はハードウェア側で生成されるため
// 実体を持たないダミー実装。呼び出し可能だが実際のオーディオ出力は
// 行わない(本家main.cpp等を無改造のまま動かすための互換シム)。
// ---------------------------------------------------------
SCCIFM_API WasapiHandle   SCCIFM_CALL Wasapi_Create(
    FmEngineHandle engine, int exclusive);

SCCIFM_API WasapiHandle   SCCIFM_CALL Wasapi_CreateWithDevice(
    FmEngineHandle engine, int exclusive, const wchar_t* device_id);

SCCIFM_API uint32_t       SCCIFM_CALL Wasapi_GetDeviceCount(void);

SCCIFM_API FmResult       SCCIFM_CALL Wasapi_GetDeviceId(
    uint32_t index, wchar_t* buf, uint32_t buf_len);

SCCIFM_API FmResult       SCCIFM_CALL Wasapi_GetDeviceName(
    uint32_t index, wchar_t* buf, uint32_t buf_len);

SCCIFM_API int            SCCIFM_CALL Wasapi_IsDefaultDevice(uint32_t index);

SCCIFM_API void           SCCIFM_CALL Wasapi_Destroy(WasapiHandle wasapi);
SCCIFM_API FmResult       SCCIFM_CALL Wasapi_Start(WasapiHandle wasapi);
SCCIFM_API FmResult       SCCIFM_CALL Wasapi_Stop(WasapiHandle wasapi);
SCCIFM_API uint32_t       SCCIFM_CALL Wasapi_GetSampleRate(WasapiHandle wasapi);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SCCIFM_API_H
