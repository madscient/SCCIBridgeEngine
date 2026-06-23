//============================================================================
// ScciFmEngine.cpp
//
//  ScciFmEngine.dll の実装本体。
//
//  YMEngine / FMEngineTest (https://github.com/madscient/YMEngine) の
//  FmEngineApi.h と関数シグネチャ互換の API を、SCCI (scci.dll) 経由の
//  実機ハードウェア出力で実装したもの。
//
//  scci.dll は 32bit バイナリのため、64bit プロセスから直接ロードできない。
//  本 DLL は直接 scci.dll を呼ばず、32bit ブリッジプロセス
//  (scci_bridge32.exe) へ共有メモリ+イベントで委譲する。
//
//  チップはキーワード文字列 ("OPNA", "OPM" 等) で識別する。
//  SCCI が対応しているチップ名は kChipTable で管理する。
//  SCCI 非対応チップ名 (OPL 系、SCC 等) は FM_ERR_UNAVAILABLE を返す。
//  完全に未知の名前は FM_ERR_UNKNOWN_CHIP を返す。
//============================================================================

#define SCCIFM_EXPORTS
#include "ScciFmEngine.h"

#include "ScciBridgeProtocol.h"
#include "ScciBridgeTransport.h"
#include "SCCIDefines.h"

#include <Windows.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>

//----------------------------------------------------------------------
// 診断ログ (%TEMP%\ScciFmEngine.log + OutputDebugStringA)
//----------------------------------------------------------------------
static void ScciFmLog(const char* fmt, ...)
{
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    char line[1100];
    snprintf(line, sizeof(line), "[ScciFmEngine] %s\n", buf);
    OutputDebugStringA(line);

    char tempPath[MAX_PATH] = {};
    if (GetTempPathA(MAX_PATH, tempPath) > 0)
    {
        std::string logPath = std::string(tempPath) + "ScciFmEngine.log";
        FILE* fp = nullptr;
        if (fopen_s(&fp, logPath.c_str(), "a") == 0 && fp != nullptr)
        {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(fp, "[%02d:%02d:%02d.%03d] %s",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, line);
            fclose(fp);
        }
    }
}

//----------------------------------------------------------------------
// port=1(拡張側ポート)アクセス時にアドレスへ加算するオフセット。
// OPNA/OPNB/OPNBB 等のデュアルポートチップで使用。
//----------------------------------------------------------------------
static const uint32_t kPort1AddressOffset = 0x100;

// ブリッジ実行ファイル名
static const wchar_t* const kBridgeExeName = L"scci_bridge32.exe";

// ブリッジ起動待ちタイムアウト(ms)
static const DWORD kBridgeStartupTimeoutMs = 10000;

//----------------------------------------------------------------------
// チップテーブル
//  name      : FmEngine_AddChip に渡すキーワード文字列
//  scciType  : SCCIDefines.h の SC_CHIP_TYPE 値。-1 = SCCI非対応
//  defClock  : デフォルトクロック (Hz)
//  dualPort  : port=1 でアドレス+0x100 を使うか
//----------------------------------------------------------------------
struct ChipTableEntry {
    const char*  name;
    int          scciType;    // -1: 全チップ共通に既知だが SCCI 非対応
    uint32_t     defClock;
    bool         dualPort;
};

// SCCI非対応を示す定数
static const int kScciUnavailable = -1;

static const ChipTableEntry kChipTable[] = {
    // ---- SCCI対応チップ ----
    { "OPN",    SC_TYPE_YM2203,  3993600, false },
    { "OPNA",   SC_TYPE_YM2608,  7987200, true  },
    { "OPNB",   SC_TYPE_YM2610,  8000000, true  },
    { "OPNBB",  SC_TYPE_YM2610B, 8000000, true  },
    { "OPN2",   SC_TYPE_YM2612,  7670454, false },
    { "OPM",    SC_TYPE_YM2151,  4000000, false },
    { "SSG",    SC_TYPE_AY8910,  1789773, false },
    { "DCSG",   SC_TYPE_SN76489, 3579545, false },
    // ---- 既知だが SCCI非対応 ----
    { "Y8950",  kScciUnavailable, 0, false },
    { "OPL",    kScciUnavailable, 0, false },
    { "OPL2",   kScciUnavailable, 0, false },
    { "OPL3",   kScciUnavailable, 0, false },
    { "OPL4",   kScciUnavailable, 0, false },
    { "OPLL",   kScciUnavailable, 0, false },
    { "OPLLP",  kScciUnavailable, 0, false },
    { "OPLLX",  kScciUnavailable, 0, false },
    { "OPZ",    kScciUnavailable, 0, false },
    { "VRC7",   kScciUnavailable, 0, false },
    { "SCC",    kScciUnavailable, 0, false },
    { "SAA",    kScciUnavailable, 0, false },
};
static const uint32_t kChipTableSize =
    static_cast<uint32_t>(sizeof(kChipTable) / sizeof(kChipTable[0]));

