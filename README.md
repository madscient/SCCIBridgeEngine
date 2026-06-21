# SCCIBridgeEngine

**旧SCCI (`scci.dll`) を64bitアプリケーションから使用するための
ブリッジインターフェース。**

SCCI (`scci.dll`) 経由で実機FM音源ハードウェアを操作するための
Windows DLLライブラリ `ScciFmEngine.dll` を中核に、`scci.dll`(32bit
専用)を64bitプロセスから利用可能にする32bitブリッジ
(`scci_bridge32.exe`)を提供します。

YMEngine (https://github.com/madscient/YMEngine, commit
`29cc53785a40496cfb6d599d453bb22ffcc0db95`) の DLL公開API
`FmEngineApi.h` と**関数シグネチャ互換**のAPI (`ScciFmEngine.h`) を
提供し、ソフトウェアシンセシス(ymfm)の代わりにSPFM/RE:birth等の
実機ハードウェアへレジスタを送信して発音させます。

`scci.dll`(32bit専用)を64bitアプリケーションから利用できるよう、
内部的に32bitブリッジプロセスを自動起動し、共有メモリ経由のIPCで
中継します。利用側はこの仕組みを意識する必要はなく、`ScciFmEngine.h`
のAPIを呼ぶだけで実機ハードウェアを操作できます。

## メイン成果物

| 成果物 | 説明 |
|---|---|
| **`ScciFmEngine.dll`** | ライブラリ本体。任意のアプリケーションからリンクして使用 |
| **`ScciFmEngine.lib`** | 上記のインポートライブラリ |
| **`ScciFmEngine.h`** | 公開ヘッダ(`include/`) |
| **`scci_bridge32.exe`** | `scci.dll`(32bit)を実際にロードする常駐ブリッジ。`ScciFmEngine.dll`が自動起動する |
| `sample_app.exe` | 使用例(YMEngine本家の`main.cpp`を1行だけ変更したサンプル) |

`examples/main.cpp` はサンプルアプリケーションという位置づけです。
本プロジェクトを利用する際の主役は `ScciFmEngine.dll` /
`scci_bridge32.exe` であり、ご自身のアプリケーションから
`ScciFmEngine.h` をインクルードして `ScciFmEngine.lib` にリンクする
ことで、`main.cpp`を経由せず直接APIを呼び出せます。

## アーキテクチャ

```
任意のアプリケーション(64bit)            共有メモリ            scci_bridge32.exe(32bit)
  └─ ScciFmEngine.dll  ─────────────────────────────────────►  scci.dll をロード
     (IPCクライアント)  ◄─────────────────────────────────────  実機へレジスタ送信
        例: examples/main.cpp        (スロット毎のReq/Resp           │
                                       イベントで同期)                ▼
                                                              実機ハードウェア
                                                          (SPFM / RE:birth 等)
```

- `ScciFmEngine.dll` は `FmEngine_Create()` 呼び出し時、共有メモリの
  ReadyEventを確認し、ブリッジが未起動なら `CreateProcess` で
  `scci_bridge32.exe` を自動起動します。
- 共有メモリには8スロットあり、複数のアプリケーションプロセスが
  同時に同一ブリッジへ接続できます(2つ目以降は既存ブリッジに相乗り)。
- 通信は共有メモリ+イベントによる同期RPC方式です(named pipeより
  低レイテンシ)。

## ファイル構成

```
SCCIBridgeEngine/
├── .gitmodules                     nlohmann/json サブモジュール定義(サンプル用)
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
├── examples/                       使用例(メイン成果物ではない)
│   ├── main.cpp                    YMEngine本家main.cppを1行だけ変更したサンプル
│   └── patches/                    テスト用JSONパッチ(22ファイル、無改造)
├── bin/                            ビルド成果物の配置先(.dll/.exe)
├── lib/                            ビルド成果物の配置先(.lib)
└── extern/                         git submodule配置先(nlohmann/json、サンプル用)
```

