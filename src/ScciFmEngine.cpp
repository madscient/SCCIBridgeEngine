//============================================================================
// ScciFmEngine.cpp
//
//  ScciFmEngine.dll の実装本体。
//
//  YMEngine (https://github.com/madscient/YMEngine) の DLL公開API
//  「FmEngineApi.h」と関数シグネチャ互換を持つ ScciFmEngine.h を、
//  SCCI(scci.dll)向けに実装したもの。本DLLは他の任意のアプリケーション
//  からリンクして利用できる(examples/main.cpp はその使用例の1つ)。
//
//  scci.dllは32bitバイナリのため、64bitプロセスから直接ロードする
//  ことができない。そのため本実装は直接scci.dllを呼ばず、
//  32bitブリッジプロセス(scci_bridge32.exe)へ共有メモリ+イベントで
//  リクエストを送り、実際のレジスタ送信はブリッジ側で行う。
//
//  アーキテクチャ:
//    [64bit] 任意のアプリケーション + ScciFmEngine.dll(本ファイル)
//        │  共有メモリ + イベント (ScciBridgeTransport)
//        ▼
//    [32bit] scci_bridge32.exe ── scci.dll(32bit) ── 実機ハードウェア
//
//  ブリッジプロセスの起動:
//    FmEngine_Create() 呼び出し時、共有メモリ上のReadyEventが既に
//    シグナル状態であれば既存ブリッジに接続する。存在しなければ
//    CreateProcessで scci_bridge32.exe を起動し、起動完了を待つ。
//    複数のクライアントプロセスが同時にFmEngine_Create()しても、
//    最初の1プロセスだけがブリッジを起動し、後続は既存ブリッジに
//    相乗りする(スロット方式で複数クライアントを区別)。
//
//  本DLLをビルドするプロジェクトでは SCCIFM_EXPORTS を定義すること
//  (ScciFmEngine.h が dllexport 属性に切り替わる)。利用側アプリでは
//  何も定義せず #include "ScciFmEngine.h" するだけで dllimport になる。
//
//  対応チップ・非対応機能は README.md を参照。
//============================================================================

#define SCCIFM_EXPORTS
#include "ScciFmEngine.h"

#include "ScciBridgeProtocol.h"
#include "ScciBridgeTransport.h"
#include "SCCIDefines.h"   // SC_CHIP_TYPE / SC_CLOCK_* 定数

#include <Windows.h>
#include <map>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>

//----------------------------------------------------------------------
// 診断ログ。
//
// ScciFmEngine.dll はコンソールを持たないため、原因切り分けのために
// 以下の2系統へ同時に出力する。
//   1. OutputDebugStringA: DebugView (Sysinternals) や Visual Studio の
//      [出力]ウィンドウ(デバッグ実行時)でリアルタイムに確認できる。
//   2. %TEMP%\ScciFmEngine.log への追記。DebugViewが無い環境でも
//      メモ帳等で後から確認できる。
//
// 本ログはエラー切り分け専用であり、性能上のホットパス
// (FmEngine_Write等、1音ごとに頻繁に呼ばれる関数)には入れていない。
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

    // %TEMP%\ScciFmEngine.log にも追記する(DebugViewが無い環境向け)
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
// OPNA(YM2608)/OPNB(YM2610)/OPNBB(YM2610B)等、FM部がポートA/Bの
// 2系統に分かれているチップで使用する一般的な規約です。
//----------------------------------------------------------------------
static const uint32_t kPort1AddressOffset = 0x100;

// ブリッジプロセスの実行ファイル名。ScciFmEngine.dll を使う
// アプリケーションの実行ファイルと同じフォルダに配置すること。
static const wchar_t* const kBridgeExeName = L"scci_bridge32.exe";

// ブリッジ起動待ちの最大時間(ms)
static const DWORD kBridgeStartupTimeoutMs = 10000;

