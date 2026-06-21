//============================================================================
// scci_bridge32.cpp
//
//  32bit実行ファイル。scci.dll(32bitバイナリ)を実際にロードし、
//  共有メモリ経由で64bitクライアント(FmEngineApiScci)からのコマンドを
//  受け取って処理する常駐ブリッジプロセス。
//
//  64bit本体からは直接 CreateProcess で起動される想定(コマンドライン
//  引数は使用しない)。
//
//  対応コマンド: ScciBridgeProtocol.h の ScciCmd を参照。
//
//  終了条件:
//    - 全クライアントが切断し、最後のクライアントが BridgeShutdown を
//      送ってきた場合
//    - 一定時間(kIdleShutdownMs)、誰からも接続されないまま経過した場合
//      (孤立プロセス化を防ぐための保険)
//============================================================================

#include "ScciBridgeProtocol.h"
#include "ScciBridgeTransport.h"
#include "scci.h"
#include "SCCIDefines.h"

#include <Windows.h>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <ctime>

//----------------------------------------------------------------------
// scci.dll エントリポイント名
//----------------------------------------------------------------------
static const char* kEntryPointName = "getSoundInterfaceManager";

// 接続者ゼロのままこの時間(ms)経過したらブリッジを自動終了する
static const DWORD kIdleShutdownMs = 5 * 60 * 1000; // 5分

//----------------------------------------------------------------------
// ブリッジが管理するチップインスタンス
//----------------------------------------------------------------------
struct BridgeChipEntry {
    SoundChip* pChip = nullptr;
    bool       used  = false;
};

//----------------------------------------------------------------------
// ログ出力。
//
// コンソールへの出力(printf)に加えて、%TEMP%\ScciBridge32.log にも
// 追記する。本ブリッジは sample_app 等から CREATE_NO_WINDOW で自動
// 起動されることが多く、その場合はコンソールが存在しないため printf
// の出力はどこにも残らない。ファイルログを併用することで、自動起動
// 時に何が起きているか(scci.dllのロード失敗等)を後から確認できる。
//----------------------------------------------------------------------
static void Log(const char* fmt, ...)
{
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    SYSTEMTIME st;
    GetLocalTime(&st);

    printf("[%02d:%02d:%02d] %s\n", st.wHour, st.wMinute, st.wSecond, buf);
    fflush(stdout);

    char tempPath[MAX_PATH] = {};
    if (GetTempPathA(MAX_PATH, tempPath) > 0)
    {
        char logPath[MAX_PATH + 32];
        snprintf(logPath, sizeof(logPath), "%sScciBridge32.log", tempPath);
        FILE* fp = nullptr;
        if (fopen_s(&fp, logPath, "a") == 0 && fp != nullptr)
        {
            fprintf(fp, "[%02d:%02d:%02d] %s\n", st.wHour, st.wMinute, st.wSecond, buf);
            fclose(fp);
        }
    }
}

//----------------------------------------------------------------------
// ブリッジ本体: scci.dllのロードからコマンド処理ループまでを管理する
//----------------------------------------------------------------------
class ScciBridgeServer
{
public:
    bool Initialize()
    {
        // 環境情報を記録しておく(手動起動と自動起動で差異がないか確認するため)
        char exePathA[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, exePathA, MAX_PATH);
        char cwdA[MAX_PATH] = {};
        GetCurrentDirectoryA(MAX_PATH, cwdA);
        Log("Bridge process started. PID=%lu", GetCurrentProcessId());
        Log("  exe path        : %s", exePathA);
        Log("  current dir     : %s", cwdA);

        Log("scci.dll をロードしています...");
        m_hDll = LoadLibrary((LPCSTR)"scci");
        if (m_hDll == nullptr)
        {
            Log("[ERROR] scci.dll のロードに失敗しました (GetLastError=%lu)", GetLastError());
            return false;
        }

        FARPROC proc = GetProcAddress(m_hDll, kEntryPointName);
        if (proc == nullptr)
        {
            Log("[ERROR] エントリポイント %s が見つかりません", kEntryPointName);
            FreeLibrary(m_hDll);
            m_hDll = nullptr;
            return false;
        }

        SCCIFUNC entryFunc = reinterpret_cast<SCCIFUNC>(proc);
        m_pManager = entryFunc();
        if (m_pManager == nullptr)
        {
            Log("[ERROR] SoundInterfaceManager の取得に失敗しました");
            FreeLibrary(m_hDll);
            m_hDll = nullptr;
            return false;
        }

        m_pManager->initializeInstance();
        m_pManager->reset();
        m_pManager->setDelay(20);
        m_pManager->init();

        Log("scci.dll の初期化が完了しました");

        if (!m_transport.OpenAsServer())
        {
            Log("[ERROR] 共有メモリの作成に失敗しました");
            return false;
        }
        m_transport.SignalReady();
        Log("ブリッジ準備完了。クライアントからの接続を待機します。");

        return true;
    }

