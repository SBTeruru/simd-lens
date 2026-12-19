# simd-lens 技術仕様書

## 1. 概要
`simd-lens` は、C++コンパイラ（Clang / Intel `icx`・`icpx`）が出力する最適化レコード（`*.opt.yaml`、icx/icpx ではテキストの最適化レポート `*.optrpt` も）と、プロファイラのホットスポット解析結果（Intel VTune Profiler の CSV、または Linux `perf report` の出力）を統合し、VS Code のエディタ上に **「SIMD化の成否」と「実行コストの重み付け」を可視化する** 開発者向けツールである。表示はビルド（およびプロファイル）完了ごとに自動更新される。

### 解決する課題
* コンパイラの `-Rpass` ログは情報量が多すぎ、実行時間のほとんどを占めないコールドコードの警告がノイズになる。
* VTune や Intel Advisor は重い専用GUIを開く必要があり、コーディング〜ビルドの高速なイテレーションの中で手軽に確認しづらい。
* 本ツールは **「CPU時間を消費しているのにSIMD化に失敗しているループ」** をエディタ上で即座に特定できるようにする。

---

## 2. システムアーキテクチャ

解析処理の高速化（大規模プロジェクトでの数MB〜数十MBのYAMLパース）とエディタUIの応答性を両立するため、**C++23製の解析CLI (`simd-lens-cli`)** と **TypeScript製のVS Code拡張 (`simd-lens-ext`)** の2層構成をとる。

責務分離の原則: **CLI は「事実（生データ）」のみを出力し、「判定（severity）」と「集計（summary）」は拡張側が設定閾値に基づいて動的に行う。** これにより閾値変更時に再ビルド・CLI再実行が不要になる。

```text
[Build & Profile Artifacts]
  ├── build/**/*.opt.yaml   (Clang / icx・icpx -fsave-optimization-record=yaml)
  ├── build/**/*.optrpt     (icx・icpx -qopt-report=3。ループのベクトル化結果はこちらにのみ出る)
  ├── hotspots.csv          (vtune -report hotspots -group-by=source-line -format=csv)  ┐ VTune（片方または両方）
  ├── vtune-loops.csv       (vtune -report top-down -loop-mode=loop-and-function ...)  ┘ か perf のどちらか
  ├── perf.txt              (perf report --stdio --sort srcline ...)                      (オプション)
  └── perf-stacks.txt       (perf script -F ip,sym,srcline。コールスタック付き)
                                    │
                                    ▼
[1. simd-lens-cli (C++23)]
  ・YAML / CSV の高速パース
  ・WSL2 (/mnt/c/...) ⇔ Windows (C:\...) パス正規化 & ワークスペース相対パス変換
  ・!Analysis レコードの missed レコードへの紐付け、同一行イベントの集約
  ・ソース簡易字句走査によるループ行範囲の特定とプロファイル（CPU時間）の範囲合算
  ・ソースファイルの軽量ハッシュ算出
  ・統一JSON (`build/simd-lens.json`) の出力（生データのみ）
                                    │
                                    ▼
[2. simd-lens-ext (VS Code Extension / TypeScript)]
  ・`simd-lens.json` を FileSystemWatcher で監視
  ・severity 判定・サマリー集計（設定閾値に基づく動的計算）
  ・TextEditorDecorationType による行背景・ガターアイコン描画
  ・ソースハッシュ照合による古いデータの検出、編集中の行番号追従
  ・HoverProvider による詳細メッセージ・SIMD幅・プロファイル統計のツールチップ表示
  ・Problems パネル診断、ステータスバーでのプロジェクト全体の SIMD 化率表示
```

---

## 3. リポジトリ構成（モノレポ）

```text
simd-lens/
├── .github/workflows/ci.yml    # CI: CLI（Ubuntu / Windows, Clang）・同梱用 CLI・拡張のテストと .vsix 作成
├── CMakeLists.txt              # CLIビルド定義 (C++23, Ninja)
├── CMakePresets.json           # Clang / icx / icpx 向けプリセット
├── cmake/simd-lens-records.cmake # 利用側プロジェクトにレコード出力を足すモジュール（§5.6）
├── cli/                        # C++23 解析エンジン
│   ├── include/simd_lens/
│   │   ├── schema.hpp          # 出力JSONデータ構造・JSONシリアライザ
│   │   ├── yaml_parser.hpp     # .opt.yaml パーサー
│   │   ├── optrpt_parser.hpp   # icx/icpx .optrpt パーサー
│   │   ├── aggregator.hpp      # !Analysis 紐付け・同一行集約
│   │   ├── profile.hpp         # プロファイル行の共通データ構造
│   │   ├── vtune_parser.hpp    # VTune CSV パーサー
│   │   ├── perf_parser.hpp     # perf report パーサー
│   │   ├── loop_scanner.hpp    # ループ行範囲の簡易字句走査
│   │   ├── profile_join.hpp    # プロファイル行とリマークの結合
│   │   ├── hash.hpp            # FNV-1a ハッシュ
│   │   └── path_normalizer.hpp # WSL2/Windows パス正規化
│   ├── src/
│   │   ├── *.cpp
│   │   └── main.cpp
│   └── tests/                  # CLI 単体テスト (CTest)
├── extension/                  # VS Code 拡張機能
│   ├── package.json
│   ├── tsconfig.json
│   ├── media/                  # ガターアイコン (SVG)・拡張のアイコン
│   ├── bin/                    # 同梱する simd-lens-cli（CI が作る。git 管理外。§6.5）
│   ├── cmake/                  # 同梱する records モジュール（package 時にコピー。git 管理外。§6.6）
│   ├── scripts/                # アイコン生成・package 前のコピー
│   └── src/
│       ├── extension.ts        # エントリポイント・コマンド・ステータスバー
│       ├── model.ts            # JSON読込・Watcher管理・ハッシュ照合・行番号追従
│       ├── decorator.ts        # エディタ装飾・色分けロジック
│       ├── hover.ts            # ホバーツールチップ生成
│       ├── problems.ts         # Problems パネル連携
│       ├── status.ts           # ステータスバー (SIMD化率・ホットスポット解消率)
│       ├── messages.ts         # 理由の選択・メッセージ分類・プロファイル表示文字列 (vscode 非依存)
│       ├── anchor.ts           # ホバー・診断の位置 (ループキーワード) (vscode 非依存)
│       ├── settings.ts         # 設定値の読み出し
│       ├── runner.ts           # ビルド後の simd-lens-cli 自動実行（§6.5）
│       ├── cli.ts              # CLI の場所・引数の組み立て (vscode 非依存)
│       ├── setup.ts            # CMake プロジェクトへの組み込みコマンド（§6.6）
│       ├── cmakeSetup.ts       # cmake.configureSettings の編集 (vscode 非依存)
│       ├── schema.ts           # JSONスキーマ型・検証 (vscode 非依存)
│       ├── severity.ts         # severity 判定・サマリー集計 (vscode 非依存)
│       ├── paths.ts            # パス正規化 (vscode 非依存)
│       ├── tracking.ts         # ソースハッシュ・行番号シフト (vscode 非依存)
│       └── test/               # vscode 非依存モジュールの単体テスト (node --test)
├── samples/                    # テスト・動作確認用 C++ サンプル & サンプル出力
│   ├── vector_bench.cpp
│   └── hotspots.synthetic.csv  # UI 確認用の合成 VTune CSV (実測値ではない)
└── docs/
    └── SPECIFICATION.md
```

---

## 4. データ仕様

### 4.1 入力データ1: コンパイラ最適化レコード (`*.opt.yaml`)
* **生成オプション**: `-O3 -march=native -fsave-optimization-record=yaml`
  * `-c foo.cpp -o foo.cpp.o` の場合、レコードはオブジェクトと同じディレクトリに `foo.cpp.opt.yaml` として出力される。
  * **`-g` は不要**。Clang はレコードを出力するとき、自分で行テーブルを有効にする（ドライバーが `-debug-info-kind=line-tables-only` を付ける。Clang 23 で確認）。`-g` の有無で CLI の出力（行・判定・エントリ数）は変わらない。icx/icpx の `.optrpt` も `-g` の有無で同一だった（icpx 2026.2）。
  * ただし Windows では、この自動の行テーブルは **DWARF** で出力され（lld-link が `.debug_line` のセクション名を警告する）、PDB に入らない。icx は行テーブル自体を出さない。VTune でソース行に割り当てるには `-gline-tables-only`（Windows では CodeView で出る）とリンク時の `/DEBUG` が要る（§4.2.1）。Linux では自動の行テーブルが実行ファイルに残るため、perf はそのまま行を解決できる。
* **形式**: YAML マルチドキュメント。各ドキュメントは `--- !<Tag>` で始まり `...` で終わる。
  ```yaml
  --- !Passed
  Pass:            loop-vectorize
  Name:            Vectorized
  DebugLoc:        { File: src/solver.cpp, Line: 42, Column: 0 }
  Function:        '_Z5solvePfS_i'
  Args:
    - String:          'vectorized loop (vectorization width: '
    - VectorizationFactor: '8'
    - String:          ', interleaved count: '
    - InterleaveCount: '2'
    - String:          ')'
  ...
  ```
* **抽出対象 Pass**:
  * `loop-vectorize`（ループのベクトル化）
  * `slp-vectorizer`（ストレートラインコードのベクトル化）
  * それ以外の Pass（`gvn`, `asm-printer` 等）のドキュメントは読み飛ばす。
