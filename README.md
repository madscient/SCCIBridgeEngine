# SCCIBridgeEngine

**SCCI (`scci.dll`) 経由で実機FM音源ハードウェアを操作するための
Windows DLLライブラリ。**

**FmEngineApi**と**関数シグネチャ互換**のAPI (`ScciFmEngine.h`) を
提供し、ソフトウェアシンセシス(ymfm)の代わりにSPFM/RE:birth等の
実機ハードウェアへレジスタを送信して発音させます。

`scci.dll`(32bit専用)を64bitアプリケーションから利用できるよう、
内部的に32bitブリッジプロセスを自動起動し、共有メモリ経由のIPCで
中継します。利用側はこの仕組みを意識する必要はなく、`ScciFmEngine.h`
のAPIを呼ぶだけで実機ハードウェアを操作できます。

テストアプリは [FMEngineTest](https://github.com/madscient/FMEngineTest) を使用してください。

## メイン成果物

| 成果物 | 説明 |
|---|---|
| **`ScciFmEngine.dll`** | ライブラリ本体。任意のアプリケーションからリンクして使用 |
| **`ScciFmEngine.lib`** | 上記のインポートライブラリ |
| **`ScciFmEngine.h`** | 公開ヘッダ(`include/`) |
| **`scci_bridge32.exe`** | `scci.dll`(32bit)を実際にロードする常駐ブリッジ。`ScciFmEngine.dll`が自動起動する |

## アーキテクチャ

```
任意のアプリケーション(64bit)            共有メモリ            scci_bridge32.exe(32bit)
  └─ ScciFmEngine.dll  ─────────────────────────────────────►  scci.dll をロード
     (IPCクライアント)  ◄─────────────────────────────────────  実機へレジスタ送信
                                (スロット毎のReq/Resp                    │
                                 イベントで同期)                          ▼
                                                              実機ハードウェア
                                                          (SPFM / RE:birth 等)
```

- `ScciFmEngine.dll` は `FmEngine_Create()` 呼び出し時、ブリッジが
  未起動なら `CreateProcess` で `scci_bridge32.exe` を自動起動します。
- 共有メモリには8スロットあり、複数のアプリケーションプロセスが
  同時に同一ブリッジへ接続できます。

## ファイル構成

```
SCCIBridgeEngine/
├── CMakeLists.txt
├── generate_sln.bat                Visual Studio用.sln生成バッチ(方式A用)
├── include/                        公開ヘッダ
│   ├── ScciFmEngine.h              利用側がインクルードするメインヘッダ
│   ├── ScciBridgeProtocol.h        IPCプロトコル定義(内部実装用)
│   ├── ScciBridgeTransport.h       IPC送受信ロジック(内部実装用)
│   ├── scci.h                      scci.dllアクセス用クラス定義(ブリッジ内部用)
│   └── SCCIDefines.h               scci.dllパラメータ定義(ブリッジ内部用)
├── src/                            実装本体
│   ├── ScciFmEngine.cpp            DLL本体の実装(64bit, IPCクライアント)
│   └── scci_bridge32.cpp           ブリッジ本体の実装(32bit, scci.dllを実際にロード)
├── bin/                            ビルド成果物の配置先(.dll/.exe)
└── lib/                            ビルド成果物の配置先(.lib)
```

## ビルド方法

`scci.dll`(32bit)を扱うブリッジと、DLL本体(64bit)は別アーキテクチャ
のため、ビルドには2つの方式があります。

### 方式A: Visual Studio IDEで完結させる(推奨)

`generate_sln.bat` をダブルクリックすると `build64\ScciFmEngine.sln`
が生成されます。これをVisual Studioで開いて「ソリューションのビルド」
(`ALL_BUILD`)を実行するだけで、64bit本体(`ScciFmEngine.dll`)に加えて
32bitブリッジ(`scci_bridge32.exe`)も自動的にサブビルドされ、
`bin\<Config>\` にまとめて配置されます。

32bitブリッジの自動サブビルドは、ソース変更がない限りスキップされます。
この自動サブビルドが不要な場合は `-DSCCIFM_AUTO_BUILD_BRIDGE32=OFF` を
指定してください。

### 方式B: コマンドラインで2段階に分けてビルドする

```bash
# ---- 64bit: ScciFmEngine.dll ----
cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main
cmake --build build64 --config Release

# ---- 32bit: scci_bridge32.exe ----
cmake -B build32 -G "Visual Studio 17 2022" -A Win32 -DSCCIFM_BUILD_TARGET=bridge
cmake --build build32 --config Release
```

成果物:
```
build64/bin/Release/ScciFmEngine.dll
build64/lib/Release/ScciFmEngine.lib
build32/bin/Release/scci_bridge32.exe
```

## 配置方法 (重要)

`ScciFmEngine.dll` を使うアプリケーション(`.exe`)は、実行時に
同じフォルダ内の `scci_bridge32.exe` を `CreateProcess` で起動します。
また `scci_bridge32.exe` は同じフォルダ内の `scci.dll` / `scci.ini`
を読み込みます(マニュアル「SCCIの使い方」の手順通り)。

```
dist/
├── (あなたのアプリケーション.exe)
├── ScciFmEngine.dll          (bin/Release/ からコピー)
├── scci_bridge32.exe         (bin/Release/ からコピー。方式Bは build32/bin/Release/ から)
├── scci.dll                  (scciconfig.exe で設定済みのもの)
└── scci.ini                  (同上)
```

方式Aでは `ScciFmEngine.dll` と `scci_bridge32.exe` が同じ
`build64\bin\Release\` に揃うため、そのまま配布フォルダにコピーできます。

## ご自身のアプリケーションから使う方法

```c
#include "ScciFmEngine.h"
#pragma comment(lib, "ScciFmEngine.lib")

FmEngineHandle eng = FmEngine_Create(48000);

uint32_t opnaId;
FmEngine_AddChip(eng, "OPNA", 0, &opnaId);  // チップ名を文字列で指定

FmEngine_Write(eng, opnaId, 0xB4, 0xC0, 0);  // ステレオ設定
FmEngine_Write(eng, opnaId, 0x28, 0xF0, 0);  // Key On (ch0)

Sleep(500);
FmEngine_Write(eng, opnaId, 0x28, 0x00, 0);  // Key Off

FmEngine_Destroy(eng);
```

対応チップ名の一覧は `FmEngine_Inquiry` / `FmEngine_GetSupportedChip`
で取得できます。

## 対応チップ / 非対応チップ

`FmEngine_AddChip` に渡すチップ名と、SCCI対応状況は以下の通りです。

| チップ名 | 実チップ | SCCI対応 | SCCI ChipType |
|---|---|:---:|---|
| `"OPN"`   | YM2203(OPN)   | ○ | `SC_TYPE_YM2203` |
| `"OPNA"`  | YM2608(OPNA)  | ○ | `SC_TYPE_YM2608` |
| `"OPNB"`  | YM2610(OPNB)  | ○ | `SC_TYPE_YM2610` |
| `"OPNBB"` | YM2610B(OPNBB)| ○ | `SC_TYPE_YM2610B` |
| `"OPN2"`  | YM2612(OPN2)  | ○ | `SC_TYPE_YM2612` |
| `"OPM"`   | YM2151(OPM)   | ○ | `SC_TYPE_YM2151` |
| `"SSG"`   | YM2149(SSG)   | ○ | `SC_TYPE_AY8910`(近似) |
| `"DCSG"`  | SN76489       | ○ | `SC_TYPE_SN76489` |
| OPL系/OPLL系/OPZ/VRC7/Y8950/OPL4 | | × | `FM_ERR_UNAVAILABLE` |
| `"SCC"` / `"SAA"` | — | × | `FM_ERR_UNAVAILABLE` |
| 上記以外の名前 | — | — | `FM_ERR_UNKNOWN_CHIP` |

## 機能制約 (no-op として実装している関数)

| 関数 | 本ライブラリでの扱い |
|---|---|
| `FmEngine_SetGain` / `GetGain` | no-op。実機にソフトウェアゲイン制御は無い |
| `FmEngine_SetMemory` / `GetMemorySize` | no-op。ADPCM/PCM ROMは実機側の構成に依存 |
| `FmEngine_Generate` | 常に`FM_ERR_UNAVAILABLE`。PCM生成という概念が無い |

## OPNA/OPNB/OPNBB の port 引数の扱い

`FmEngine_Write` の `port` 引数は`port == 1` のときレジスタアドレスに
`0x100` を加算してSCCIへ送信します(FM部がポートA/Bの2系統に分かれる
OPNA/OPNB/OPNBBのみ。OPN/OPN2/OPMは単一ポートのため`port`は無視)。

実際にお使いのSCCI実装・ハードウェアでこの規約と異なる場合は、
`src/ScciFmEngine.cpp` 内の `kPort1AddressOffset` を調整してください。

## 共有メモリプロトコルの設計上の注意点 (内部実装)

`ScciBridgeProtocol.h` で定義する構造体は、32bitプロセス(ブリッジ)
と64bitプロセス(DLL)の両方から同じメモリレイアウトで読み書きされる
必要があります。

1. ポインタ型を一切含めない(32bit/64bitでサイズが異なるため)。
2. `<cstdint>`の固定幅整数型のみを使用。
3. `#pragma pack`は使用しない(`InterlockedCompareExchange`が自然
   アライメントを要求するため)。
4. ヘッダ末尾の `static_assert` でレイアウトを検証しており、
   32bit/64bitどちらのビルドでもズレがあればコンパイルエラーで
   検出できます。

## ブリッジプロセスのライフサイクル

- 起動: 最初に `FmEngine_Create()` を呼んだプロセスが
  `CreateProcess` で自動起動します(`CREATE_NEW_PROCESS_GROUP` +
  `CREATE_NO_WINDOW`、コンソール非表示)。多重起動防止は名前付き
  ミューテックスで排他制御します。
- 複数接続: 8スロットまで同時接続可能。`scci.dll`へのアクセス
  自体はブリッジ内の単一スレッドが直列に処理します。
- 終了: 一度も接続されないまま5分経過すると自動終了します。
  必要であればタスクマネージャー等で手動終了するか、
  `src/scci_bridge32.cpp` の `kIdleShutdownMs` を調整してください。