    void Run()
    {
        DWORD idleStart = GetTickCount();
        bool everConnected = false;

        for (;;)
        {
            uint32_t slotIndex = m_transport.WaitForAnyRequest(1000);
            if (slotIndex == UINT32_MAX)
            {
                // タイムアウト: アイドル監視
                if (!everConnected && (GetTickCount() - idleStart) > kIdleShutdownMs)
                {
                    Log("接続が一度もないまま %lu ms 経過したため終了します", kIdleShutdownMs);
                    break;
                }
                continue;
            }

            everConnected = true;
            HandleRequest(slotIndex);

            if (m_shutdownRequested)
            {
                Log("シャットダウン要求を受信したため終了します");
                break;
            }
        }
    }

    void Shutdown()
    {
        if (m_pManager != nullptr)
        {
            m_pManager->sendData();
            m_pManager->releaseAllSoundChip();
            m_pManager->releaseAllInterface();
            m_pManager->releaseInstance();
        }
        if (m_hDll != nullptr)
        {
            FreeLibrary(m_hDll);
            m_hDll = nullptr;
        }
        m_transport.Close();
        Log("ブリッジを終了しました");
    }

private:
    void HandleRequest(uint32_t slotIndex)
    {
        ScciBridgeSharedMem* pMem = m_transport.Mem();
        ScciBridgeSlot& slot = pMem->slots[slotIndex];

        ScciCmd cmd = slot.cmd;
        ScciCmdPayload req = slot.request;
        ScciResultPayload result = {};
        ScciIpcStatus status = ScciIpcStatus::Ok;

        switch (cmd)
        {
        case ScciCmd::ManagerEnsureInit:
            // Initialize()で既に実行済みのため何もしない(冪等)
            status = ScciIpcStatus::Ok;
            break;

        case ScciCmd::ChipAdd:
            status = HandleChipAdd(req.chipAdd, result.chipAdd);
            break;

        case ScciCmd::ChipRelease:
            status = HandleChipRelease(req.chipHandle);
            break;

        case ScciCmd::ChipGetInfo:
            status = HandleChipGetInfo(req.chipHandle, result.chipInfo);
            break;

        case ScciCmd::RegWrite:
            status = HandleRegWrite(req.regWrite);
            break;

        case ScciCmd::SlotRelease:
            // クライアント切断: 接続数を減らす(参照カウントは
            // スロットのinUseフラグで自然に管理されているため、
            // ここでは特別な処理は不要)
            status = ScciIpcStatus::Ok;
            break;

        case ScciCmd::BridgeShutdown:
            m_shutdownRequested = true;
            status = ScciIpcStatus::Ok;
            break;

        default:
            status = ScciIpcStatus::ErrUnknownCommand;
            break;
        }

        m_transport.RespondToSlot(slotIndex, status, result);
    }