//----------------------------------------------------------------------
// FmChipType(ymfm系) -> SCCI SC_CHIP_TYPE 対応表。
//----------------------------------------------------------------------
struct ScciChipMapping {
    uint32_t     scciType;       // SC_CHIP_TYPE の値
    uint32_t     defaultClock;
    bool         hasDualPort;    // port=1(拡張側)を持つか
    const char*  displayName;
};

static const std::map<int, ScciChipMapping> kFmChipMap = {
    { FM_CHIP_OPN,   { SC_TYPE_YM2203,  SC_CLOCK_3993600, false, "YM2203(OPN)"   } },
    { FM_CHIP_OPNA,  { SC_TYPE_YM2608,  SC_CLOCK_7987200, true,  "YM2608(OPNA)"  } },
    { FM_CHIP_OPNB,  { SC_TYPE_YM2610,  SC_CLOCK_8000000, true,  "YM2610(OPNB)"  } },
    { FM_CHIP_OPNBB, { SC_TYPE_YM2610B, SC_CLOCK_8000000, true,  "YM2610B(OPNBB)"} },
    { FM_CHIP_OPN2,  { SC_TYPE_YM2612,  SC_CLOCK_7670454, false, "YM2612(OPN2)"  } },
    { FM_CHIP_OPM,   { SC_TYPE_YM2151,  SC_CLOCK_4000000, false, "YM2151(OPM)"   } },
};

static const std::map<int, ScciChipMapping> kExtChipMap = {
    { FM_CHIP_EXT_SSG,  { SC_TYPE_AY8910,  SC_CLOCK_1789773, false, "AY8910(SSG)"  } },
    { FM_CHIP_EXT_DCSG, { SC_TYPE_SN76489, SC_CLOCK_3579545, false, "SN76489(DCSG)"} },
    // SCC/SAAはSCCIDefines.hのSC_CHIP_TYPEに該当が無いため非対応
};

//----------------------------------------------------------------------
// 内部チップ管理エントリ (64bit側のID -> ブリッジ側ハンドルの対応)
//----------------------------------------------------------------------
struct ChipInstance {
    uint32_t    bridgeHandle = UINT32_MAX; // ブリッジ側のチップハンドル
    bool        hasDualPort  = false;
    std::string displayName;
    uint32_t    actualClock  = 0;
};

//----------------------------------------------------------------------
// プロセス全体で1つのブリッジ接続を共有する。
// (FmEngineHandle = 論理的なエンジンインスタンスだが、ブリッジとの
//  物理接続はプロセス内で1本に集約し、各エンジンはスロットを共有しない
//  よう、エンジンごとに個別スロットを確保する設計とする)
//----------------------------------------------------------------------
struct FmEngineOpaque {
    ScciBridgeTransport       transport;
    uint32_t                  sampleRate = 0;
    std::vector<ChipInstance> chips; // index = chip_id (FmEngine_AddChip等の戻り値)
    bool                      connected = false;
};

struct WasapiOpaque {
    FmEngineHandle engine = nullptr;
};