* **成否判定**: `Name`（`Vectorized`, `MissedDetails`, `CantIdentifyArrayBounds` 等の個別リマーク名）ではなく、**YAML タグ**で判定する。
  * `!Passed` → `vectorized`
  * `!Missed` → `missed`
  * `!Analysis` → 単独のイベントにはせず、§5.3 のルールで `missed` レコードの理由として紐付ける。
  * その他のタグ（`!AnalysisFPCommute` 等）は `!Analysis` と同様に扱う。
* **抽出フィールド**:
  * `Pass`: パス名
  * `Name`: リマーク名（参考情報）
  * `DebugLoc`: `{ File, Line, Column }`。`DebugLoc` を持たないドキュメントは捨てる。
    * Windows で `-gline-tables-only`（CodeView）を使うと `Column` は常に `0` になる。`-g` なし（自動の DWARF 行テーブル）や Linux では列番号が入る。拡張はホバー位置を行のテキストから決めるため（§6.3）、列番号は表示に影響しない。
    * `File` はコンパイル時のカレントディレクトリからの相対パスで記録されることがある（§5.1 参照）。
  * `Function`: マングル名（§5.3 の紐付け判定に使用）
  * `Args`: メッセージ構築用配列。各要素の値を順に連結して1行のメッセージを作る。
    * `VectorizationFactor` → `vector_width`、`InterleaveCount` → `interleave_count`
    * 要素内のネストした `DebugLoc` はメッセージ連結の対象外。
* **スカラー表記**: プレーン、シングルクォート（`''` でエスケープ）、ダブルクォート（`\n` 等のエスケープ）に対応する。

#### 4.1.1 Intel icx / icpx（oneAPI 2026.2 で検証済み。Windows の icx と Linux の icpx）
icx/icpx は `-O3` でループ最適化・ベクトル化に Intel 独自の実装を使うため、**`*.opt.yaml` に `loop-vectorize` のリマークが一切出ない**。YAML に出るのは SLP の `intel-slp-vectorizer` のみで、ループのベクトル化結果はテキストの最適化レポート `*.optrpt`（`-qopt-report=3`、Windows の icx では `/Qopt-report:3`）にだけ出力される。CLI は両方を読む。
* **`intel-slp-vectorizer`**（YAML）: `slp-vectorizer` として扱う（出力の `pass` も `slp-vectorizer` に正規化）。メッセージ形式は LLVM の SLP と同等（`Stores SLP vectorized with cost -12 ...`）。
* **`*.optrpt`**（テキスト）: 次の構造を読む。
  ```text
  Begin optimization report for: void __cdecl saxpy(float *__restrict, ...)

  LOOP BEGIN at C:\src\vector_bench.cpp (11, 0)
      remark #15300: LOOP WAS VECTORIZED
      remark #15305: vectorization support: vector length 16
  LOOP END

  LOOP BEGIN at C:\src\vector_bench.cpp (11, 0)
  <Remainder loop for vectorization>
  LOOP END
  ```
  * `Begin optimization report for:` の後ろが関数名（デマングル済み。§5.3 の同一関数判定に使う）。
  * `LOOP BEGIN at <file> (<line>, <column>)` 〜 `LOOP END` が1ループ。ネスト（インライン展開されたループを含む）に対応する。パスに括弧が含まれうる（`Program Files (x86)`）ため、位置は最後の ` (` から読む。
  * `<Remainder loop ...>` / `<Peeled loop ...>` の注記を持つループ（剰余・ピール部分）は読み飛ばす。本体ループの判定だけを使う。
  * 位置が `(0, 0)`（行情報なし）のループも読み飛ばす。
  * `LOOP WAS VECTORIZED`（#15300 等）→ `!Passed` 相当。`#15305 ... vector length N` → `vector_width`。メッセージは `vectorized loop (vector length: N)`（拡張側の成功メッセージ判定 `^vectorized ` に合わせる）。
  * `loop was not vectorized: <理由>`（大文字小文字は区別しない）→ `!Missed` 相当。ただし `#15541 outer loop is not an auto-vectorization candidate` は外側ループの判定であり、内側ループが個別に判定されるので捨てる。`#15615 ... fall-back loop for multiversioning`（`<Multiversioned v2>`）も、実行時チェックが失敗したときだけ走る代替版の判定なので捨てる（本体の `<Multiversioned v1>` の判定を使う。Clang も実行時チェック付きのベクトル化は単に vectorized と報告する）。`<Distributed chunk>` / `<Predicate Optimized>` 等の分割されたループはそれぞれを1インスタンスとして数える。
  * missed ループ内の他の `#15xxx` リマーク（依存関係など）と `Advice:` リマークは `!Analysis` 相当として同じ行に紐付ける。`--- begin ... summary ---` 〜 `--- end ... ---` のコスト・メモリ参照の要約と、`#25xxx` のループ変換（アンロール等）は捨てる。
  * リマーク中の `[ <file> (<line>, <col>) ]` は、ループと同じファイルなら `line 19`、別ファイルなら `h.hpp:5` に短縮する。
  * ベクトル化の判定がないループ（判定リマークを持たないもの）は出力しない。
  * `pass` は `loop-vectorize` として出力する（拡張の SLP/ループの区別は `pass` で行うため）。
* **出力先**: Windows の icx（MSVC 互換ドライバ）は `/Fo` を指定してもレコード・レポートを **カレントディレクトリに `<ソース名>.opt.yaml` / `<ソース名>.optrpt`** として書く。同名ソースの衝突と §5.6 の掃除（隣接オブジェクトの判定）のため、`/clang:-foptimization-record-file=<obj>.opt.yaml` と `/Qopt-report-file:<obj>.optrpt` で **オブジェクトの隣** に出力させる（sample の CMakeLists.txt 参照）。Linux の icpx はレコードをオブジェクトの隣に書くが、`-qopt-report-file` を指定しないとレポートをソース名で `<ソース名から拡張子を除いた名前>.optrpt`（`vector_bench.optrpt`）と書き、§5.6 の対応オブジェクトが見つからない。そのため `-qopt-report-file=<obj>.optrpt` を指定する。
* **CMake**: Windows では CMake が `icpx` に MSVC 形式のフラグを渡して構成に失敗するため、`icx` を使う（プリセット `icx`）。oneAPI の `setvars.bat` が使えない環境では、`vcvars64.bat` の後に `compiler\latest\bin` を `PATH`、`compiler\latest\lib` を `LIB` に追加すればよい。Linux では `icpx` を使う（プリセット `icpx`。`source /opt/intel/oneapi/setvars.sh` の後）。Linux の `icx` は C 用ドライバで C++ 標準ライブラリをリンクしないため、リンクが `__gxx_personality_v0` の未定義で失敗する。
* **検証結果（`samples/vector_bench.cpp`）**: Clang と同じ10エントリが得られ、`partial`（`accumulate<float>` 成功・`accumulate<Opaque>` 失敗）も一致する。違いは `find_first_above`（26行目、早期脱出ループ）で、Clang は missed、icx は vector length 32 で vectorized になる。Linux の icpx 2026.2.1（WSL の Arch Linux）でも、10エントリすべてが Windows の icx と同じだった。

### 4.2 入力データ2: プロファイル（オプション）
VTune CSV（§4.2.1）と perf report（§4.2.2）のどちらか一方を入力できる（両方の同時指定は入力エラー）。どちらも「ソースファイル × 行」ごとの重みの表に変換され（`profile.hpp`）、§5.4 の同じロジックで結合される。

#### 4.2.1 VTune ホットスポット CSV
* **生成コマンド**:
  ```bash
  vtune -collect hotspots -r <result_dir> -- <app>
  vtune -report hotspots -r <result_dir> -group-by=source-line -format=csv -csv-delimiter=comma -report-output hotspots.csv
  ```
  * Windows では実行ファイルに **CodeView の行テーブルを含む PDB** が必要（無いと全行が `[Unknown source file]` になる）。コンパイルに `-gline-tables-only`、リンクに `/DEBUG` を渡す。`cmake/simd-lens-records.cmake` はこれを自動で足す（§5.6）。`samples/` は `if(WIN32)` で同じオプションを指定している。
    * `-g` なしのビルドでは、Clang がレコードのために有効にする行テーブルが DWARF のため PDB に入らず、`/DEBUG` でリンクしても全行が `[Unknown source file]` になった（Clang 23）。
    * `/DEBUG` はリンカーの既定を `/OPT:NOREF,NOICF` に変えるため、リリースの既定に合わせて `/OPT:REF /OPT:ICF` も渡す。
    * 検証: `-g` を一切指定しない CMake プロジェクト（`vector_bench.cpp`、Release）をモジュール付きで Clang 23 と icx 2026.2 でビルドし、ユーザーモードサンプリングの CSV がいずれも行に割り当てられ、CLI で 7 行中 6 行が結合された。
  * 既定のユーザーモードサンプリング（`sampling-mode=sw`）は間隔 10ms 固定。`-knob sampling-interval` はハードウェアサンプリング（`sampling-mode=hw`、サンプリングドライバーと管理者権限が必要）専用で、`sw` で指定するとエラーになる。
  * パスは Windows 形式（`C:\...`）で渡す。Git Bash の相対パス（`build/app.exe`）は実行に失敗した。
