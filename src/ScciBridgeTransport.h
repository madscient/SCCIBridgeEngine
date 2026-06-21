#pragma once
//============================================================================
// ScciBridgeTransport.h
//
//  共有メモリ + イベントによる同期RPCの送受信ロジック。
//  64bitクライアント(FmEngineApiScci)と32bitブリッジ(scci_bridge32)の
//  両方からインクルードされる共通コード。
//
//  各プロセスは ScciBridgeTransport クラスのインスタンスを1つ持ち、
//  - クライアント側: Connect() でスロットを確保し、SendCommand() で
//                     ブリッジへコマンドを送る
//  - ブリッジ側    : OpenAsServer() で共有メモリを作成し、
//                     WaitForAnyRequest() で全スロットを監視する
//============================================================================

#include "ScciBridgeProtocol.h"
#include <Windows.h>
#include <string>
#include <cstdio>
#include <cstdarg>

//----------------------------------------------------------------------
// 軽量診断ログ(クライアント/サーバー共通)。
// OutputDebugStringW に出力するのみ(DebugView/Visual Studio出力欄で
// 確認できる)。ScciFmEngine.cpp 側の ScciFmLog (ファイルログ付き)とは
// 別の、本ヘッダ単体で完結する軽量版。性能上のホットパスでは使わない。
//----------------------------------------------------------------------
inline void ScciTransportLog(const wchar_t* fmt, ...)
{
    wchar_t buf[512];
    va_list args;
    va_start(args, fmt);
    vswprintf_s(buf, fmt, args);
    va_end(args);

    wchar_t line[600];
    swprintf_s(line, L"[ScciBridgeTransport] %s\n", buf);
    OutputDebugStringW(line);
}

//----------------------------------------------------------------------
// スロットごとのイベント名を生成する。
// 命名規則: "Local\ScciBridge_Slot<N>_Req_v1" / "..._Resp_v1"
//----------------------------------------------------------------------
inline std::wstring MakeSlotEventName(uint32_t slotIndex, bool isRequestEvent)
{
    wchar_t buf[128];
    swprintf_s(buf, L"Local\\ScciBridge_Slot%u_%s_v1",
               slotIndex, isRequestEvent ? L"Req" : L"Resp");
    return buf;
}

//----------------------------------------------------------------------
// ScciBridgeTransport
//   共有メモリのオープン/作成・スロット管理・コマンド送受信を担う。
//----------------------------------------------------------------------
class ScciBridgeTransport
{
public:
    ScciBridgeTransport() = default;

    ~ScciBridgeTransport()
    {
        Close();
    }

    //--------------------------------------------------------------
    // サーバー(ブリッジ)側: 共有メモリを新規作成して初期化する。
    // 既に存在する場合は既存のものを開く(多重起動防止はクライアント側の
    // ReadyEvent待機ロジックで行うため、ここでは単純化している)。
    //--------------------------------------------------------------
    bool OpenAsServer()
    {
        m_hMapping = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            nullptr,
            PAGE_READWRITE,
            0,
            sizeof(ScciBridgeSharedMem),
            kScciBridgeMappingName);

        if (m_hMapping == nullptr)
        {
            ScciTransportLog(L"OpenAsServer: [FAIL] CreateFileMappingW failed, GetLastError=%lu", GetLastError());
            return false;
        }

        const bool alreadyExists = (GetLastError() == ERROR_ALREADY_EXISTS);
        ScciTransportLog(L"OpenAsServer: CreateFileMappingW OK (alreadyExists=%d)", alreadyExists ? 1 : 0);