//----------------------------------------------------------------------
// ブリッジプロセスを起動する(まだ起動していない場合)。
// 自プロセスの実行ファイルと同じフォルダから scci_bridge32.exe を探す。
//----------------------------------------------------------------------
static bool LaunchBridgeProcessIfNeeded()
{
    ScciFmLog("LaunchBridgeProcessIfNeeded: start (PID=%lu)", GetCurrentProcessId());

    // 既にReadyEventが存在し、シグナル済みなら起動不要
    HANDLE hReady = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
    if (hReady != nullptr)
    {
        DWORD waitResult = WaitForSingleObject(hReady, 0);
        CloseHandle(hReady);
        if (waitResult == WAIT_OBJECT_0)
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: existing ReadyEvent found and signaled -> reuse");
            return true; // 既に起動済み・準備完了
        }
        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent exists but NOT signaled (waitResult=%lu)", waitResult);
        // イベントは存在するが未シグナル = 他プロセスが起動処理中の可能性。
        // 少し待ってから呼び出し元のOpenAsClientに委ねる。
    }
    else
    {
        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent not found (GetLastError=%lu) -> will launch bridge",
            GetLastError());
    }

    // 自プロセスの実行ファイルと同じフォルダのパスを取得
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos)
    {
        dir = dir.substr(0, pos + 1);
    }
    else
    {
        dir.clear();
    }
    std::wstring bridgePath = dir + kBridgeExeName;
    ScciFmLog("LaunchBridgeProcessIfNeeded: bridgePath=%ls", bridgePath.c_str());

    // 起動前に、ブリッジの実行ファイルが本当にそこに存在するか確認しておく
    // (CreateProcessWは存在しないパスでも特定条件下で別の解釈をすることがあるため、
    //  事前にGetFileAttributesWで明示的にチェックする)
    DWORD attrs = GetFileAttributesW(bridgePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES)
    {
        ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] scci_bridge32.exe not found at %ls (GetLastError=%lu)",
            bridgePath.c_str(), GetLastError());
    }

    // 多重起動防止: 名前付きミューテックスで「起動試行中」を排他制御
    HANDLE hLaunchMutex = CreateMutexW(nullptr, FALSE, L"Local\\ScciBridge_LaunchMutex_v1");
    if (hLaunchMutex == nullptr)
    {
        ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] CreateMutexW failed (GetLastError=%lu)", GetLastError());
        return false;
    }
    WaitForSingleObject(hLaunchMutex, INFINITE);

    // ミューテックス取得後、再度ReadyEventを確認(他プロセスが起動完了させた可能性)
    bool alreadyReady = false;
    {
        HANDLE hReady2 = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
        if (hReady2 != nullptr)
        {
            if (WaitForSingleObject(hReady2, 0) == WAIT_OBJECT_0)
            {
                alreadyReady = true;
            }
            CloseHandle(hReady2);
        }
    }
    ScciFmLog("LaunchBridgeProcessIfNeeded: after mutex, alreadyReady=%d", alreadyReady ? 1 : 0);

    bool launchOk = alreadyReady;
    if (!alreadyReady)
    {
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};

        // CREATE_NEW_PROCESS_GROUP: 本体終了時にブリッジを巻き込んで
        // 終了させないため独立したプロセスグループとして起動する。
        BOOL created = CreateProcessW(
            bridgePath.c_str(),
            nullptr,
            nullptr, nullptr,
            FALSE,
            CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW,
            nullptr,
            dir.empty() ? nullptr : dir.c_str(),
            &si, &pi);

        if (created)
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: CreateProcessW succeeded (bridge PID=%lu)", pi.dwProcessId);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);

            // 起動完了(ReadyEvent)を待つ
            HANDLE hReadyWait = nullptr;
            const DWORD pollIntervalMs = 50;
            DWORD waited = 0;
            while (waited < kBridgeStartupTimeoutMs)
            {
                hReadyWait = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
                if (hReadyWait != nullptr)
                {
                    DWORD wr = WaitForSingleObject(hReadyWait, kBridgeStartupTimeoutMs - waited);
                    CloseHandle(hReadyWait);
                    if (wr == WAIT_OBJECT_0)
                    {
                        ScciFmLog("LaunchBridgeProcessIfNeeded: ReadyEvent signaled after %lu ms", waited);
                        launchOk = true;
                        break;
                    }
                }
                Sleep(pollIntervalMs);
                waited += pollIntervalMs;
            }

            if (!launchOk)
            {
                ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] timed out waiting for ReadyEvent "
                          "after %lu ms (hReadyWait was %s found)",
                          kBridgeStartupTimeoutMs, (hReadyWait != nullptr) ? "" : "NOT");
            }
        }
        else
        {
            ScciFmLog("LaunchBridgeProcessIfNeeded: [ERROR] CreateProcessW failed (GetLastError=%lu, path=%ls)",
                GetLastError(), bridgePath.c_str());
            launchOk = false;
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
    ScciFmLog("FmEngine_Create: start (PID=%lu, sample_rate=%u)", GetCurrentProcessId(), sample_rate);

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
        // 全スロット使用中(同時接続上限に到達)
        ScciFmLog("FmEngine_Create: [FAIL] AcquireSlot returned UINT32_MAX (no free slot)");
        delete eng;
        return nullptr;
    }
    ScciFmLog("FmEngine_Create: AcquireSlot succeeded (slot=%u)", slot);

    // ManagerEnsureInit はブリッジ側で起動時に既に実行済みだが、
    // 念のため明示的に1回送っておく(冪等)。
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
        // 自分が確保した全チップを解放
        for (size_t i = 0; i < eng->chips.size(); ++i)
        {
            if (eng->chips[i].bridgeHandle != UINT32_MAX)
            {
                ScciCmdPayload req = {};
                req.chipHandle = eng->chips[i].bridgeHandle;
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
// 共通: チップ追加処理本体
//----------------------------------------------------------------------
static FmResult addChipCommon(FmEngineOpaque* eng, const ScciChipMapping* mapping,
                               uint32_t clock, uint32_t* out_id)
{
    if (eng == nullptr || !eng->connected || mapping == nullptr || out_id == nullptr)
    {
        return FM_ERR_INVALID_ARG;
    }

    ScciCmdPayload req = {};
    req.chipAdd.scciChipType = mapping->scciType;
    req.chipAdd.clock = (clock != 0) ? clock : mapping->defaultClock;

    ScciResultPayload res = {};
    ScciIpcStatus status = eng->transport.SendCommand(ScciCmd::ChipAdd, req, &res);
    if (status != ScciIpcStatus::Ok)
    {
        return FM_ERR_INVALID_ARG;
    }

    ChipInstance inst;
    inst.bridgeHandle = res.chipAdd.chipHandle;
    inst.hasDualPort  = mapping->hasDualPort;
    inst.displayName  = mapping->displayName;
    inst.actualClock  = res.chipAdd.actualClock;

    eng->chips.push_back(inst);
    *out_id = static_cast<uint32_t>(eng->chips.size() - 1);
    return FM_OK;
}

//----------------------------------------------------------------------
// FmEngine_AddChip
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_AddChip(
    FmEngineHandle engine, FmChipType type, uint32_t clock, uint32_t* out_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || out_id == nullptr) return FM_ERR_INVALID_ARG;

    auto it = kFmChipMap.find(static_cast<int>(type));
    if (it == kFmChipMap.end())
    {
        return FM_ERR_INVALID_ARG; // SCCIが対応していないチップ種別
    }
    return addChipCommon(eng, &it->second, clock, out_id);
}

//----------------------------------------------------------------------
// FmEngine_AddExtChip
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_AddExtChip(
    FmEngineHandle engine, FmChipTypeExt type, uint32_t clock, uint32_t* out_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || out_id == nullptr) return FM_ERR_INVALID_ARG;

    auto it = kExtChipMap.find(static_cast<int>(type));
    if (it == kExtChipMap.end())
    {
        return FM_ERR_INVALID_ARG;
    }
    return addChipCommon(eng, &it->second, clock, out_id);
}