* **抽出フィールド**（列はヘッダー名で特定し、順序には依存しない）:
  * `Source File`
  * `Source Line`（`[Unknown]` 等の数値でない行は結合対象外）
  * `CPU Time`（秒）。列が無ければ `CPU Time:Self` → `CPU Time:Total` → `CPU Time` で始まる最初の列の順に探す。
  * `CPI Rate`（**列が存在する場合のみ**パース。無ければ `null`）。ハードウェアサンプリングでのみ出る。Hotspots（`sampling-mode=hw`）では `Microarchitecture Usage:CPI Rate` という名前になるため、`CPI Rate` が無ければそちらを探す。完全一致で探すため、ハイブリッド CPU のコア種別ごとの列（`CPI Rate:Performance-core (P-core)` 等）は使わない。
* **区切り文字**はヘッダー行から自動判定する（カンマ → タブ → セミコロン）。RFC 4180 のクォート、先頭の UTF-8 BOM、CRLF に対応する。
* **`cpu_time_percent` は CSV の列に依存せず、CLI が「CSV 全行の `CPU Time` 合計」に対する割合として算出する。** ソース行に結び付かない行（`[Unknown]`、システムモジュール等）も分母に含める。
* **ファイルの対応付け**（perf の `<file>` も同じ規則）: VTune の `Source File` はファイル名のみのことがあるため、
  * 絶対パスなら §5.1 の正規化後に完全一致で対応付ける。
  * それ以外（`solver.cpp`、`src/solver.cpp`）は、出力対象ファイルの絶対パスの **末尾一致**（`/` 区切り単位）で対応付ける。複数のファイルに一致する場合は誤結合を避けるためその行を捨て、件数を警告する。
  * 出力対象（リマークを持つファイル）に一致しない行は無視する。
* 必須列が無い CSV は入力エラー（終了コード `1`）とする。
* **検証状況**: VTune 2025.8（Windows 11、ユーザーモードサンプリング）の実出力で確認済み。ヘッダーは `Source File,Source Line,CPU Time,CPU Time:Effective Time,CPU Time:Spin Time,CPU Time:Overhead Time`、`Source File` はファイル名のみ（例: `vector_bench.cpp`）、`CPU Time` は秒の数値、BOM なし・カンマ区切り・CRLF。`CPI Rate` 列はユーザーモードサンプリングでは出力されない。UI 確認用に、実測値ではない合成データ `samples/hotspots.synthetic.csv` も同梱する。
  * **ハードウェアサンプリングでの `CPI Rate`**（VTune 2025.8、Windows 11、Arrow Lake-S。`sampling-mode=hw` の計測は管理者権限が必要）:
    * **Hotspots（`-knob sampling-mode=hw`）**: 実出力で確認済み。ヘッダーは `Source File,Source Line,CPU Time,CPU Time:Effective Time,CPU Time:Spin Time,CPU Time:Overhead Time,Instructions Retired,Microarchitecture Usage(%),Microarchitecture Usage:Microarchitecture Usage(%),Microarchitecture Usage:CPI Rate`。CPI は **`Microarchitecture Usage:CPI Rate`**（値は `1.491848` のような小数。命令が0件の行は空欄）。BOM なし・LF 改行だった。`samples/vector_bench.cpp` では 12 行中 10 行が結合され、18 行目のループ（`scatter_add`）は CPU 時間 68.2%・CPI 1.49 になった。VTune の viewpoint 定義（`config/viewpoint/2_hotspots_cpu_usage.cfg`）でも、CPI は `Microarchitecture Usage` を展開した子として置かれている。
    * **Microarchitecture Exploration**: VTune 同梱の計測結果（`samples/en/C++/matrix_results/r001ue`、ハイブリッド CPU）から同じコマンドで出力して確認。列名は **`CPI Rate`** で、続けて `CPI Rate:Performance-core (P-core)`、`CPI Rate:Efficient-core (E-core)` が出る。ほかに `Clockticks`、`Instructions Retired` と、コア種別ごとのトップダウン指標が約 150 列並ぶ。CLI はこの CSV をそのまま読める。
* 重みは `CPU Time`（秒）。`cpu_time_sec` と `cpi_rate` が得られる。

#### 4.2.2 Linux `perf report`
* **生成コマンド**（CPU 時間ベースのサンプリング。WSL2 などハードウェアイベントが使えない環境でも動く `cpu-clock` を推奨）:
  ```bash
  perf record -e cpu-clock -F 999 -o perf.data ./app
  perf report -i perf.data --stdio --no-children --sort srcline -F overhead,sample,srcline --percent-limit 0 \
              --addr2line-style=addr2line > perf.txt
  ```
  * `srcline` の解決には実行ファイルの行テーブルが要る。レコードを出力した翻訳単位は Clang が自動で行テーブルを付けるため、`-g` は不要（§4.1。`readelf -S` で `.debug_line` があることを確認）。
  * `--addr2line-style=addr2line`: perf 7.3.9（Arch Linux）+ Clang 23 の組み合わせでは、既定の libdw 方式（および llvm 方式）で行番号を解決できず、`srcline` が `main+1056` のような「シンボル+オフセット」になった。binutils の `addr2line` 方式では正しく `vector_bench.cpp:12` が得られたため、これを推奨コマンドに含める。
  * 実測時の `srcline` はファイル名のみ（`vector_bench.cpp:12`）だった。§4.2.1 の末尾一致で対応付けられる。
* **形式**: `#` で始まる行はコメント。データ行は `<overhead>%  [<samples>]  <file>:<line>`。`<file>:<line>` の後ろの ` (discriminator N)` は無視する。`??:0`、`[unknown]` 等の行は結合対象外だが分母には含める。
* **重み**: `sample` 列があればサンプル数、無ければ overhead（%）。`cpu_time_percent` は全データ行の重みの合計に対する割合として CLI が算出する。
* perf からは秒数と CPI は得られないため、`cpu_time_sec` と `cpi_rate` は `null`、`samples` にサンプル数を入れる。
* データ行が1行も無い場合は入力エラー（終了コード `1`）とする。
* データ行はあるがソース行に解決できた行が1つも無い場合（全行がシンボル+オフセット等）は、`--addr2line-style=addr2line` とデバッグ情報を案内する警告を出して続行する。
* **検証状況**: WSL2（Arch Linux, perf 7.3.9, `cpu-clock`）で `samples/vector_bench.cpp` を計測し、上記コマンドの実出力で結合まで確認済み。

#### 4.2.3 VTune ループツリー CSV（呼び出し先を含むループ時間、M4）
§4.2.1 の行単位 CSV は self time のため、ループから呼ばれたインライン展開されない関数の時間がループに入らない（§5.4 の 6）。VTune の top-down レポートはループをスタックのフレームとして表示でき、各ループの **Total（呼び出し先を含む時間）** が得られる。`--vtune-loops` で入力する（`--vtune-csv` と併用可、単独でも可。`--perf-report` とは併用不可）。
* **生成コマンド**（同じ結果ディレクトリから。収集は §4.2.1 の `hotspots` のままでよい。既定でコールスタックを収集している）:
  ```bash
  vtune -report top-down -r <result_dir> -loop-mode=loop-and-function -show-as=values -format=csv -csv-delimiter=comma -report-output vtune-loops.csv
  ```
  * `-show-as=values` を必ず付ける。省略すると値が秒ではなく割合（`Total` 行が `100`）になる。
  * `hotspots` レポートの `-group-by=source-line` には `CPU Time:Total` 列が無く、`callstacks` レポートは関数単位で呼び出し元の行が無い。ループ単位の Total を得られるのは top-down の `-loop-mode` だけだった（VTune 2025.8 で確認）。
* **形式**: ヘッダーに `Function Stack`、`CPU Time:Total`、`Source File`（列の順序は問わない）。`Function Stack` は先頭の空白の数がツリーの深さを表す（`Total` 行が深さ 0）。クォートされた関数名（`"std::vector<...>::vector"`）は空白の後に `"` が来るが、通常の CSV と同様に読める。
  ```text
  Function Stack,CPU Time:Total,CPU Time:Self,Source File
  Total,0.369461,0.0,[Unknown]
   RtlUserThreadStart,0.369461,0.0,[Unknown]
  （中略）
       main,0.369461,0.0,vector_bench.cpp
        [Loop at line 76 in main],0.369442,0.0,vector_bench.cpp
         accumulate,0.047094,0.0,vector_bench.cpp
          [Loop at line 52 in accumulate],0.047094,0.0,vector_bench.cpp
           operator+=,0.047094,0.047094,vector_bench.cpp
  ```
* **抽出**: `[Loop at line N in <関数>]` のフレームだけを使い、`Source File` と `N` とツリー上の親子関係を記録する。行番号の無いループ（`[Loop@0x... in f]`）と `Source File` が `[Unknown]` 等のものは捨てる。`Total` 行の値を分母とする（無ければ深さ 0 の行の合計）。ファイルの対応付けは §4.2.1 と同じ。
* 必須列が無い、または CPU 時間が 0 の CSV は入力エラー（終了コード `1`）。ループのフレームが1つも無い場合は `-loop-mode` の指定漏れを案内する警告を出して続行する。
* **結合**は §5.4.1。
* **検証状況**: VTune 2025.8（Windows 11、ユーザーモードサンプリング）で `samples/vector_bench.cpp` を計測した結果から生成し確認済み。