        m_pMem = static_cast<ScciBridgeSharedMem*>(
            MapViewOfFile(m_hMapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ScciBridgeSharedMem)));
        if (m_pMem == nullptr)
        {
            ScciTransportLog(L"OpenAsServer: [FAIL] MapViewOfFile failed, GetLastError=%lu", GetLastError());
            CloseHandle(m_hMapping);
            m_hMapping = nullptr;
            return false;
        }

        if (!alreadyExists)
        {
            // 新規作成時のみゼロ初期化してヘッダを書き込む
            ZeroMemory(m_pMem, sizeof(ScciBridgeSharedMem));
            m_pMem->magic   = kScciBridgeMagic;
            m_pMem->version = kScciBridgeVersion;
            for (uint32_t i = 0; i < kScciBridgeMaxSlots; ++i)
            {
                m_pMem->slots[i].slotIndex = i;
            }
        }

        // 各スロット用のイベントを作成(サーバー権限で作成。クライアントはOpenする)
        for (uint32_t i = 0; i < kScciBridgeMaxSlots; ++i)
        {
            std::wstring reqName  = MakeSlotEventName(i, true);
            std::wstring respName = MakeSlotEventName(i, false);
            m_hReqEvents[i]  = CreateEventW(nullptr, FALSE, FALSE, reqName.c_str());
            m_hRespEvents[i] = CreateEventW(nullptr, FALSE, FALSE, respName.c_str());
            if (m_hReqEvents[i] == nullptr || m_hRespEvents[i] == nullptr)
            {
                ScciTransportLog(L"OpenAsServer: [FAIL] CreateEventW for slot %u failed, GetLastError=%lu",
                    i, GetLastError());
                return false;
            }
        }
        ScciTransportLog(L"OpenAsServer: all %u slot events created OK", kScciBridgeMaxSlots);

        m_isServer = true;
        return true;
    }

    //--------------------------------------------------------------
    // サーバー側: 初期化完了をクライアントへ通知する。
    //
    // 重要: CreateEventWで作成したハンドルをここで CloseHandle すると、
    // このプロセス内に当該イベントオブジェクトへの参照が無くなり、
    // 名前付きオブジェクトとしての実体が消滅してしまう(他プロセスが
    // OpenEventWしても見つからなくなる)。そのため、ブリッジが生存
    // している間はハンドルをメンバ変数(m_hReadyEvent)として保持し
    // 続け、Close()が呼ばれるまで閉じない。
    //--------------------------------------------------------------
    void SignalReady()
    {
        if (m_pMem != nullptr)
        {
            InterlockedExchange(reinterpret_cast<volatile LONG*>(&m_pMem->bridgeReady), 1);
        }
        if (m_hReadyEvent == nullptr)
        {
            m_hReadyEvent = CreateEventW(nullptr, TRUE, FALSE, kScciBridgeReadyEventName);
            DWORD err = GetLastError();
            ScciTransportLog(L"SignalReady: CreateEventW(ReadyEvent) -> %s (GetLastError=%lu, alreadyExists=%d)",
                (m_hReadyEvent != nullptr) ? L"OK" : L"FAIL", err, (err == ERROR_ALREADY_EXISTS) ? 1 : 0);
        }
        if (m_hReadyEvent != nullptr)
        {
            BOOL ok = SetEvent(m_hReadyEvent);
            ScciTransportLog(L"SignalReady: SetEvent -> %s (GetLastError=%lu)",
                ok ? L"OK" : L"FAIL", GetLastError());
        }
        // m_hReadyEvent はここでは閉じない(Close()で解放する)
    }

    //--------------------------------------------------------------
    // クライアント側: 既存の共有メモリ・イベント群をオープンする。
    // ブリッジが未起動の場合は false を返す(呼び出し側が起動処理を行う)。
    //--------------------------------------------------------------
    bool OpenAsClient(DWORD waitForReadyMs)
    {
        // ブリッジ起動完了イベントを待つ(タイムアウト付き)
        HANDLE hReady = OpenEventW(SYNCHRONIZE, FALSE, kScciBridgeReadyEventName);
        if (hReady == nullptr)
        {
            ScciTransportLog(L"OpenAsClient: [FAIL] OpenEventW(ReadyEvent) failed, GetLastError=%lu",
                GetLastError());
            // イベントがまだ存在しない = ブリッジ未起動
            return false;
        }
        DWORD waitResult = WaitForSingleObject(hReady, waitForReadyMs);
        CloseHandle(hReady);
        if (waitResult != WAIT_OBJECT_0)
        {
            ScciTransportLog(L"OpenAsClient: [FAIL] WaitForSingleObject(ReadyEvent) waitResult=%lu", waitResult);
            return false;
        }
        ScciTransportLog(L"OpenAsClient: ReadyEvent OK");

        m_hMapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, kScciBridgeMappingName);
        if (m_hMapping == nullptr)
        {
            ScciTransportLog(L"OpenAsClient: [FAIL] OpenFileMappingW failed, GetLastError=%lu", GetLastError());
            return false;
        }
        ScciTransportLog(L"OpenAsClient: OpenFileMappingW OK");

        m_pMem = static_cast<ScciBridgeSharedMem*>(
            MapViewOfFile(m_hMapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ScciBridgeSharedMem)));
        if (m_pMem == nullptr)
        {
            ScciTransportLog(L"OpenAsClient: [FAIL] MapViewOfFile failed, GetLastError=%lu", GetLastError());
            CloseHandle(m_hMapping);
            m_hMapping = nullptr;
            return false;
        }
        ScciTransportLog(L"OpenAsClient: MapViewOfFile OK");

        if (m_pMem->magic != kScciBridgeMagic || m_pMem->version != kScciBridgeVersion)
        {
            ScciTransportLog(L"OpenAsClient: [FAIL] magic/version mismatch (magic=0x%08X, version=%u)",
                m_pMem->magic, m_pMem->version);
            // 不整合な共有メモリ(別バージョンのブリッジが残存している等)
            return false;
        }

        for (uint32_t i = 0; i < kScciBridgeMaxSlots; ++i)
        {
            std::wstring reqName  = MakeSlotEventName(i, true);
            std::wstring respName = MakeSlotEventName(i, false);
            m_hReqEvents[i]  = OpenEventW(EVENT_MODIFY_STATE, FALSE, reqName.c_str());
            m_hRespEvents[i] = OpenEventW(SYNCHRONIZE, FALSE, respName.c_str());
            if (m_hReqEvents[i] == nullptr || m_hRespEvents[i] == nullptr)
            {
                ScciTransportLog(L"OpenAsClient: [FAIL] OpenEventW for slot %u failed "
                    L"(req=%ls -> %s, resp=%ls -> %s, GetLastError=%lu)",
                    i, reqName.c_str(), (m_hReqEvents[i] != nullptr) ? L"OK" : L"NULL",
                    respName.c_str(), (m_hRespEvents[i] != nullptr) ? L"OK" : L"NULL",
                    GetLastError());
                return false;
            }
        }

        ScciTransportLog(L"OpenAsClient: all %u slot events opened OK", kScciBridgeMaxSlots);
        m_isServer = false;
        return true;
    }

    //--------------------------------------------------------------
    // クライアント側: 空きスロットを1つ確保する。
    // 戻り値: 確保したスロット番号。失敗時は UINT32_MAX。
    //--------------------------------------------------------------
    uint32_t AcquireSlot()
    {
        if (m_pMem == nullptr) return UINT32_MAX;

        for (uint32_t i = 0; i < kScciBridgeMaxSlots; ++i)
        {
            volatile LONG* pInUse = reinterpret_cast<volatile LONG*>(&m_pMem->slots[i].inUse);
            LONG prev = InterlockedCompareExchange(pInUse, 1, 0);
            if (prev == 0)
            {
                m_pMem->slots[i].ownerProcessId = GetCurrentProcessId();
                m_mySlot = i;
                return i;
            }
        }
        return UINT32_MAX; // 空きスロットなし
    }

    //--------------------------------------------------------------
    // クライアント側: 自分のスロットを解放する
    //--------------------------------------------------------------
    void ReleaseSlot()
    {
        if (m_pMem == nullptr || m_mySlot == UINT32_MAX) return;
        volatile LONG* pInUse = reinterpret_cast<volatile LONG*>(&m_pMem->slots[m_mySlot].inUse);
        InterlockedExchange(pInUse, 0);
        m_mySlot = UINT32_MAX;
    }

    //--------------------------------------------------------------
    // クライアント側: 自分のスロットを使ってコマンドを送信し、
    // 応答を待って結果を受け取る(同期RPC)。
    //--------------------------------------------------------------
    ScciIpcStatus SendCommand(ScciCmd cmd, const ScciCmdPayload& req,
                               ScciResultPayload* outResult, DWORD timeoutMs = 5000)
    {
        if (m_pMem == nullptr || m_mySlot == UINT32_MAX)
        {
            return ScciIpcStatus::ErrInvalidArg;
        }

        ScciBridgeSlot& slot = m_pMem->slots[m_mySlot];
        slot.request = req;
        slot.cmd     = cmd;

        SetEvent(m_hReqEvents[m_mySlot]);

        DWORD waitResult = WaitForSingleObject(m_hRespEvents[m_mySlot], timeoutMs);
        if (waitResult != WAIT_OBJECT_0)
        {
            return ScciIpcStatus::ErrTimeout;
        }

        if (outResult != nullptr)
        {
            *outResult = slot.result;
        }
        return slot.status;
    }

    //--------------------------------------------------------------
    // サーバー側: いずれかのスロットにリクエストが来るまで待機する。
    // 戻り値: リクエストが来たスロット番号。タイムアウト時はUINT32_MAX。
    //--------------------------------------------------------------
    uint32_t WaitForAnyRequest(DWORD timeoutMs)
    {
        DWORD waitResult = WaitForMultipleObjects(
            kScciBridgeMaxSlots, m_hReqEvents, FALSE, timeoutMs);

        if (waitResult >= WAIT_OBJECT_0 && waitResult < WAIT_OBJECT_0 + kScciBridgeMaxSlots)
        {
            return waitResult - WAIT_OBJECT_0;
        }
        return UINT32_MAX;
    }

    //--------------------------------------------------------------
    // サーバー側: 指定スロットの処理結果を書き込み、クライアントへ通知する
    //--------------------------------------------------------------
    void RespondToSlot(uint32_t slotIndex, ScciIpcStatus status, const ScciResultPayload& result)
    {
        if (m_pMem == nullptr || slotIndex >= kScciBridgeMaxSlots) return;
        ScciBridgeSlot& slot = m_pMem->slots[slotIndex];
        slot.result = result;
        slot.status = status;
        SetEvent(m_hRespEvents[slotIndex]);
    }

    ScciBridgeSharedMem* Mem() { return m_pMem; }
    uint32_t MySlot() const { return m_mySlot; }

    void Close()
    {
        for (uint32_t i = 0; i < kScciBridgeMaxSlots; ++i)
        {
            if (m_hReqEvents[i])  { CloseHandle(m_hReqEvents[i]);  m_hReqEvents[i]  = nullptr; }
            if (m_hRespEvents[i]) { CloseHandle(m_hRespEvents[i]); m_hRespEvents[i] = nullptr; }
        }
        if (m_hReadyEvent != nullptr)
        {
            CloseHandle(m_hReadyEvent);
            m_hReadyEvent = nullptr;
        }
        if (m_pMem != nullptr)
        {
            UnmapViewOfFile(m_pMem);
            m_pMem = nullptr;
        }
        if (m_hMapping != nullptr)
        {
            CloseHandle(m_hMapping);
            m_hMapping = nullptr;
        }
    }

private:
    HANDLE                m_hMapping    = nullptr;
    ScciBridgeSharedMem*  m_pMem        = nullptr;
    HANDLE                m_hReqEvents[kScciBridgeMaxSlots]  = {};
    HANDLE                m_hRespEvents[kScciBridgeMaxSlots] = {};
    HANDLE                m_hReadyEvent = nullptr; // SignalReady()で作成し、Close()まで保持し続ける
    uint32_t              m_mySlot      = UINT32_MAX;
    bool                  m_isServer    = false;
};