//----------------------------------------------------------------------
// FmEngine_GetChipName
//----------------------------------------------------------------------
SCCIFM_API const char* SCCIFM_CALL FmEngine_GetChipName(
    FmEngineHandle engine, uint32_t chip_id)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return "(invalid)";
    return eng->chips[chip_id].displayName.c_str();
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
    FmEngineHandle engine, uint32_t chip_id, uint8_t reg, uint8_t value, uint32_t port)
{
    FmEngineOpaque* eng = reinterpret_cast<FmEngineOpaque*>(engine);
    if (eng == nullptr || chip_id >= eng->chips.size()) return FM_ERR_INVALID_ARG;

    const ChipInstance& inst = eng->chips[chip_id];
    if (inst.bridgeHandle == UINT32_MAX) return FM_ERR_INVALID_ARG;

    uint32_t addr = reg;
    if (inst.hasDualPort && port == 1)
    {
        addr += kPort1AddressOffset;
    }

    ScciCmdPayload req = {};
    req.regWrite.chipHandle = inst.bridgeHandle;
    req.regWrite.addr = addr;
    req.regWrite.data = value;

    ScciResultPayload res = {};
    ScciIpcStatus status = eng->transport.SendCommand(ScciCmd::RegWrite, req, &res);
    return (status == ScciIpcStatus::Ok) ? FM_OK : FM_ERR_INVALID_ARG;
}