#### 4.2.4 perf のコールスタック（`perf script`、M4）
perf では、コールスタック付きで記録したサンプルを `perf script` で書き出して `--perf-script` で入力する。1つのファイルから、行単位の self time（§4.2.2 の `perf report` と同じ。各サンプルの最も内側のフレーム）と、呼び出し先を含むループの時間（§5.4.2）の両方を得る。`--perf-report` や VTune のオプションとは併用不可。
* **生成コマンド**:
  ```bash
  perf record -e cpu-clock -F 999 --call-graph dwarf -o perf.data ./app
  printf '[addr2line]\n\tstyle = addr2line\n' > perf-addr2line.cfg
  PERF_CONFIG=perf-addr2line.cfg perf script -i perf.data -F ip,sym,srcline > perf-stacks.txt
  ```
  * `--call-graph dwarf` を推奨する。`-g`（フレームポインタ）は、関数の先頭命令でサンプルされると呼び出し元のフレームが失われる（実測: `operator+=` の 21 サンプル中 7 件で `accumulate` が欠けた。dwarf では 23 件中 0 件）。また `-fno-omit-frame-pointer` でのビルドが必要になる。
  * `perf script` には `perf report` の `--addr2line-style` オプションが無い。既定（libdw）では行番号が解決できない環境（§4.2.2）があるため、`PERF_CONFIG` で `addr2line.style = addr2line` を設定したファイルを指定する（ユーザーの `~/.perfconfig` を書き換えずに済む）。
  * コールスタック付きの記録には `kernel.perf_event_paranoid` が `1` 以下である必要がある（WSL2 の既定 `2` では `--call-graph` が「Failure to open any events」で失敗した。`sudo sysctl kernel.perf_event_paranoid=1`）。
* **形式**（perf 7.3.9 の実出力）: サンプルは空行区切り。`\t<ip> <シンボル>` の行が1フレームで、内側から外側の順。その次の行が `<ファイル>:<行>`（インライン展開されたフレームは ` (inlined)` 付き）ならそのフレームのソース位置。`libc.so.6[27d4d]` や `??:0` は位置なしとして扱う。インライン展開されたフレームは同じ `ip` で複数行に分かれて出る。
  ```text
  	    613b804314c0 operator+=(Opaque&, Opaque const&)
    vector_bench.cpp:45
  	    613b80431e8f main
    vector_bench.cpp:53
  	    613b80431e8f main
    vector_bench.cpp:82
  	    7d948aa27d4d [unknown]
    libc.so.6[27d4d]
  ```
  * `-F` に `comm` 等を加えた場合のサンプルの見出し行（行頭がタブでも空白2つでもない行）は無視する。
* **重み**: サンプル数。分母は全サンプル数（位置の無いサンプルも含む）。`cpu_time_sec` と `cpi_rate` は `null`。
* サンプルが1つも無い場合は入力エラー。どのフレームにも位置が無い場合は `PERF_CONFIG` とデバッグ情報を、スタックの深さが1しか無い場合は `--call-graph dwarf` を案内する警告を出して続行する。
* ファイル全体をメモリに読み込む。サンプルは「位置の集合」が同じものをまとめて保持する。
* **検証状況**: WSL2（Arch Linux, perf 7.3.9, `cpu-clock`, `--call-graph dwarf`）で `samples/vector_bench.cpp` を計測し、結合まで確認済み（§5.4.2）。

### 4.3 中間出力フォーマット (`simd-lens.json`)
CLIが生成し、VS Code拡張が読み込む正規化済みJSONスキーマ。**判定結果（`severity`）と集計（`summary`）は含めない。**

```json
{
  "version": 2,
  "generator": "simd-lens-cli 0.2.0",
  "generated_at": "2026-12-15T16:45:00Z",
  "workspace_root": "/home/user/projects/target-repo",
  "profile_source": "vtune",
  "files": {
    "src/solver.cpp": {
      "hash": "fnv1a32:9f3c2b1a",
      "remarks": [
        {
          "line": 42,
          "column": 0,
          "end_line": 50,
          "status": "vectorized",
          "pass": "loop-vectorize",
          "vector_width": 8,
          "interleave_count": 2,
          "instances": { "vectorized": 1, "missed": 0 },
          "messages": [
            "vectorized loop (vectorization width: 8, interleaved count: 2)"
          ],
          "profile": {
            "cpu_time_sec": 1.42,
            "cpu_time_percent": 38.5,
            "samples": null,
            "cpi_rate": 0.41,
            "includes_callees": true
          }
        },
        {
          "line": 87,
          "column": 0,
          "end_line": 95,
          "status": "missed",
          "pass": "loop-vectorize",
          "vector_width": null,
          "interleave_count": null,
          "instances": { "vectorized": 0, "missed": 1 },
          "messages": [
            "loop not vectorized",
            "loop not vectorized: cannot identify array bounds"
          ],
          "profile": null
        }
      ]
    }
  }
}
```

| フィールド | 型 | 説明 |
| :--- | :--- | :--- |
| `version` | `int` | スキーマバージョン。現行 `2`。拡張は一致するバージョンのみ読み込み、古い場合は CLI の更新を促す。 |
| `profile_source` | `"vtune" \| "perf" \| null` | 入力したプロファイルの種類。`null` = プロファイル無し。拡張の `hideColdWarnings` 判定と表示に使う。 |
| `files` のキー | `string` | ワークスペース相対パス（`/` 区切り）。`--include-external` 時のワークスペース外ファイルは正規化済み絶対パス。 |
| `hash` | `string` | ソースファイルの `fnv1a32:<8桁hex>`（§5.5）。読めない場合 `null`。 |
| `line` / `column` | `int` | 1 始まり。`column` は `0` = 不明。 |
| `end_line` | `int \| null` | ループの終了行（§5.4）。`slp-vectorizer`、または特定不能の場合 `null`。プロファイルの有無にかかわらず算出する。 |
| `status` | `"vectorized" \| "missed" \| "partial"` | §5.3 の集約結果。 |
| `vector_width` / `interleave_count` | `int \| null` | `vectorized` インスタンスの最大値。`slp-vectorizer` および `missed` のみの場合は `null`。 |
| `instances` | `object` | 集約された `!Passed` / `!Missed` レコード数。 |
| `messages` | `string[]` | 重複排除済みメッセージ（出現順）。`!Analysis` 由来の理由を含む。 |
| `profile` | `object \| null` | プロファイルデータ。対応データが無い、またはプロファイル未入力の場合 `null`。`cpu_time_percent: number` は必須。`cpu_time_sec` / `cpi_rate`（VTune のみ）と `samples`（perf のみ）は `number \| null`。`includes_callees: bool` は、時間がループから呼ばれた関数の時間を含む（§5.4.1 の VTune ループツリー、§5.4.2 の perf コールスタック由来）なら `true`、行単位の self time（§5.4）なら `false`。 |

* **version 1 からの変更**（M3）: perf 対応に伴い `vtune` → `profile`、`vtune_available` → `profile_source` に改名し、`cpu_time_sec` を nullable に、`samples` を追加した。
* **M4 での追加**: `profile.includes_callees`。フィールドの追加のみで既存フィールドの意味は変わらないため、version は `2` のまま（拡張は欠けていれば `false` とみなす）。

* JSON は一時ファイルへ書き込んだ後にリネームして置き換える（拡張が書きかけのファイルを読まないようにするため）。

---

## 5. コアロジック仕様

