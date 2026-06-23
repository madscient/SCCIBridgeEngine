#pragma once
// ScciFmEngine.h
// ScciFmEngine.dll が公開する C 互換ファサード API。
//
// YMEngine / FMEngineTest (https://github.com/madscient/YMEngine) の
// FmEngineApi.h と関数シグネチャ互換を持つ。SCCI (scci.dll) 経由で
// 実機ハードウェアに発音させる点が本家との違い。
//
// チップはキーワード文字列で指定する ("OPNA", "OPL2" 等)。
// 対応チップの一覧は FmEngine_Inquiry / FmEngine_GetSupportedChip で
// 取得できる。
//
// ビルドマクロ:
//   SCCIFM_EXPORTS  … ScciFmEngine.dll 自身のビルド時にのみ定義する
//                      (利用側アプリでは定義しないこと)

#include <cstdint>

// ---- エクスポート属性 ---------------------------------------------------
#if defined(_WIN32) || defined(__CYGWIN__)
#  ifdef SCCIFM_EXPORTS
#    define SCCIFM_API __declspec(dllexport)
#  else
#    define SCCIFM_API __declspec(dllimport)
#  endif
#  define SCCIFM_CALL __cdecl
#else
#  if defined(SCCIFM_EXPORTS) && defined(__GNUC__)
#    define SCCIFM_API __attribute__((visibility("default")))
#  else
#    define SCCIFM_API
#  endif
#  define SCCIFM_CALL
#endif

// ---- 戻り値コード -------------------------------------------------------
typedef enum FmResult {
    FM_OK                =  0,
    FM_ERR_INVALID_ARG   = -1,
    FM_ERR_UNKNOWN_CHIP  = -2,  // 未知のチップ名
    FM_ERR_ALLOC         = -3,
    FM_ERR_UNAVAILABLE   = -4,
} FmResult;

// ---- メモリ種別 ---------------------------------------------------------
typedef enum FmMemoryType {
    FM_MEM_ADPCM_A = 1,  // ADPCM-A ROM (OPNA/OPNB/OPNBB)
    FM_MEM_ADPCM_B = 2,  // ADPCM-B ROM/RAM (OPNA/OPNB/OPNBB/Y8950)
    FM_MEM_PCM     = 3,  // PCM ROM (OPL4)
} FmMemoryType;

// ---- 不透明ハンドル -----------------------------------------------------
struct FmEngineOpaque;

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FmEngineOpaque* FmEngineHandle;

// =========================================================
//  エンジン生成・破棄
// =========================================================
SCCIFM_API FmEngineHandle SCCIFM_CALL FmEngine_Create(uint32_t sample_rate);
SCCIFM_API void           SCCIFM_CALL FmEngine_Destroy(FmEngineHandle engine);

// =========================================================
//  対応チップ問い合わせ
//  チップはキーワード文字列で識別される ("OPNA", "OPL2", "OPM" 等)。
//  FmEngine_Inquiry         : 対応チップの総数を返す。
//  FmEngine_GetSupportedChip: index 番目のチップ名を返す (範囲外は nullptr)。
// =========================================================
SCCIFM_API uint32_t    SCCIFM_CALL FmEngine_Inquiry(FmEngineHandle engine);
SCCIFM_API const char* SCCIFM_CALL FmEngine_GetSupportedChip(
    FmEngineHandle engine, uint32_t index);

// =========================================================
//  チップ追加
//  name  : チップ名文字列 ("OPNA", "OPL2" 等、大文字小文字を区別する)
//  clock : マスタークロック Hz。0 で各チップの標準クロックを使用。
//  未知の名前なら FM_ERR_UNKNOWN_CHIP を返す。
//  SCCI非対応チップ名 (OPL系、SCC 等) なら FM_ERR_UNAVAILABLE を返す。
// =========================================================
SCCIFM_API FmResult SCCIFM_CALL FmEngine_AddChip(
    FmEngineHandle engine, const char* name, uint32_t clock, uint32_t* out_id);

// =========================================================
//  チップ情報取得
// =========================================================
SCCIFM_API const char* SCCIFM_CALL FmEngine_GetChipName(
    FmEngineHandle engine, uint32_t chip_id);
SCCIFM_API uint32_t    SCCIFM_CALL FmEngine_GetNativeRate(
    FmEngineHandle engine, uint32_t chip_id);
SCCIFM_API uint32_t    SCCIFM_CALL FmEngine_GetSampleRate(
    FmEngineHandle engine);

// =========================================================
//  レジスタ書き込み
// =========================================================
SCCIFM_API FmResult SCCIFM_CALL FmEngine_Write(
    FmEngineHandle engine, uint32_t chip_id,
    uint8_t reg, uint8_t value, uint32_t port);

// =========================================================
//  ゲイン設定 (L/R 独立)
//  SCCI(実機)経路にはソフトウェアゲイン制御の概念が無いため no-op。
//  GetGain は常に 1.0 を返す。
// =========================================================
SCCIFM_API FmResult SCCIFM_CALL FmEngine_SetGain(
    FmEngineHandle engine, uint32_t chip_id, float gain_l, float gain_r);
SCCIFM_API FmResult SCCIFM_CALL FmEngine_GetGain(
    FmEngineHandle engine, uint32_t chip_id,
    float* out_gain_l, float* out_gain_r);

// =========================================================
//  外部メモリ設定 (ADPCM/PCM ROM/RAM)
//  SCCI(実機)経路では ROM 搭載状況はハードウェア側に依存するため no-op。
// =========================================================
SCCIFM_API FmResult  SCCIFM_CALL FmEngine_SetMemory(
    FmEngineHandle engine, uint32_t chip_id,
    FmMemoryType mem_type, const uint8_t* data, uint32_t size);
SCCIFM_API uint32_t  SCCIFM_CALL FmEngine_GetMemorySize(
    FmEngineHandle engine, uint32_t chip_id, FmMemoryType mem_type);

// =========================================================
//  波形生成
//  SCCI(実機)経路には対応する概念が無いため、常に FM_ERR_UNAVAILABLE を返す。
// =========================================================
SCCIFM_API FmResult SCCIFM_CALL FmEngine_Generate(
    FmEngineHandle engine, float* out_l, float* out_r, uint32_t samples);

#ifdef __cplusplus
} // extern "C"
#endif