//----------------------------------------------------------------------
// FmEngine_SetGain / FmEngine_GetGain
// 実機にソフトウェアゲイン制御は無いため no-op。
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
// FmEngine_SetMemory / FmEngine_GetMemorySize
// ADPCM/PCM ROMは実機ハードウェア側の構成に依存するため no-op。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_SetMemory(
    FmEngineHandle engine, uint32_t chip_id, FmMemoryType /*mem_type*/,
    const uint8_t* /*data*/, uint32_t /*size*/)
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
// SCCIは実機へ直接レジスタ送信する方式のため未対応。
//----------------------------------------------------------------------
SCCIFM_API FmResult SCCIFM_CALL FmEngine_Generate(
    FmEngineHandle /*engine*/, float* /*out_l*/, float* /*out_r*/, uint32_t /*samples*/)
{
    return FM_ERR_INVALID_ARG;
}

//========================================================================
// Wasapi_* : SCCI経路では音声はハードウェア側で生成されるため不要。
// main.cpp を無改造のまま動かすためのダミー実装(全て成功扱い)。
//========================================================================

SCCIFM_API WasapiHandle SCCIFM_CALL Wasapi_Create(FmEngineHandle engine, int /*exclusive*/)
{
    WasapiOpaque* w = new WasapiOpaque();
    w->engine = engine;
    return reinterpret_cast<WasapiHandle>(w);
}

SCCIFM_API WasapiHandle SCCIFM_CALL Wasapi_CreateWithDevice(
    FmEngineHandle engine, int /*exclusive*/, const wchar_t* /*device_id*/)
{
    WasapiOpaque* w = new WasapiOpaque();
    w->engine = engine;
    return reinterpret_cast<WasapiHandle>(w);
}

SCCIFM_API uint32_t SCCIFM_CALL Wasapi_GetDeviceCount(void)
{
    return 0;
}

SCCIFM_API FmResult SCCIFM_CALL Wasapi_GetDeviceId(
    uint32_t /*index*/, wchar_t* buf, uint32_t buf_len)
{
    if (buf != nullptr && buf_len > 0) buf[0] = L'\0';
    return FM_ERR_INVALID_ARG;
}

SCCIFM_API FmResult SCCIFM_CALL Wasapi_GetDeviceName(
    uint32_t /*index*/, wchar_t* buf, uint32_t buf_len)
{
    if (buf != nullptr && buf_len > 0) buf[0] = L'\0';
    return FM_ERR_INVALID_ARG;
}

SCCIFM_API int SCCIFM_CALL Wasapi_IsDefaultDevice(uint32_t /*index*/)
{
    return 0;
}

SCCIFM_API void SCCIFM_CALL Wasapi_Destroy(WasapiHandle wasapi)
{
    WasapiOpaque* w = reinterpret_cast<WasapiOpaque*>(wasapi);
    delete w;
}

SCCIFM_API FmResult SCCIFM_CALL Wasapi_Start(WasapiHandle wasapi)
{
    if (wasapi == nullptr) return FM_ERR_INVALID_ARG;
    return FM_OK;
}

SCCIFM_API FmResult SCCIFM_CALL Wasapi_Stop(WasapiHandle wasapi)
{
    if (wasapi == nullptr) return FM_ERR_INVALID_ARG;
    return FM_OK;
}

SCCIFM_API uint32_t SCCIFM_CALL Wasapi_GetSampleRate(WasapiHandle wasapi)
{
    WasapiOpaque* w = reinterpret_cast<WasapiOpaque*>(wasapi);
    if (w == nullptr || w->engine == nullptr) return 0;
    return FmEngine_GetSampleRate(w->engine);
}
