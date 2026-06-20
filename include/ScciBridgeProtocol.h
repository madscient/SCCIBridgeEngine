#pragma once
//============================================================================
// ScciBridgeProtocol.h
//
//  64bit本体(sample_app_scci.exe / FmEngineApiScci)と
//  32bitブリッジ(scci_bridge32.exe)の間で共有メモリ越しにやり取りする
//  コマンド/レスポンスのプロトコル定義。
//
//  重要: このヘッダは 32bit / 64bit 両方のビルドから #include される。
//        構造体のメモリレイアウトが両ビットネスで完全に一致しなければ
//        ならないため、以下のルールを厳守すること。
//
//  ルール:
//    1. ポインタ型を構造体メンバに含めない(32bit/64bitでサイズが違う)。
//       共有メモリ内オフセットは uint32_t / uint64_t 固定幅で表現する。
//    2. long / int 等の「環境依存幅を持つ可能性がある型」を使わず、
//       <cstdint> の固定幅型(uint8_t/uint32_t/uint64_t等)のみを使う。
//    3. #pragma pack は使わない。volatile な uint32_t メンバに対し
//       InterlockedExchange 系APIを使うため、自然アライメント
//       (4byte境界)が必須であり、pack(1)は未定義動作の危険がある。
//       詳細は下記「アライメントについて」を参照。
//    4. wchar_t は使わない(プラットフォームによりサイズが変わりうるため、
//       本プロトコルでは使用しない。デバイス名等の文字列も不要)。
//============================================================================

#include <cstdint>
#include <cstddef>  // offsetof

// =========================================================
//  アライメントについて
// =========================================================
// 本ヘッダはあえて #pragma pack を使用しない。
// 理由: volatile な uint32_t メンバに対して InterlockedExchange 系
//       API を使うため、自然アライメント(4byte境界)が必須であり、
//       pack(1)で詰めると未定義動作になる危険がある。
//
// 32bit MSVC と 64bit MSVC では、本ヘッダで使用する型
// (uint8_t/uint32_t/uint64_t の固定幅整数、char配列、共用体)は
// いずれも同一サイズ・同一アライメント規則(4byte境界に4byte型、
// 8byte境界に8byte型)を持つため、ポインタを一切含まない本構造体は
// 32bit/64bitビルド間で自然にレイアウトが一致する。
// 「ポインタ型を含めない」という制約はこのために必須。
//
// ※ この前提が崩れないよう、新しいフィールドを追加する際は
//    static_assert(offsetof(...)) でレイアウトを検証すること
//    (本ファイル末尾の検証ブロックを参照)。

// =========================================================
//  共有メモリ・イベント命名規則
// =========================================================
// 共有メモリ名: "Local\\ScciBridge_SharedMem_v1"
// ブリッジ起動完了イベント: "Local\\ScciBridge_ReadyEvent_v1"
// ブリッジ終了用ミューテックス(参照カウント代わり):
//   "Local\\ScciBridge_RefCountMutex_v1"
// 各クライアントスロットのイベントは ScciBridgeSharedMem::Slot 内に
// 名前のsuffix番号を持たせ、動的に
//   "Local\\ScciBridge_Slot%u_Req_v1" / "..._Resp_v1"
// として OpenEvent/CreateEvent する。

static const wchar_t* const kScciBridgeMappingName   = L"Local\\ScciBridge_SharedMem_v1";
static const wchar_t* const kScciBridgeReadyEventName= L"Local\\ScciBridge_ReadyEvent_v1";
static const wchar_t* const kScciBridgeRefMutexName  = L"Local\\ScciBridge_RefCountMutex_v1";

// クライアントスロット数(同時接続可能な64bitプロセス数の上限)
static const uint32_t kScciBridgeMaxSlots = 8;

// レジスタ書き込み等のバッチ転送に使う最大エントリ数
// (将来的な複数レジスタ一括送信の拡張余地として確保。現時点では1件ずつ使用)
static const uint32_t kScciBridgeMaxBatchRegs = 64;

// =========================================================
//  コマンド種別
// =========================================================
enum class ScciCmd : uint32_t {
    None                = 0,

    // --- ライフサイクル ---
    SlotAcquire         = 1,  // クライアントがスロットを確保する(接続)
    SlotRelease         = 2,  // クライアントがスロットを解放する(切断)
    BridgeShutdown      = 3,  // 最終クライアント切断時、ブリッジへ終了要求

    // --- SoundInterfaceManager 相当 ---
    ManagerEnsureInit   = 10, // initializeInstance/reset/setDelay/init をまとめて実行(冪等)

    // --- チップ管理 ---
    ChipAdd             = 20, // getSoundChip(type, clock) 相当。chip_handleを払い出す
    ChipRelease         = 21, // releaseSoundChip(chip_handle) 相当
    ChipGetInfo         = 22, // getSoundChipInfo/getSoundChipClock 相当

    // --- レジスタアクセス ---
    RegWrite            = 30, // setRegister(addr, data) 相当 (1件)
};

// =========================================================
//  エラーコード (FmResult とは独立。ブリッジ層のエラー)
// =========================================================
enum class ScciIpcStatus : int32_t {
    Ok                  = 0,
    ErrInvalidArg        = -1,
    ErrNoFreeSlot        = -2,
    ErrChipNotFound      = -3,
    ErrSccDllLoadFailed  = -4,
    ErrTimeout           = -5,
    ErrUnknownCommand    = -6,
};

// =========================================================
//  ChipAdd 用パラメータ/結果
// =========================================================
struct ChipAddRequest {
    uint32_t scciChipType;   // SC_CHIP_TYPE の値
    uint32_t clock;          // 0の場合はブリッジ側で標準クロックを使用しない
                              // (呼び出し側で必ず具体的な値を設定すること)
};