`include/`のうち、他のアプリケーションが直接利用するのは
`ScciFmEngine.h`のみです。`ScciBridgeProtocol.h` / `ScciBridgeTransport.h`
/ `scci.h` / `SCCIDefines.h` はライブラリ内部の実装に使うヘッダで、
利用側アプリケーションがインクルードする必要はありません。

## セットアップ (examplesビルド用、ライブラリ本体には不要)

`sample_app` は `nlohmann/json` を使用するため、サンプルを
ビルドする場合のみ以下が必要です(`ScciFmEngine.dll`/`scci_bridge32.exe`
本体のビルドには不要です)。

```bash
git init                      # まだリポジトリ化していない場合
git submodule add https://github.com/nlohmann/json extern/nlohmann_json
git submodule update --init --recursive
```

## ビルド方法

`scci.dll`(32bit)を扱うブリッジと、DLL本体(64bit)は別アーキテクチャ
のため、ビルドには2つの方式があります。お好みで選んでください。

### 方式A: Visual Studio IDEで完結させる(推奨)

リポジトリ直下の `generate_sln.bat` をダブルクリックして実行すると、
`build64\ScciFmEngine.sln` が生成されます。これを Visual Studio で
開いて「ソリューションのビルド」(`ALL_BUILD`)を実行するだけで、
64bit本体(`ScciFmEngine.dll` / `sample_app.exe`)に加えて、32bit
ブリッジ(`scci_bridge32.exe`)も自動的にサブビルドされ、
`bin\<Config>\` にまとめて配置されます。

32bitブリッジの自動サブビルドは内部で`cmake`を再帰的に呼び出して
行われますが、`scci_bridge32.cpp`等のソースに変更が無い限りスキップ
されるため、毎回のビルドが大きく遅くなることはありません。

この自動サブビルドが不要な場合は、CMake構成時に
`-DSCCIFM_AUTO_BUILD_BRIDGE32=OFF` を指定すれば無効化できます。

### 方式B: コマンドラインで2段階に分けてビルドする

```bash
# ---- 64bit: ScciFmEngine.dll + sample_app.exe ----
cmake -B build64 -G "Visual Studio 17 2022" -A x64 -DSCCIFM_BUILD_TARGET=main
cmake --build build64 --config Release

# ---- 32bit: scci_bridge32.exe ----
cmake -B build32 -G "Visual Studio 17 2022" -A Win32 -DSCCIFM_BUILD_TARGET=bridge
cmake --build build32 --config Release
```

成果物:
```
build64/bin/Release/ScciFmEngine.dll
build64/bin/Release/sample_app.exe   (nlohmann/json取得時のみ)
build64/bin/Release/patches/                 (同上)
build64/lib/Release/ScciFmEngine.lib
build32/bin/Release/scci_bridge32.exe
```

方式Aと方式Bは内部的に同じcmakeコマンドを使っており、どちらが「正」
というわけではありません。選んだ方式の成果物だけを使えば良く、
両方を同時に行う必要はありません。

## 配置方法 (重要)

`ScciFmEngine.dll` を使うアプリケーション(`.exe`)は、実行時に
同じフォルダ内の `scci_bridge32.exe` を `CreateProcess` で起動します。
また `scci_bridge32.exe` は同じフォルダ内の `scci.dll` / `scci.ini`
を読み込みます(マニュアル「SCCIの使い方」の手順通り)。最終的に
以下を1つの配布フォルダへまとめて配置してください。

```
dist/
├── (あなたのアプリケーション.exe)
├── ScciFmEngine.dll          (bin/Release/ からコピー)
├── scci_bridge32.exe         (bin/Release/ からコピー。方式Bの場合は build32/bin/Release/ から)
├── scci.dll                  (scciconfig.exe で設定済みのもの)
├── scci.ini                  (同上)
└── (アプリケーションが必要とするその他のファイル)
```

方式Aを使った場合、`ScciFmEngine.dll` と `scci_bridge32.exe` は
どちらも `build64\bin\Release\` に揃っているため、このフォルダの
中身をそのまま配布フォルダにコピーするだけで構いません。

`sample_app.exe` をお試しになる場合は、上記に加えて
`patches/` フォルダ(`bin/Release/patches/`からコピー)も
同じフォルダに配置してください。

## ご自身のアプリケーションから使う方法

```c
#include "ScciFmEngine.h"
#pragma comment(lib, "ScciFmEngine.lib")