    ScciIpcStatus HandleChipAdd(const ChipAddRequest& req, ChipAddResult& outResult)
    {
        if (m_pManager == nullptr) return ScciIpcStatus::ErrSccDllLoadFailed;

        SoundChip* pChip = m_pManager->getSoundChip(
            static_cast<SC_CHIP_TYPE>(req.scciChipType), req.clock);
        if (pChip == nullptr)
        {
            Log("[WARN] ChipAdd 失敗: type=%u clock=%u", req.scciChipType, req.clock);
            return ScciIpcStatus::ErrChipNotFound;
        }

        // 空きスロットを探す(無ければ追加)
        uint32_t handle = UINT32_MAX;
        for (size_t i = 0; i < m_chips.size(); ++i)
        {
            if (!m_chips[i].used)
            {
                handle = static_cast<uint32_t>(i);
                break;
            }
        }
        if (handle == UINT32_MAX)
        {
            handle = static_cast<uint32_t>(m_chips.size());
            m_chips.push_back({});
        }

        m_chips[handle].pChip = pChip;
        m_chips[handle].used  = true;

        outResult.chipHandle  = handle;
        outResult.actualClock = pChip->getSoundChipClock();

        Log("ChipAdd 成功: handle=%u type=%u clock=%u(要求)->%u(実)",
            handle, req.scciChipType, req.clock, outResult.actualClock);

        return ScciIpcStatus::Ok;
    }

    ScciIpcStatus HandleChipRelease(uint32_t handle)
    {
        if (handle >= m_chips.size() || !m_chips[handle].used)
        {
            return ScciIpcStatus::ErrInvalidArg;
        }
        if (m_pManager != nullptr && m_chips[handle].pChip != nullptr)
        {
            m_pManager->releaseSoundChip(m_chips[handle].pChip);
        }
        m_chips[handle].pChip = nullptr;
        m_chips[handle].used  = false;
        Log("ChipRelease: handle=%u", handle);
        return ScciIpcStatus::Ok;
    }

    ScciIpcStatus HandleChipGetInfo(uint32_t handle, ChipInfoResult& outResult)
    {
        if (handle >= m_chips.size() || !m_chips[handle].used)
        {
            return ScciIpcStatus::ErrInvalidArg;
        }
        SoundChip* pChip = m_chips[handle].pChip;
        SCCI_SOUND_CHIP_INFO* pInfo = pChip->getSoundChipInfo();
        if (pInfo == nullptr)
        {
            return ScciIpcStatus::ErrInvalidArg;
        }

        ZeroMemory(&outResult, sizeof(outResult));
        strncpy_s(outResult.chipName, pInfo->cSoundChipName, sizeof(outResult.chipName) - 1);
        outResult.actualClock = pChip->getSoundChipClock();
        outResult.isUsed      = pInfo->bIsUsed ? 1u : 0u;

        return ScciIpcStatus::Ok;
    }

    ScciIpcStatus HandleRegWrite(const RegWriteRequest& req)
    {
        if (req.chipHandle >= m_chips.size() || !m_chips[req.chipHandle].used)
        {
            return ScciIpcStatus::ErrInvalidArg;
        }
        SoundChip* pChip = m_chips[req.chipHandle].pChip;
        BOOL ok = pChip->setRegister(req.addr, req.data);
        return ok ? ScciIpcStatus::Ok : ScciIpcStatus::ErrInvalidArg;
    }

    HMODULE                 m_hDll = nullptr;
    SoundInterfaceManager*  m_pManager = nullptr;
    ScciBridgeTransport     m_transport;
    std::vector<BridgeChipEntry> m_chips;
    bool                    m_shutdownRequested = false;
};

//----------------------------------------------------------------------
// main
//----------------------------------------------------------------------
int main()
{
    Log("==================================================");
    Log(" SCCI Bridge (32bit) 起動");
    Log("==================================================");

    ScciBridgeServer server;
    if (!server.Initialize())
    {
        Log("[FATAL] 初期化に失敗しました。終了します。");
        return 1;
    }

    server.Run();
    server.Shutdown();

    return 0;
}