struct ChipAddResult {
    uint32_t chipHandle;     // 以後の ChipRelease/RegWrite/ChipGetInfo で使うハンドル
                              // (ブリッジ内部のチップ配列インデックス。0始まり)
    uint32_t actualClock;    // getSoundChipClock() で取得した実クロック
};

// =========================================================
//  ChipGetInfo 用結果
// =========================================================
struct ChipInfoResult {
    char     chipName[64];   // SCCI_SOUND_CHIP_INFO.cSoundChipName
    uint32_t actualClock;
    uint32_t isUsed;         // 0/1
};

// =========================================================
//  RegWrite 用パラメータ
// =========================================================
struct RegWriteRequest {
    uint32_t chipHandle;
    uint32_t addr;            // port加算後の最終アドレス(呼び出し側で計算済み)
    uint32_t data;
};

// =========================================================
//  汎用コマンドペイロード(共用体的に使う固定長バッファ)
//  各コマンドは下記のいずれかのフィールドのみを使用する。
// =========================================================
union ScciCmdPayload {
    ChipAddRequest   chipAdd;
    uint32_t         chipHandle;     // ChipRelease / ChipGetInfo で使用
    RegWriteRequest  regWrite;
    uint8_t          raw[256];       // 将来拡張用の予約領域
};

union ScciResultPayload {
    ChipAddResult    chipAdd;
    ChipInfoResult   chipInfo;
    uint8_t          raw[256];
};

// =========================================================
//  1スロット = 1クライアント接続分の通信領域。
//  リクエスト/レスポンスは交互に発生する単純な同期RPC方式。
//
//  シーケンス:
//    [クライアント] payload設定 → cmd設定 → SetEvent(reqEvent)
//    [ブリッジ]     WaitForSingleObject(reqEvent) → 処理
//                   → result/status設定 → SetEvent(respEvent)
//    [クライアント] WaitForSingleObject(respEvent) → result読み出し
// =========================================================
struct ScciBridgeSlot {
    volatile uint32_t  inUse;          // 0=空き, 1=使用中 (InterlockedCompareExchangeで確保)
    uint32_t           slotIndex;      // 自分のスロット番号(0..kScciBridgeMaxSlots-1)
    uint32_t           ownerProcessId; // 確保したクライアントのPID(診断用)

    volatile ScciCmd          cmd;     // クライアント→ブリッジ: 実行してほしいコマンド
    volatile ScciIpcStatus    status;  // ブリッジ→クライアント: 実行結果ステータス

    ScciCmdPayload     request;
    ScciResultPayload  result;
};

// =========================================================
//  共有メモリ全体のレイアウト
// =========================================================
struct ScciBridgeSharedMem {
    uint32_t        magic;          // 'SCBR' = 0x53434252 (バージョン/破損チェック用)
    uint32_t        version;        // プロトコルバージョン(現在=1)
    volatile uint32_t bridgeReady;  // ブリッジ側初期化完了フラグ(0/1)
    volatile uint32_t bridgeAlive;  // ブリッジが生存していることを示すハートビート用途(将来拡張)

    ScciBridgeSlot  slots[kScciBridgeMaxSlots];
};

static const uint32_t kScciBridgeMagic   = 0x53434252u; // 'SCBR'
static const uint32_t kScciBridgeVersion = 1u;

// =========================================================
//  レイアウト検証 (32bit/64bitビルド両方でコンパイルされ、
//  サイズ・オフセットが食い違っていればビルドエラーで検出できる)
// =========================================================
static_assert(sizeof(ChipAddRequest)   == 8,   "ChipAddRequest size mismatch");
static_assert(sizeof(ChipAddResult)    == 8,   "ChipAddResult size mismatch");
static_assert(sizeof(RegWriteRequest)  == 12,  "RegWriteRequest size mismatch");
static_assert(sizeof(ChipInfoResult)   == 72,  "ChipInfoResult size mismatch");
static_assert(sizeof(ScciCmdPayload)   == 256, "ScciCmdPayload size mismatch");
static_assert(sizeof(ScciResultPayload)== 256, "ScciResultPayload size mismatch");

static_assert(offsetof(ScciBridgeSlot, inUse)          == 0,  "Slot.inUse offset mismatch");
static_assert(offsetof(ScciBridgeSlot, slotIndex)      == 4,  "Slot.slotIndex offset mismatch");
static_assert(offsetof(ScciBridgeSlot, ownerProcessId) == 8,  "Slot.ownerProcessId offset mismatch");
static_assert(offsetof(ScciBridgeSlot, cmd)             == 12, "Slot.cmd offset mismatch");
static_assert(offsetof(ScciBridgeSlot, status)          == 16, "Slot.status offset mismatch");
static_assert(offsetof(ScciBridgeSlot, request)         == 20, "Slot.request offset mismatch");
static_assert(offsetof(ScciBridgeSlot, result)          == 276,"Slot.result offset mismatch");
static_assert(sizeof(ScciBridgeSlot) == 532, "ScciBridgeSlot total size mismatch");

static_assert(offsetof(ScciBridgeSharedMem, slots) == 16,
              "ScciBridgeSharedMem.slots offset mismatch");
static_assert(sizeof(ScciBridgeSharedMem) == 16 + kScciBridgeMaxSlots * sizeof(ScciBridgeSlot),
              "ScciBridgeSharedMem total size mismatch");

// このヘッダはポインタ型を一切含まないため、上記の static_assert が
// 32bitビルド・64bitビルドの両方を通れば、共有メモリ上のレイアウトは
// 完全に一致することが保証される。