### 5.1 パス正規化 (`path_normalizer`)
WSL2 環境でコンパイル・プロファイル計測を行い、Windows 側の VS Code (Remote - WSL) で閲覧するケースに対応するため、**文字列ベースの変換を優先**し、以下の順で正規化する。
1. バックスラッシュ `\` を `/` に統一。
2. CLI 実行ホストの形式へ変換する。Windows ホストでは `/mnt/<drive>/...` → `<DRIVE>:/...`、POSIX ホストでは `<drive>:/...` → `/mnt/<drive>/...`。ドライブレターは Windows 形式で大文字に統一する。
3. 相対パス（`DebugLoc.File` がコンパイル時カレントディレクトリ基準の場合）は、`--build-dir` → `--workspace` → `.opt.yaml` のあるディレクトリ → `--build-dir` の祖先ディレクトリ（近い順。ルートは除く）の順に基準ディレクトリを試し、最初に実在したものを採用する。いずれも実在しなければ `--build-dir` 基準とする。
   * Clang 23（Linux・Windows とも）は、コンパイル時カレントディレクトリとソースの **共通の祖先ディレクトリ** を DWARF のディレクトリとし、`DebugLoc.File` にはそこからの相対パスだけを書く（共通の祖先がルートなら絶対パス）。ビルドディレクトリがソースの中（`<repo>/build`）なら `samples/x.cpp` で `--workspace` 基準で解決できるが、兄弟（`<dir>/src` と `<dir>/build`）だと `src/samples/x.cpp` となり、`<dir>` が基準になる。CMake のコンパイル時カレントディレクトリはビルドディレクトリかその下なので、共通の祖先はビルドディレクトリの祖先のどれかである。以前はこの基準を試さず、兄弟の配置ではすべてのリマークがワークスペース外として捨てられていた。
   * リマークのメッセージ本文に Clang が埋め込むパス（`Memory location is the same as accessed at src/samples/x.cpp:19:9`）は、同じ基準の相対パスのまま表示する。
4. 字句的に `.` / `..` / 重複 `/` を解決する（ファイルシステムにアクセスしない）。
5. **実在するパスに限り** `std::filesystem::weakly_canonical` を適用してシンボリックリンクを解決する。
6. `workspace_root` 配下のファイルであればワークスペースルートからの相対パス（例: `src/solver.cpp`）をキーとして格納する。Windows ホストでは配下判定を大文字小文字を区別せずに行う。
7. **ワークスペース外のファイル（システムヘッダ等）はデフォルトで出力から除外**する。`--include-external` 指定時のみ、正規化済み絶対パスをキーとして出力する。

### 5.2 重要度（`severity`）判定ルール（拡張側で計算）
VS Code拡張側の描画色およびフィルタリングを決定するロジック。閾値 `T` は `simdLens.hotspotThresholdPercent`（デフォルト `5.0`）。

| ステータス (`status`) | CPU時間割合 (`profile.cpu_time_percent`) | 判定 (`severity`) | エディタ表示スタイル |
| :--- | :--- | :--- | :--- |
| `missed` | `>= T`（ホットスポット） | **`critical`** | 赤系ハイライト + `!` の丸アイコン（最優先修正対象） |
| `partial` | `>= T`（ホットスポット） | **`critical`** | 赤系ハイライト + 赤の半円アイコン |
| `missed` | `< T` またはプロファイルなし | **`warning`** | 黄/橙系ハイライト + 三角アイコン（静的なSIMD化失敗） |
| `partial` | `< T` またはプロファイルなし | **`warning`** | **青系ハイライト** + 青の半円アイコン（一部のインスタンスのみ成功） |
| `vectorized` | 任意 | **`good`** | 緑系ハイライト + チェックアイコン（SIMD化成功） |

* **サマリー集計**（ベクトル化数・失敗数・critical 数など）も拡張側で同じ閾値を使って計算する。
* **`partial` の表示**: `severity` は `missed` と同じ（Problems パネル・ステータスバー・`hideColdWarnings` の扱いも同じ）だが、エディタの表示（マーカー）は区別する。ホットでない `partial` は青、ホットな `partial` は赤の背景のまま半円アイコンで示す。「テンプレートの一部のインスタンスだけ失敗」は全滅（`missed`）とは対処が異なるため（M3 後の改善）。テーマ色 `simdLens.partialBackground` / `simdLens.stalePartialBackground` を追加。
* 同一行に複数のエントリがある場合、マーカーは「ホットな missed > ホットな partial > missed > partial > vectorized」の最も重いものを採り、ホバーには全エントリを列挙する。
* `slp-vectorizer` の `missed` は Clang がほぼ全ての非ベクトル化コード行に出力しノイズが大きいため、**デフォルトでは表示しない**（`simdLens.showSlpMissed` で表示可能）。

### 5.3 `!Analysis` の紐付けと同一行のイベント集約
1. **`!Analysis` の紐付け**: 各 `!Analysis` レコードは、同一 pass の `!Missed` レコードのうち以下の優先順で最初に見つかったものの `messages` に結合する。
   1. 同一ファイル・同一行
   2. 同一ファイル・同一関数（`Function`）内で、行番号が Analysis 以下の最も近い行（ループ本体内の命令を指す Analysis を、ループ先頭行の Missed に紐付けるため）
   3. 同一ファイル・同一関数内で最も行番号が近いもの
   * 紐付け先が見つからない `!Analysis` は捨てる。
   * **ループ先頭行の `!Analysis`**（`loop-vectorize` で、§5.4 の行の付け替え後に行がソース上のループ先頭にあるもの）は、そのループだけを説明する。上の 2・3 は使わず、同一ファイル・同一行・同一関数の `!Missed` に紐付ける。そこに `!Passed` しかなければ捨てる。どちらも無ければ、その `!Analysis` 自体をそのループの `!Missed` インスタンスとして数える（同じループ・同じ関数の2つ目以降の `!Analysis` はそれに紐付ける）。
     * 経緯: Clang 22 は早期脱出ループ（`samples/vector_bench.cpp` 26行目）を `PotentiallyFaultingLoadsNotSupported` の `!Analysis` だけで報告し、`!Missed` を出さない。2 のルールでは、`main` にインライン展開された分が同じ関数の上にある別のループ（18行目の `scatter_add`）の理由として紐付き、26行目のエントリは消えていた（Windows の CI で確認）。
     * ソースを読めない場合や、行がループ内に無い場合は、従来どおり 1〜3 で紐付ける。
2. **同一行の集約**: 集約キーは **(ファイル, 行, pass)** とする（同じ行で `loop-vectorize` の成功と `slp-vectorizer` の失敗が同時に出るのは普通であり、これを `partial` と誤判定しないため）。テンプレート展開・ループのバージョニング・複数翻訳単位からのヘッダ取り込み等で同一キーに複数レコードが紐づく場合：
   * 全て `!Passed` → `vectorized`、全て `!Missed` → `missed`、混在 → **`partial`**（テンプレートインスタンスの一部だけが失敗していることを示す）。
   * `messages` は全インスタンスの理由を出現順に重複排除してリスト化する。
   * `vector_width` / `interleave_count` は `vectorized` インスタンスの最大値。`column` は最小値（`0` を除く）。
   * `instances` に `!Passed` / `!Missed` の件数を記録する。

### 5.4 ループ行範囲の特定とプロファイル結合
`loop-vectorize` の `DebugLoc` はループ先頭（`for` / `while` / `do` の行）を指すのに対し、プロファイラの CPU 時間はループ本体の各行に計上されるため、行の完全一致では結合できない。CLI は以下を行う。
1. 対象ソースを簡易字句走査し、コメント（`//`, `/* */`）・文字列/文字リテラル（raw string を含む）・プリプロセッサ行をスキップする。
2. **`DebugLoc` の行にある**最初のループキーワード（`for` / `while` / `do`）を起点に（別の行のループと取り違えないよう、後続行は探さない。`do-while` を閉じる `while` はループ先頭とみなさない。判定は「`do` で始まる文の直後の `while`」で行い、`if (c) { ... }` の直後に書かれた `while` ループを誤って除外しない）、
   * `for` / `while`: 条件部の `( ... )` の対応を取り、続く本体が `{` なら対応する `}` の行、単文ならその文を終える `;` の行を `end_line` とする（ネストしたループ・`if` 等の単文も再帰的に辿る）。
   * `do`: 本体の終端後に続く `while ( ... ) ;` の行を `end_line` とする。
   * **行の付け替え**: LLVM は `while (true) {` のような一部のループを、ループ本体の最初の文の行で報告する（TeruruLibrary で 533 ループ中 10 件）。`DebugLoc` の行にループキーワードが無い `loop-vectorize` のリマーク（`!Analysis` を含む）は、その行を含む **最も内側のループ** の先頭行に付け替えてから集約する（`column` は `0`）。上方向に走査して最初に見つかった、範囲がその行を含むループが最も内側のループである。末尾再帰がループになった場合など、字句上のループが無いものは付け替えず `end_line: null` のまま。
3. ループ範囲 `[line, end_line]` 内のプロファイルの重み（VTune は CPU 秒、perf はサンプル数）を合算し、`cpu_time_percent` を算出する。範囲を特定できない場合は `line` 単独で結合する。範囲内にプロファイルの行が1つも無ければ `profile` は `null`。
   * `cpu_time_sec`（VTune）と `samples`（perf）は範囲内の合計。
   * `cpi_rate` は範囲内の各行の CPI を重みで加重平均した値とする（サイクル数・命令数が CSV に無いため）。
   * ネストしたループでは、外側ループの範囲に内側ループの時間も含まれる（「そのループ内で費やされた時間」を表すため）。
   * 出力値は `cpu_time_sec` を小数4桁、`cpu_time_percent` を2桁、`cpi_rate` を3桁に丸める。
4. `slp-vectorizer` のエントリは行の完全一致で結合する。
5. 簡易走査のため、マクロで生成されるループや `#if` で分岐したブロックの対応は保証しない（その場合 `end_line` は `null` または不正確になりうる）。
6. **制限（self time のみ）**: プロファイラの行単位集計はその行自身の時間（self time）であり、ループ本体から呼ばれた **インライン展開されない関数** の時間は、呼び出し先の行に計上されループ範囲には入らない。実測例: `samples/vector_bench.cpp` の `accumulate<Opaque>` は時間の大半を `[[gnu::noinline]] operator+=`（46 行目）で使うため、`accumulate` のループ（52–54 行目）には CPU 時間が付かなかった。VTune では §4.2.3 のループツリー CSV を併せて入力すると、`loop-vectorize` のエントリは呼び出し先を含めた時間（§5.4.1）になる。perf では §4.2.4 のコールスタックを入力する（§5.4.2）。

#### 5.4.1 ループツリーによる結合（`--vtune-loops`）
§4.2.3 のループフレームを `loop-vectorize` のエントリに対応付け、そのエントリの `profile` を **ループの Total** で置き換える（`includes_callees: true`）。`slp-vectorizer` のエントリは行単位の結合（§5.4）のまま。
1. **対応付け**: フレームのファイル（§4.2.1 と同じ規則）で、範囲 `[line, end_line]`（`end_line` が `null` なら `line` のみ）がフレームの行 `N` を含む `loop-vectorize` エントリのうち **最も内側**（先頭行が最も大きいもの、同じなら範囲が短いもの）に対応付ける。VTune のループ行は字句上のループ先頭とずれることがあるため（実測: `main` の 77 行目のループが 76 行目と報告された）、行の完全一致ではなく範囲で判定する。どのエントリにも入らないフレームは捨てる（件数を CLI の要約に出す）。
2. **合算**: 同じエントリに対応付いたフレームの Total を合計する（同じループが複数の呼び出し元から呼ばれると、ツリーの別々の位置に現れる）。ただし、同じエントリに対応付いたフレームの **子孫** のフレーム（再帰、または VTune が同じループを入れ子で報告した場合）は、親の Total に含まれているので加えない。
3. **出力**: `cpu_time_sec` = 合計（小数4桁）、`cpu_time_percent` = 合計 / `Total` 行 × 100（2桁）、`samples` = `null`。`cpi_rate` は行単位の結合で得た値があれば残す（ループ本体の行の CPI）。対応するフレームの無いエントリは、行単位の結合の結果（`includes_callees: false`）のまま。
4. ネストしたループでは、外側ループの Total に内側ループの時間が含まれる（§5.4 の 3 と同じ意味）。
5. **実測**（`samples/vector_bench.cpp`、VTune 2025.8）: `accumulate`（52–54 行目、`partial`）は行単位では `profile: null` だったが、ループツリーでは `operator+=` の時間を含めて 12.75% になり、閾値 5% を超えて `critical` の partial（赤の半円）として表示されるようになった。他のループの値は self time と同じ（呼び出しを含まないため）。