// エンジン作成 (sample_rateはSCCI実機経路では実質無視されるが、
// 互換性のため引数は残している。0や48000等、任意の値で構いません)
FmEngineHandle eng = FmEngine_Create(48000);

// チップ追加 (clock=0で標準クロックを使用)
uint32_t opnaId;
FmEngine_AddChip(eng, FM_CHIP_OPNA, 0, &opnaId);

// レジスタ書き込み (port=0: ポートA, port=1: ポートB)
FmEngine_Write(eng, opnaId, 0xB4, 0xC0, 0);  // ステレオ設定
FmEngine_Write(eng, opnaId, 0x28, 0xF0, 0);  // Key On (ch0)

Sleep(500);

FmEngine_Write(eng, opnaId, 0x28, 0x00, 0);  // Key Off

// 後片付け
FmEngine_Destroy(eng);
```

`Wasapi_*` 関数群もリンク可能ですが、SCCI実機経路では実体を持たない
ダミー実装です(本家main.cpp等の移植を容易にするための互換シム)。
新規にコードを書く場合は呼び出す必要はありません。

## 共有メモリプロトコルの設計上の注意点 (内部実装)

`ScciBridgeProtocol.h` で定義する構造体は、32bitプロセス(ブリッジ)
と64bitプロセス(DLL)の両方から同じメモリレイアウトで読み書きされる
必要があります。

1. ポインタ型を一切含めない(32bit=4byte、64bit=8byteでサイズが
   異なるため)。チップの参照は配列インデックス(`uint32_t`の
   `chipHandle`)で行います。
2. `<cstdint>`の固定幅整数型のみを使用し、`long`/`int`等の環境依存
   幅の型は使いません。
3. `#pragma pack`は使用しません。`inUse`フラグへの
   `InterlockedCompareExchange`が自然アライメント(4byte境界)を
   要求するため、詰めて配置すると未定義動作の危険があります。
4. ヘッダ末尾の `static_assert` でレイアウトを検証しており、
   32bit/64bitどちらのビルドでもズレがあればコンパイルエラーで
   検出できます。i686-w64-mingw32 / x86_64-w64-mingw32 の両クロス
   コンパイラで実際にビルドし、全assertが通ることを確認済みです。

## OPNA/OPNB/OPNBB の port 引数の扱い

`FmEngine_Write(engine, chip_id, reg, value, port)` の `port` 引数は
そのまま使用し、`port == 1` のときレジスタアドレスに `0x100` を
加算してSCCIへ送信します(FM部がポートA/Bの2系統に分かれる
OPNA/OPNB/OPNBBのみ。OPN/OPN2/OPMは単一ポートのため`port`は無視)。

これは一般的なSCCI実装/VGMプレイヤーで使われる規約に基づくものです。
実際にお使いのSCCI実装・ハードウェアでこの規約と異なる場合は、
`src/ScciFmEngine.cpp` 内の `kPort1AddressOffset` を調整してください。

## 対応チップ / 非対応チップ