static const ChipTableEntry* FindChipEntry(const char* name)
{
    if (name == nullptr) return nullptr;
    for (uint32_t i = 0; i < kChipTableSize; ++i)
    {
        if (strcmp(kChipTable[i].name, name) == 0)
            return &kChipTable[i];
    }
    return nullptr;
}

//----------------------------------------------------------------------
// 内部チップインスタンス
//----------------------------------------------------------------------
struct ChipInstance {
    uint32_t    bridgeHandle = UINT32_MAX;
    bool        dualPort     = false;
    std::string name;
    uint32_t    actualClock  = 0;
};

//----------------------------------------------------------------------
// エンジンインスタンス
//----------------------------------------------------------------------
struct FmEngineOpaque {
    ScciBridgeTransport       transport;
    uint32_t                  sampleRate = 0;
    std::vector<ChipInstance> chips;
    bool                      connected  = false;
};

//----------------------------------------------------------------------
// ブリッジプロセスを起動する(必要な場合のみ)
//----------------------------------------------------------------------
static bool LaunchBridgeProcessIfNeeded()
{
    ScciFmLog("LaunchBridgeProcessIfNeeded: start (PID=%lu)", GetCurrentProcessId());

    HANDLE hReady = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
    if (hReady != nullptr)
    {
        DWORD waitResult = WaitForSingleObject(hReady, 0);
        CloseHandle(hReady);
        if (waitResult == WAIT_OBJECT_0)
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: existing ReadyEvent found -> reuse");
            return true;
        }
        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent exists but NOT signaled");
    }
    else
    {
        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent not found (err=%lu) -> will launch",
            GetLastError());
    }

    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    size_t pos = dir.find_last_of(L"\\/");
    dir = (pos != std::wstring::npos) ? dir.substr(0, pos + 1) : L"";
    std::wstring bridgePath = dir + kBridgeExeName;
    ScciFmLog("LaunchBridgeProcessIfNeeded: bridgePath=%ls", bridgePath.c_str());

    DWORD attrs = GetFileAttributesW(bridgePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES)
    {
        ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] scci_bridge32.exe not found at %ls",
            bridgePath.c_str());
    }

    HANDLE hLaunchMutex = CreateMutexW(nullptr, FALSE, L"Local\\ScciBridge_LaunchMutex_v1");
    if (hLaunchMutex == nullptr) return false;
    WaitForSingleObject(hLaunchMutex, INFINITE);

    bool alreadyReady = false;
    {
        HANDLE h2 = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
        if (h2 != nullptr)
        {
            alreadyReady = (WaitForSingleObject(h2, 0) == WAIT_OBJECT_0);
            CloseHandle(h2);
        }
    }
    ScciFmLog("LaunchBridgeProcessIfNeeded: after mutex, alreadyReady=%d", alreadyReady ? 1 : 0);

    bool launchOk = alreadyReady;
    if (!alreadyReady)
    {
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        BOOL created = CreateProcessW(
            bridgePath.c_str(), nullptr, nullptr, nullptr, FALSE,
            CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
            nullptr, dir.empty() ? nullptr : dir.c_str(), &si, &pi);

        if (created)
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: CreateProcessW succeeded (PID=%lu)",
                pi.dwProcessId);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);

            const DWORD pollMs = 50;
            DWORD waited = 0;
            while (waited < kBridgeStartupTimeoutMs)
            {
                HANDLE hw = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
                if (hw != nullptr)
                {
                    DWORD wr = WaitForSingleObject(hw, kBridgeStartupTimeoutMs - waited);
                    CloseHandle(hw);
                    if (wr == WAIT_OBJECT_0)
                    {
                        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent signaled after %lu ms",
                            waited);
                        launchOk = true;
                        break;
                    }
                }
                Sleep(pollMs);
                waited += pollMs;
            }
            if (!launchOk)
            {
                ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] timed out waiting for ReadyEvent");
            }
        }
        else
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] CreateProcessW failed (err=%lu)",
                GetLastError());
        }
    }

    ReleaseMutex(hLaunchMutex);
    CloseHandle(hLaunchMutex);
    ScciFmLog("LaunchBridgeProcessIfNeeded: return %d", launchOk ? 1 : 0);
    return launchOk;
}