#### 5.4.2 コールスタックによる結合（`--perf-script`）
1. まず各サンプルの最も内側のフレームを行単位の表とみなし、§5.4 で全エントリを結合する（`--perf-report` と同じ結果）。
2. 次に各 `loop-vectorize` エントリについて、**スタックのいずれかのフレームが `[line, end_line]` に入るサンプル** を数え、その数で `profile` を置き換える（`includes_callees: true`、`samples` = その数、`cpu_time_percent` = その数 / 全サンプル数 × 100）。1つのサンプルは、範囲に入るフレームが複数あっても（再帰、インライン展開）エントリごとに1回だけ数える。
3. 呼び出し元のフレームの行は呼び出しを行った行なので、ループ本体から呼ばれた関数の時間はループに入る。ネストしたループでは外側ループに内側の時間が含まれる。ループ範囲内で定義されたラムダ等が別の場所から呼ばれた場合も、そのフレームの行が範囲に入るため数えられる（字句上の範囲で判定するための制限）。
4. 範囲に入るサンプルが無いエントリは、1 の結果のまま。
5. **実測**（`samples/vector_bench.cpp`、Linux、Clang、388 サンプル）: `accumulate`（52–54 行目、`partial`）は self time では 53 行目の 10.05% だけだったが、コールスタックでは `operator+=`（45–47 行目）の時間を含めて 18.04% になった。他のループは関数を呼ばないため、self time とほぼ同じ値になる。
   * Linux の Clang は、結果を使わない `accumulate<Opaque>` の呼び出しを丸ごと削除していた（`operator+=` が引数のメモリにしか書かないと推論されるため）。サンプルは `oy` をチェックサムとして出力し、削除されないようにした。

### 5.5 ソースハッシュと行ずれ対策
* CLI は各ソースファイルのバイト列（先頭の UTF-8 BOM を除く）の **FNV-1a 32bit** ハッシュを `hash` に格納する（`fnv1a32:<小文字8桁hex>`）。
* 拡張はファイルを表示する際と保存時に、ディスク上の内容から同じハッシュを計算し、**不一致ならデータが古いと判断してマーカーを薄く表示（ガターアイコン・ルーラー表示なし）し、ホバーとステータスバーで警告する。** 保存のたびにポップアップ通知が出るのを避けるため、通知ダイアログは使わない。
* エディタで編集中は `onDidChangeTextDocument` で変更範囲の前後の行数差分を各エントリの行番号に反映し、デコレーション位置を追従させる。追従は再読み込み（JSON 更新）時にリセットされる。

### 5.6 古い `.opt.yaml` / `.optrpt` の掃除 (`--clean-yaml`)
ソースの削除・リネームや、ビルドオプションの変更でレコード出力をやめた翻訳単位の `.opt.yaml` はビルドディレクトリに残り続け、古い結果を表示してしまう。`--clean-yaml` 指定時、CLI は各 `.opt.yaml` / `.optrpt`（§4.1.1）を、同じディレクトリにある対応オブジェクトと比べて判定する。
* **対応オブジェクト**: `foo.cpp.opt.yaml` / `foo.cpp.optrpt` に対する `foo.cpp.o` / `foo.cpp.obj`、またはレコード名からサフィックスを除いた名前そのもの（`foo.cpp.obj.optrpt` → `foo.cpp.obj`。`cmake/simd-lens-records.cmake` の命名）。
* **古い（stale）**: 対応オブジェクトの更新時刻がレコードより **1秒を超えて** 新しい（＝レコードを出力せずに再コンパイルされた）。読み取り対象から除外し、処理完了後に削除する。通常のコンパイルではレコードはオブジェクトと同時かわずかに後に確定するため、許容幅を設けて誤判定を防ぐ。
* **不明**: 対応オブジェクトが無い。**削除せずに読み込み**、件数を警告する。
  * 以前は「オブジェクトが無い＝古い」として削除していたが、Windows の icx（MSVC 互換ドライバ）はレコードをカレントディレクトリに `<ソース名>.optrpt` として書くため、`CMAKE_CXX_FLAGS` に足しただけの実プロジェクト（TeruruLibrary）ではすべてのレコードが毎回削除されてしまった。オブジェクトとの対応が取れないレコードは、古いかどうか判断できない。
* **`cmake/simd-lens-records.cmake`**: 利用側プロジェクトを編集せずに `-DCMAKE_PROJECT_INCLUDE=<simd-lens>/cmake/simd-lens-records.cmake` で読み込めるモジュール。コンパイル規則（`CMAKE_<LANG>_COMPILE_OBJECT`）に追記して、レコードをオブジェクトの隣に出力させる。
  * Clang（GNU 形式）: `-fsave-optimization-record=yaml`（Clang はもともとオブジェクト名に合わせて出力する）。
  * icx / clang-cl（MSVC 形式）: `/clang:-foptimization-record-file=<OBJECT>.opt.yaml`。icx は加えて `/Qopt-report:3 /Qopt-report-file:<OBJECT>.optrpt`。
  * icpx（GNU 形式）: 同様の `-foptimization-record-file` / `-qopt-report=3 -qopt-report-file`。
  * `CMAKE_PROJECT_INCLUDE` は FetchContent 等の入れ子の `project()` でも読まれるため、規則に既に追記済みなら何もしない。
  * 最適化レベル・`-march` はプロジェクト側の指定に任せる。`-g` は不要（§4.1）。
  * Windows（Clang / icx で MSVC ABI）では、VTune のために `-gline-tables-only` と `/DEBUG /OPT:REF /OPT:ICF`（`LINKER:` 書式で、ドライバーごとに `-Xlinker` / `/Qoption,link,` へ変換される）を足す（§4.2.1）。
    * `-gline-tables-only` は Debug / RelWithDebInfo 構成と、`CMAKE_<LANG>_FLAGS` が既に `-g*` / `/Z7` / `/Zi` を含む場合には足さない（プロジェクトのデバッグ情報を減らさないため）。
    * `-DSIMD_LENS_PDB=OFF` でどちらも足さない。
    * `/DEBUG` は最初の `project()`（トップディレクトリ）で `add_link_options` として一度だけ足し、配下のすべてのターゲットに効かせる。
    * `-Xclang -gcodeview` で自動の行テーブルを CodeView にする方法は Clang では使えたが、icx では行テーブルが出なかったため、`-gline-tables-only` に統一した。`-gcodeview` 単体は完全なデバッグ情報（`constructor`）を有効にしてしまう。
  * 検証: TeruruLibrary を icx でビルドし、65 個の `.optrpt` がすべて `<オブジェクト>.optrpt` として出力され、`--clean-yaml` で「不明」0件・出力は従来と同一（957 エントリ）。オブジェクトだけを新しくすると、その翻訳単位のレコード2つだけが削除された。Linux の icpx 2026.2.1 でも、このリポジトリ（13 翻訳単位）の 26 個のレコードがすべて `<オブジェクト>.opt.yaml` / `<オブジェクト>.optrpt` として出力され、オブジェクトだけを新しくするとその翻訳単位のレコード2つだけが削除された。

最新のレコードは削除しない（インクリメンタルビルドでは再コンパイルされない翻訳単位のレコードが再生成されないため）。

---

## 6. VS Code 拡張機能 UI/UX 仕様

### 6.1 設定項目 (`contributes.configuration`)
* `simdLens.jsonPath`: CLI が書き、拡張が読む `simd-lens.json` のパス（デフォルト: 空＝`simdLens.buildDirectory` の `simd-lens.json`。ビルドディレクトリを変えれば追従する）
* `simdLens.hotspotThresholdPercent`: `critical` と判定する最小CPU時間割合（デフォルト: `5.0`）
* `simdLens.hideColdWarnings`: `true` の場合、プロファイルが存在する状態（`profile_source` が `null` でない）では閾値未満の `warning` を非表示にする（デフォルト: `false`）
* `simdLens.showSlpMissed`: `slp-vectorizer` の `missed` を表示する（デフォルト: `false`）
* `simdLens.problemsSeverity`: Problems パネルへの報告方法（§6.2.1）。`"information"`（デフォルト）/ `"warning"` / `"off"`
* `simdLens.problemsScope`: Problems パネルに出すエントリの範囲（§6.2.1）。`"hotAndOpenFiles"`（デフォルト）/ `"all"` / `"hot"`
* `simdLens.enabled`: マーキング表示のON/OFFトグル（デフォルト: `true`）
* `simdLens.autoRun`: ビルドがレコードを書いたら `simd-lens-cli` を実行する（§6.5、デフォルト: `true`）
* `simdLens.buildDirectory`: レコードを探すビルドディレクトリ（デフォルト: `${workspaceFolder}/build`）
* `simdLens.cliPath`: `simd-lens-cli` のパス（デフォルト: 空＝同梱のバイナリ、無ければ `PATH`）。ワークスペースの設定で任意の実行ファイルを指定させないため、スコープは `machine`（ユーザー設定のみ）。
* `simdLens.vtuneCsv` / `simdLens.vtuneLoops` / `simdLens.perfReport` / `simdLens.perfScript`: 自動実行で CLI に渡すプロファイル（§7 の同名オプション。デフォルト: 空）