| `FmChipType`/`FmChipTypeExt` | チップ | SCCI対応 | SCCI ChipType |
|---|---|:---:|---|
| `FM_CHIP_OPN`    | YM2203(OPN)   | ○ | `SC_TYPE_YM2203` |
| `FM_CHIP_OPNA`   | YM2608(OPNA)  | ○ | `SC_TYPE_YM2608` |
| `FM_CHIP_OPNB`   | YM2610(OPNB)  | ○ | `SC_TYPE_YM2610` |
| `FM_CHIP_OPNBB`  | YM2610B(OPNBB)| ○ | `SC_TYPE_YM2610B` |
| `FM_CHIP_OPN2`   | YM2612(OPN2)  | ○ | `SC_TYPE_YM2612` |
| `FM_CHIP_OPM`    | YM2151(OPM)   | ○ | `SC_TYPE_YM2151` |
| `FM_CHIP_EXT_SSG`  | YM2149(SSG)  | ○ | `SC_TYPE_AY8910`(近似) |
| `FM_CHIP_EXT_DCSG` | SN76489      | ○ | `SC_TYPE_SN76489` |
| OPL系/OPLL系/OPZ/VRC7/Y8950/OPL4 | — | × | 非対応(`FM_ERR_INVALID_ARG`) |
| SCC / SAA1099 | — | × | 非対応(`FM_ERR_INVALID_ARG`) |

## sample_app の JSON パッチフォーマット (examples/patches/)

`examples/patches/` 以下のJSONファイルはYMEngine本家のものをそのまま
使用しており、`examples/main.cpp`(無改造)が読み込みます。
本家で追加された以下の機能もそのまま動作しますが、SCCI実機経路では
一部が無効化される点に注意してください。

### 左右個別ゲイン (`gain_l` / `gain_r`)

```json
"OPNA": {
  "gain_l": 0.9,
  "gain_r": 1.0,
  "init": [...],
  "channels": [...]
}
```

`"gain"`(L/R共通、後方互換)に加え、`"gain_l"` / `"gain_r"` で左右
個別にゲインを指定できます。`main.cpp`はこれを解釈して
`FmEngine_SetGain(eng, chip_id, gain_l, gain_r)` を呼び出しますが、
**本ライブラリでは`FmEngine_SetGain`はno-opです**(下記「機能制約」
を参照)。実機にソフトウェアゲイン制御の概念が無いため、JSON側で
`gain_l`/`gain_r`を指定してもSCCI実機の音量・左右バランスには
反映されません。

### `$ref` によるJSONファイル参照

```json
"OPM": { "$ref": "opm.json" }
```

他のJSONファイル内の同名チップ定義を参照する機能です。参照先パスは
参照元ファイルからの相対パスで解決され、循環参照やネスト深度
(8段階まで)もチェックされます。これは`main.cpp`側のJSON読み込み処理
(`resolveChipRefs`)で完結する機能のため、SCCI実機経路でも**そのまま
有効**です。`examples/patches/all.json`は全チップの定義を直接持たず、
各チップ専用のJSONファイル(`opna.json`、`opm.json`等)を`$ref`で
参照する構成に変わっています。

## 機能制約 (no-op として実装している関数)

| 関数 | 本ライブラリでの扱い |
|---|---|
| `FmEngine_SetGain` / `GetGain` | no-op。実機にソフトウェアゲイン制御は無い(`gain_l`/`gain_r`個別指定時も同様) |
| `FmEngine_SetMemory` / `GetMemorySize` | no-op。ADPCM/PCM ROMは実機側の構成に依存 |
| `FmEngine_Generate` | 常に`FM_ERR_INVALID_ARG`。PCM生成という概念が無い |
| `Wasapi_*` 全関数 | ダミー実装。実機が直接発音するためWASAPI出力は不要 |

## ブリッジプロセスのライフサイクル

- 起動: 最初に `FmEngine_Create()` を呼んだプロセスが
  `CreateProcess` で自動起動します(`CREATE_NEW_PROCESS_GROUP` +
  `CREATE_NO_WINDOW`、コンソール非表示)。多重起動防止は名前付き
  ミューテックスで排他制御します。
- 複数接続: 8スロットまで同時接続可能。`scci.dll`へのアクセス
  自体はブリッジ内の単一スレッドが直列に処理します。
- 終了: 一度も接続されないまま5分経過すると自動終了します
  (孤立プロセス化を防ぐ保険)。全クライアント切断時の即時自動終了は
  未実装です。必要であればタスクマネージャー等で手動終了するか、
  `src/scci_bridge32.cpp` の `kIdleShutdownMs` を調整してください。