//----------------------------------------------------------------------
// FmEngine_Create
//----------------------------------------------------------------------
SCCIFM_API FmEngineHandle SCCIFM_CALL FmEngine_Create(uint32_t sample_rate)
{
    ScciFmLog("FmEngine_Create: start (PID=%lu, sample_rate=%u)",
        GetCurrentProcessId(), sample_rate);

    if (!LaunchBridgeProcessIfNeeded())
    {
        ScciFmLog("FmEngine_Create: [FAIL] LaunchBridgeProcessIfNeeded returned false");
        return nullptr;
    }

    FmEngineOpaque* eng = new FmEngineOpaque();
    eng->sampleRate = sample_rate;

    if (!eng->transport.OpenAsClient(kBridgeStartupTimeoutMs))
    {
        ScciFmLog("FmEngine_Create: [FAIL] OpenAsClient returned false");
        delete eng;
        return nullptr;
    }
    ScciFmLog("FmEngine_Create: OpenAsClient succeeded");

    uint32_t slot = eng->transport.AcquireSlot();
    if (slot == UINT32_MAX)
    {
        ScciFmLog("FmEngine_Create: [FAIL] AcquireSlot failed (no free slot)");
        delete eng;
        return nullptr;
    }
    ScciFmLog("FmEngine_Create: AcquireSlot succeeded (slot=%u)", slot);

    ScciCmdPayload req = {};
    ScciResultPayload res = {};
    ScciIpcStatus initStatus = eng->transport.SendCommand(ScciCmd::ManagerEnsureInit, req, &res);
    ScciFmLog("FmEngine_Create: ManagerEnsureInit status=%d", static_cast<int>(initStatus));

    eng->connected = true;
    return reinterpret_cast<FmEngineHandle>(eng);
}

//----------------------------------------------------------------------
// FmEngine_Destroy
//----------------------------------------------------------------------
SCCIFM_API void SCCIFM_CALL FmEngine_Destroy(FmEngineHandle engine)
{
    if (engine == nullptr) return;
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);

    if (eng->connected)
    {
        for (auto& chip : eng->chips)
        {
            if (chip.bridgeHandle != UINT32_MAX)
            {
                ScciCmdPayload req = {};
                req.chipHandle = chip.bridgeHandle;
                ScciResultPayload res = {};
                eng->transport.SendCommand(ScciCmd::ChipRelease, req, &res);
            }
        }
        ScciCmdPayload req = {};
        ScciResultPayload res = {};
        eng->transport.SendCommand(ScciCmd::SlotRelease, req, &res);
        eng->transport.ReleaseSlot();
    }
    delete eng;
}

//----------------------------------------------------------------------
// FmEngine_Inquiry
// SCCI 対応・非対応問わず、テーブルに載っている全チップ数を返す。
//----------------------------------------------------------------------
SCCIFM_API uint32_t SCCIFM_CALL FmEngine_Inquiry(FmEngineHandle engine)
{
    if (engine == nullptr) return 0;
    return kChipTableSize;
}

//----------------------------------------------------------------------
// FmEngine_GetSupportedChip
// index 番目のチップ名を返す(範囲外は nullptr)。
//----------------------------------------------------------------------
SCCIFM_API const char* SCCIFM_CALL FmEngine_GetSupportedChip(
    FmEngineHandle engine, uint32_t index)
{
    if (engine == nullptr || index >= kChipTableSize) return nullptr;
    return kChipTable[index].name;
}