### 6.2 コマンド (`contributes.commands`)
* `simdLens.toggle`: マーカー表示の切り替え
* `simdLens.refresh`: `simd-lens.json` の強制再読み込み
* `simdLens.showHotspots`: 検出された `critical` / `warning` 箇所を、`critical` → CPU時間の降順でクイックピック一覧に表示してジャンプ
* `simdLens.runCli`: 全ワークスペースフォルダーで `simd-lens-cli` を今すぐ実行する（§6.5。`autoRun` が `false` でも実行する）
* `simdLens.enableForCMakeProject` / `simdLens.disableForCMakeProject`: CMake Tools の設定に records モジュールを足す・外す（§6.6）

### 6.2.1 問題（Problems）パネル
表示中の `critical` / `warning` エントリを診断として常時出力する（`source: simd-lens`、`code`: pass 名）。
* **範囲**は `simdLens.problemsScope` で決める。
  * `"hotAndOpenFiles"`（デフォルト）: `critical`（ホットなループ）は全ファイル、`warning` は **エディタのタブで開いているファイルのみ**。プロファイルが無ければ `critical` は無いので、開いているファイルだけになる。
  * `"all"`: 全ファイルの `critical` / `warning`（以前の動作）。
  * `"hot"`: `critical` のみ。
  * デフォルトをこうする理由: 実プロジェクト（TeruruLibrary のベンチマーク）では未ベクトル化ループが 491 件あり、プロファイルが無いと全件が Problems パネルに並んで役に立たなかった。ライブラリにはベクトル化できない（する必要のない）ループが多く、プロジェクト全体で見るべきなのはホットなものだけである。
  * タブの開閉（`window.tabGroups.onDidChangeTabs`）でそのファイルの診断を更新する。
* **重要度**は `simdLens.problemsSeverity` で決める。
  * `"information"`（デフォルト）: すべて `Information`。
  * `"warning"`: `critical` のみ `Warning`、それ以外は `Information`。
  * `"off"`: 出力しない。
  * デフォルトを `Information` にする理由: VS Code は `Warning` 以上の診断を持つファイルのエディタタブとエクスプローラーを黄色く色付けする。SIMD 化の失敗はコードの誤りではなく最適化の余地であり、コンパイラ警告や git の変更と同じ色で表示すると紛らわしいため（M3 後のフィードバックで変更。それ以前は `critical` を `Warning` で出していた）。
* `critical` であることは重要度ではなく **メッセージ** で示す: `Hot loop not vectorized (CPU 75.9%): <最も具体的な理由>`（partial は `Hot loop partially vectorized`）。`warning` は `Missed vectorization (CPU 1.7%): ...` / `Partially vectorized: ...`。
* 範囲はホバーと同じループキーワード（§6.3）。
* JSON 再読み込み・設定変更時は全ファイル、編集時はそのファイルのみ（追従後の行で）更新する。

### 6.3 ホバー表示内容
マーカーの付いた行の **ループキーワード（`for` / `while` / `do`、コメント・文字列内を除く最初のもの）** にマウスカーソルを合わせると、Markdown形式で以下を表示する。キーワードの無い行（`slp-vectorizer` の行など）では行の最初のトークンを対象とする。行全体を対象にしないのは、同じ行の変数などに対する言語サーバー（clangd 等）のホバーと重ならないようにするためである。同一行に複数 pass のエントリがあれば全て表示する：
* **ステータスバッジ**: `✅ Vectorized (Width: 8, Interleave: 2)`、`◐ Partially Vectorized (1/2 instances)` または `❌ Missed Vectorization`
* **プロファイル情報**（存在時）とループ範囲:
  * VTune: `CPU Time: 2.10s (56.9%) | CPI: 1.15 · Loop: lines 87–95`
  * 呼び出し先を含む時間（§5.4.1 / §5.4.2、`includes_callees: true`）: `CPU Time: 0.05s (12.8% incl. callees) · Loop: lines 52–54`、perf では `CPU: 18.0% incl. callees · 70 samples (perf) · Loop: lines 52–54`
  * perf: `CPU: 49.1% · 4,910 samples (perf) · Loop: lines 87–95`
* **コンパイラ解析理由**: 箇条書きで原因とヒントを表示。`partial` では「Vectorized instances」「Missed instances」の見出しで成功側と失敗側のメッセージを分ける（成功メッセージ `vectorized loop (...)` / `SLP vectorized ...` の文面で判別する）。見出しの括弧内はインスタンス数。メッセージは重複排除され、1インスタンスが複数のメッセージを出すこともあるため、件数がインスタンス数と異なるときは `Missed instances (2) — 3 messages` のようにメッセージ数を添える。
* **古いデータの警告**（ハッシュ不一致時）: 「ソースがビルド後に変更されています。再ビルドしてください」

### 6.4 ステータスバー
JSON が読み込まれていて `simdLens.enabled` が `true` のとき、ステータスバー左側に表示する。クリックで `simdLens.showHotspots` を実行する。
* 表示: `SIMD 6/10 · Hot 1/3`
  * **SIMD化率**: `loop-vectorize` エントリのうち `vectorized` の数 / 全数（`partial` は未達として数える。`slp-vectorizer` はループではないため対象外）。
  * **ホットスポット解消率**（プロファイルがある場合のみ）: `profile.cpu_time_percent >= simdLens.hotspotThresholdPercent` のループのうち `vectorized` の数 / 全数。
* ツールチップ: 両方の割合（%）、`partial` の数、閾値とプロファイルの種類。プロファイルが無い場合は `--vtune-csv` / `--perf-report` の案内。
* アクティブなファイルが古い（§5.5）場合はアイコンを警告に変え、ツールチップで再ビルドを促す。
* 表示・非表示の設定（`hideColdWarnings`, `showSlpMissed`）には影響されない（プロジェクト全体の実績値を示すため）。

### 6.5 CLI の同梱と自動実行
利用者が CLI をビルドし、ビルドに組み込む手間を無くすため、拡張に CLI を同梱し、拡張がビルド後に実行する。
* **同梱**: `.vsix` は1つで、`bin/win32-x64/simd-lens-cli.exe` と `bin/linux-x64/simd-lens-cli` の両方を含む（プラットフォーム別の `.vsix` にすると、公開のたびに複数のファイルをアップロードする必要があるため）。CI の CLI ジョブが Release・`-march` なしでビルドする。
  * Windows: `CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded`（静的 CRT）。依存 DLL は `KERNEL32.dll` のみで、VC++ 再頒布可能パッケージが無い環境でも動く（約 0.9 MB）。
  * Linux: `-static -s`（完全な静的リンク）。どの x86-64 ディストリビューションでも glibc のバージョンに関係なく動く（約 3.5 MB）。
  * CI は同梱用の CLI でサンプルを処理し、通常ビルドの CLI と同じ `simd-lens.json`（`generated_at` を除く）になることを確かめる。
  * `.vsix` は実行ビットを保持しないため、Linux では実行前に `chmod 755` する。
* **CLI の選択**: `simdLens.cliPath` → 同梱のバイナリ（Windows x64 / Linux x64）→ 開発時（F5）はリポジトリの `build/` の CLI → `PATH` 上の `simd-lens-cli`。見つからなければ設定を開くボタン付きの警告を1回出す。
* **起動**: `child_process.execFile` で直接起動する（シェル・cmd.exe を介さない）。引数は `--workspace <フォルダー> --build-dir <simdLens.buildDirectory> --output <simdLens.jsonPath> --clean-yaml` と、設定されたプロファイル。出力は「SIMD Lens」出力チャネルに書き、実行中はステータスバーに進捗を出す。
* **実行のきっかけ**（`simdLens.autoRun` が `true` のフォルダー）:
  * `simdLens.buildDirectory` 以下の `*.opt.yaml` / `*.optrpt` の作成・変更。最後の変更から 1.5 秒待ってから実行し、ビルド中の連続した書き込みをまとめる。削除（`--clean-yaml` 自身が消すものを含む）では実行しない。
  * 実行中に変更があれば、終了後にもう一度実行する。
  * 起動時に、`simd-lens.json` が無いか、どのレコードよりも古ければ実行する（VS Code を閉じている間のビルド）。
* ビルド（CMake のカスタムコマンド、§7）でも CLI を実行している場合は、両方が同じ `simd-lens.json` を書くため `simdLens.autoRun` を `false` にする。

### 6.6 CMake プロジェクトへの組み込み（Enable for This CMake Project）
利用者が `cmake/simd-lens-records.cmake` の場所を調べて configure の引数に足す手間を無くすため、拡張にモジュールを同梱し、コマンド1つで CMake Tools に設定する。
* **同梱**: `npm run package` の前処理（`scripts/prepackage.mjs`）がリポジトリの `cmake/simd-lens-records.cmake` を `extension/cmake/` にコピーし、`.vsix` に含める。
* **置き場所**: 拡張の起動時とコマンド実行時に、拡張のグローバルストレージ（`context.globalStorageUri`、例: `%APPDATA%\Code\User\globalStorage\sbteruru.simd-lens\`）へコピーし（内容が同じなら書かない）、設定にはそのパスを書く。拡張本体のフォルダー名はバージョンを含むため、そこを指すと更新で壊れる。グローバルストレージのパスは更新しても変わらず、中身は起動のたびに新しい版に置き換わる。開発時（F5）はリポジトリの `cmake/` の版をコピーする。Remote（WSL・SSH）では拡張がリモート側で動くため、コピーもリモート側に置かれ、CMake から読める。
* **Enable**（CMake Tools がある場合）:
  * ワークスペースフォルダーの `cmake.configureSettings` に `CMAKE_PROJECT_INCLUDE: <コピーのパス>`（`/` 区切り）を足す。ほかのキーは残す。CMake Tools 1.17 以降はプリセット使用時もこの設定をキャッシュ変数として渡す。
  * 既に別の `CMAKE_PROJECT_INCLUDE` がある場合は上書きせず、そのファイルから `include()` するよう案内する。値がこのモジュール名（`simd-lens-records.cmake`）で終わる古いコピーなら置き換える。
  * 「Configure Now」で `cmake.configure` を実行する。コンパイル規則が変わるため、最初のビルドは全翻訳単位を再コンパイルする。
  * CMake Tools のビルドディレクトリ（`cmake.buildDirectory` コマンド。プリセットの `binaryDir` も反映される）が `simdLens.buildDirectory` と違えば、ワークスペースフォルダーの `simdLens.buildDirectory` をそれに合わせる（フォルダー内なら `${workspaceFolder}/...` の形）。
* **Enable**（CMake Tools が無い場合）: `"-DCMAKE_PROJECT_INCLUDE=<コピーのパス>"` を表示し、クリップボードにコピーできるようにする。
* **Disable**: `cmake.configureSettings` から自分のモジュールの `CMAKE_PROJECT_INCLUDE` だけを消す。
  * `simd-lens.json` と、ビルドディレクトリのレコード（`*.opt.yaml` / `*.optrpt`）を削除し、マーカーを消す。設定を消すだけでは既存の `simd-lens.json` が残ってマーカーが表示され続け、レコードが残っていると次の起動時に自動実行（§6.5）が `simd-lens.json` を作り直してしまう。
  * 値は `CMakeCache.txt` に残り、次の configure・ビルドでもレコードが出力されるため、「Delete Cache and Reconfigure」（`cmake.cleanConfigure`）を案内する。メッセージには、外した設定と削除したファイルを書く。

---

## 7. CLI インターフェース仕様

```bash
simd-lens-cli \
  --workspace /path/to/repo \
  --build-dir /path/to/repo/build \
  [--vtune-csv /path/to/hotspots.csv] [--vtune-loops /path/to/vtune-loops.csv] \
  | [--perf-report /path/to/perf.txt] | [--perf-script /path/to/perf-stacks.txt] \
  [--output /path/to/repo/build/simd-lens.json] \
  [--include-external] \
  [--clean-yaml]
```
* `--build-dir` 以下を再帰的に探索し、全ての `*.opt.yaml` と `*.optrpt`（§4.1.1）を読み込む。
* `--output` 省略時は `<build-dir>/simd-lens.json`。
* プロファイルのオプションは省略可能（省略時はコンパイラ最適化レコードのみで `simd-lens.json` を生成し、`profile_source: null`）。指定できるのは「VTune（`--vtune-csv` と `--vtune-loops` の片方または両方、§4.2.3）」「`--perf-report`」「`--perf-script`（§4.2.4）」のいずれか1つで、組み合わせると入力エラー。
* `--include-external`: ワークスペース外のファイルも出力する（§5.1）。
* `--clean-yaml`: 古い `.opt.yaml` / `.optrpt` を除外・削除する（§5.6）。
* 終了コード: `0` 成功、`1` 入力エラー（引数不正・ディレクトリ不在）、`2` 出力失敗。個別の `.opt.yaml` のパース失敗は警告を標準エラーに出して継続する。
* VS Code では拡張が CLI を自動で実行する（§6.5）ため、以下の組み込みは不要。VS Code 以外（CI など）で `simd-lens.json` を作る場合や、プロファイルの指定をビルドに含めたい場合に使う。
* CMake のカスタムコマンドとして組み込むことで、ビルド完了と同時に `simd-lens.json` が自動更新され、VS Code 上のマーカーが即座に反映される。`simd-lens.json` を出力とし、レコードを出す全ターゲットを `DEPENDS` に並べる（**差分更新**）。
  ```cmake
  # add_executable / add_library の後。実行ファイルとライブラリだけを DEPENDS に並べる。
  get_property(_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/simd-lens.json"
    COMMAND simd-lens-cli --workspace "${CMAKE_SOURCE_DIR}" --build-dir "${CMAKE_BINARY_DIR}" --clean-yaml
    DEPENDS ${_targets}   # プロファイルの CSV を渡すなら、そのファイルも
    VERBATIM)
  add_custom_target(simd-lens-json ALL DEPENDS "${CMAKE_BINARY_DIR}/simd-lens.json")
  ```
  * `DEPENDS` に実行ファイル・ライブラリのターゲット名を書くと、CMake はそのターゲットの後に実行する順序と、そのファイルへの依存の両方を付ける。翻訳単位が再コンパイルされる（＝レコードが更新される）と必ずそのターゲットが再リンクされるので、`simd-lens.json` も作り直される。何も再ビルドされないビルドでは CLI は走らず、拡張の再読み込みも起きない。
  * 以前は1つのターゲットの `POST_BUILD` を勧めていたが、`POST_BUILD` はそのターゲットのリンク直後に走るため、依存関係のない他のターゲットのコンパイル（とレコード出力）と並行して実行されうる（`cmake/simd-lens-records.cmake` でこのリポジトリをビルドすると、テストのレコードが一部欠けた）。また、そのターゲットが再リンクされないビルドでは実行されなかった。
  * `BUILDSYSTEM_TARGETS` はそのディレクトリのターゲットだけを返し、INTERFACE ライブラリやカスタムターゲットも含む（`TYPE` で実行ファイル・ライブラリに絞る。このリポジトリの CMakeLists.txt 参照）。`add_subdirectory` で分かれたプロジェクトでは、各ディレクトリのターゲットも `DEPENDS` に加える。
  * 検証: 変更なしの再ビルドでは CLI は走らず（`ninja: no work to do`）、テスト・CLI・サンプルのソース、プロファイル CSV のいずれかを更新したとき、および `simd-lens.json` を削除したときだけ作り直された。`cmake/simd-lens-records.cmake` 付きのクリーンビルドでも CLI は常に最後に走り、テストのエントリ数は毎回同じだった。

---

## 8. 開発マイルストーン

* **Milestone 1 (MVP - 静的解析表示)**
  * `simd-lens-cli`: 軽量カスタム `.opt.yaml` パーサー、`!Analysis` 紐付け・同一行集約、パス正規化、ソースハッシュ、`--include-external` / `--clean-yaml`、`simd-lens.json` 出力の実装。
  * `simd-lens-ext`: `FileSystemWatcher`、緑/黄の行ハイライト、`HoverProvider`、ハッシュ照合による古いデータ表示、編集中の行番号追従の実装。
  * `samples/vector_bench.cpp` で Clang / `icx` 両方の出力が正しくマーキングされることを確認。icx/icpx はループのベクトル化結果を `.optrpt` にのみ出すため、そのパーサーを追加した（§4.1.1、検証済み）。
* **Milestone 2 (VTune 連携・ヒートマップ化)**
  * `simd-lens-cli`: VTune `hotspots.csv` パーサー、ループ行範囲の字句走査（§5.4）と範囲合算による結合の実装。
  * `simd-lens-ext`: `critical`（赤ハイライト）表示、`hideColdWarnings` 設定、Problemsパネル連携の実装。
  * 実機の VTune 2025.8 の CSV で列名・単位・`Source File` の形式を確認済み（§4.2.1）。
* **Milestone 3 (実践機能拡張)**
  * ステータスバーへの「プロジェクト全体のSIMD化率 / ホットスポット解消率」表示（§6.4）。
  * Linux `perf report` 出力のインポート対応（§4.2.2）。JSON スキーマを version 2 に更新（§4.3）。
  * `partial` のホバーで成功・失敗インスタンスのメッセージを分けて表示（§6.3）。
* **Milestone 4 (呼び出し先を含むループ時間)**
  * VTune の top-down レポート（`-loop-mode=loop-and-function`）のループ Total を `--vtune-loops` で入力し、`loop-vectorize` のエントリに呼び出し先を含む時間を付ける（§4.2.3、§5.4.1）。`profile.includes_callees` を追加し、ホバーに `incl. callees` と表示する。
  * perf では `perf record --call-graph dwarf` のサンプルを `perf script` で書き出して `--perf-script` で入力し、スタック中のフレームがループ範囲に入るサンプルを数える（§4.2.4、§5.4.2）。
* **Milestone 5 (導入の簡略化)**
  * `-g` を不要にし、Windows の PDB は `cmake/simd-lens-records.cmake` が足す（§4.1、§4.2.1、§5.6）。
  * CLI を拡張に同梱し、ビルド後に拡張が自動で実行する（§6.5）。
  * records モジュールを拡張に同梱し、コマンド1つで CMake Tools に設定する（§6.6）。