//----------------------------------------------------------------------
// FmEngine_AddChip
// チップ名文字列でチップを追加する。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_AddChip(
    FmEngineHandle engine, const char* name, uint32_t clock, uint32_t* out_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || name == nullptr || out_id == nullptr)
        return FM_ERR_INVALID_ARG;

    const ChipTableEntry* entry = FindChipEntry(name);
    if (entry == nullptr)
        return FM_ERR_UNKNOWN_CHIP;
    if (entry->scciType == kScciUnavailable)
        return FM_ERR_UNAVAILABLE;

    ScciCmdPayload req = {};
    req.chipAdd.scciChipType = static_cast<uint32_t>(entry->scciType);
    req.chipAdd.clock = (clock != 0) ? clock : entry->defClock;

    ScciResultPayload res = {};
    ScciIpcStatus status = eng->transport.SendCommand(ScciCmd::ChipAdd, req, &res);
    if (status != ScciIpcStatus::Ok)
        return FM_ERR_UNAVAILABLE;

    ChipInstance inst;
    inst.bridgeHandle = res.chipAdd.chipHandle;
    inst.dualPort     = entry->dualPort;
    inst.name         = entry->name;
    inst.actualClock  = res.chipAdd.actualClock;
    eng->chips.push_back(inst);
    *out_id = static_cast<uint32_t>(eng->chips.size() - 1);
    return FM_OK;
}

//----------------------------------------------------------------------
// FmEngine_GetChipName
//----------------------------------------------------------------------
SCCIFM_API const char* SCCIFM_CALL FmEngine_GetChipName(
    FmEngineHandle engine, uint32_t chip_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return nullptr;
    return eng->chips[chip_id].name.c_str();
}

//----------------------------------------------------------------------
// FmEngine_GetNativeRate
//----------------------------------------------------------------------
SCCIFM_API uint32_t SCCIFM_CALL FmEngine_GetNativeRate(
    FmEngineHandle engine, uint32_t chip_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return 0;
    return eng->chips[chip_id].actualClock;
}

//----------------------------------------------------------------------
// FmEngine_GetSampleRate
//----------------------------------------------------------------------
SCCIFM_API uint32_t SCCIFM_CALL FmEngine_GetSampleRate(FmEngineHandle engine)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr) return 0;
    return eng->sampleRate;
}

//----------------------------------------------------------------------
// FmEngine_Write
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_Write(
    FmEngineHandle engine, uint32_t chip_id,
    uint8_t reg, uint8_t value, uint32_t port)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return FM_ERR_INVALID_ARG;

    const ChipInstance& inst = eng->chips[chip_id];
    if (inst.bridgeHandle == UINT32_MAX) return FM_ERR_INVALID_ARG;

    uint32_t addr = reg;
    if (inst.dualPort && port == 1)
        addr += kPort1AddressOffset;

    ScciCmdPayload req = {};
    req.regWrite.chipHandle = inst.bridgeHandle;
    req.regWrite.addr = addr;
    req.regWrite.data = value;

    ScciResultPayload res = {};
    ScciIpcStatus status = eng->transport.SendCommand(ScciCmd::RegWrite, req, &res);
    return (status == ScciIpcStatus::Ok) ? FM_OK : FM_ERR_INVALID_ARG;
}

//----------------------------------------------------------------------
// FmEngine_SetGain / GetGain
// 実機にソフトウェアゲイン制御はないため no-op。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_SetGain(
    FmEngineHandle engine, uint32_t chip_id, float /*gain_l*/, float /*gain_r*/)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return FM_ERR_INVALID_ARG;
    return FM_OK;
}

SCCIFM_API FmResult SCCIFM_CALL FmEngine_GetGain(
    FmEngineHandle engine, uint32_t chip_id, float* out_gain_l, float* out_gain_r)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return FM_ERR_INVALID_ARG;
    if (out_gain_l) *out_gain_l = 1.0f;
    if (out_gain_r) *out_gain_r = 1.0f;
    return FM_OK;
}

//----------------------------------------------------------------------
// FmEngine_SetMemory / GetMemorySize
// ADPCM/PCM ROM はハードウェア側の構成に依存するため no-op。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_SetMemory(
    FmEngineHandle engine, uint32_t chip_id,
    FmMemoryType /*mem_type*/, const uint8_t* /*data*/, uint32_t /*size*/)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return FM_ERR_INVALID_ARG;
    return FM_OK;
}

SCCIFM_API uint32_t SCCIFM_CALL FmEngine_GetMemorySize(
    FmEngineHandle engine, uint32_t chip_id, FmMemoryType /*mem_type*/)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return 0;
    return 0;
}

//----------------------------------------------------------------------
// FmEngine_Generate
// 実機経路に対応する概念がないため常に FM_ERR_UNAVAILABLE を返す。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_Generate(
    FmEngineHandle /*engine*/, float* /*out_l*/, float* /*out_r*/, uint32_t /*samples*/)
{
    return FM_ERR_UNAVAILABLE;
}
