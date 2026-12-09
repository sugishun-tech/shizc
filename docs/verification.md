# shizc 0.1.1 修正・検証記録

実施日: 2026-12-10。検証環境: Debian 13 / amd64、GCC 14.2.0、IBus 1.5.32、GLib 2.84.4。

## 入力不能につながる起動バグ

報告された環境は LXDE / X11。旧版のエラーは次のものだった。

```text
shizc: an existing local UNIX IBus/D-Bus connection is required
```

IBus の `ibus_get_address()` は、環境変数 `IBUS_ADDRESS` がない場合、接続情報ファイルを読み、その中のデーモン PID に `kill(pid, 0)` を実行する。これは実際のシグナルを送らず、プロセスの存在とアクセス権を確認する問い合わせ。

0.1.0 の seccomp はこの問い合わせも `EPERM` で拒否していた。その結果、生きている IBus が記録された有効な接続ファイルでも、接続先を取得できず起動を中止していた。

配布済み 0.1.0 のソースから取り出したフィルターと実際の libibus を使い、同じ生存 PID・接続情報に対して再現した。

```text
修正前: before sandbox: address found
        after sandbox: address missing, errno=1
        exit 1
修正後: before sandbox: address found
        after sandbox: address found, errno=0
        exit 0
```

IBus はエンジンの自動起動時に `IBUS_ADDRESS` を注入せず、親デーモンの環境を継承させる。Debian の通常の im-config 起動もこの変数を設定しない。親環境に明示的な `IBUS_ADDRESS` がなければ、自動起動したエンジンもこの不具合に当たる。ユーザーの実際の親環境や IBus の起動状態までは取得していないので、今回の報告にほかの原因が併存しないと断定するものではない。

0.1.1 は `kill(pid, 0)` だけを許可する。SIGTERM などの実際のシグナル、IPv4/IPv6 ソケット、外部プログラム実行、ファイル作成・書き込みの許可は追加していない。

## ほかの修正

- **IBus 起動処理**: 接続先発見・GDBus 接続・IBusFactory 登録を分離し、本番とテストが同じ関数を使う。不要な IBusBus のディレクトリ初期化、監視、再接続処理は使わない。ディレクトリ操作の拒否を別の確定原因としては扱っていない。
- **接続先の判定**: 明示的な単一の `unix:path` / `unix:abstract` だけを受理する。無関係な `DBUS_SESSION_BUS_ADDRESS` の値を理由に、正常なローカル IBus 接続先を拒否しない。
- **待機と診断**: 接続・認証・Hello に 5 秒の上限を設ける。名前取得とコンポーネント登録もそれぞれ 5 秒。デーモン不在、接続失敗、登録失敗、サービス名の重複を区別する。非同期キャンセル完了まで状態を保持し、タイムアウト後の不正な参照を防ぐ。
- **表示と確定の一致**: Unicode キーで直接カタカナが入力された場合に、表示は「か」なのに確定が「カ」へ戻る不整合を修正。読みをひらがなに正規化し、「ニホンゴ」から「日本語」への変換も確認した。
- **導入案内**: shizc 選択直後は日本語モード。無条件に半角/全角を押すと英数へ切り替わるため、以前の案内を修正した。GTK 用 IBus モジュールと im-config を推奨依存に追加し、更新後のログアウト・再ログインを README に明記した。
- **アイコン**: `assets/shizc.svg`、`assets/shizc-symbolic.svg`、`assets/shizc-master.png` の全 3 ファイルを更新した。SVG は連続する一筆の「し」で、離れた点や濁点はない。PNG はアプリ用 SVG から生成した 1254×1254 の RGBA 画像。旧画像はソース配布物に含めない。

## 自動検証

以下は通常ビルドと ASan + UBSan ビルドの両方で通過した。実デスクトップでの成功を示す表ではない。

| 対象 | 結果と範囲 |
| --- | --- |
| IBus 接続先探索 | 実 libibus で 21 ケース。生存 PID、古い PID、欠落ファイル、環境変数、不正アドレス、IP 接続先の拒否 |
| 起動・登録 | 5 シナリオ。認証、Hello、本番の RequestName / RegisterComponent、実 IBusFactory.CreateEngine、入力確定、デーモン切断、名前重複、登録エラー、認証待ちの 5 秒タイムアウト |
| 入力変換 | ローマ字、促音、n/nn/n'、かな幅、異常 UTF-8、境界、ランダム入力 50,000 件 |
| 入力状態 | 編集、確定、候補、モード、上限、Unicode 正規化、ランダム状態遷移 5,000 件 |
| 変換エンジン | 105,765 アサーション。最小コスト経路、候補順・重複、破損辞書、ユーザー辞書、混在 Unicode |
| 辞書コンパイラー | 424 アサーション。異常 UTF-8 / NUL、列・コスト・品詞・長さ、FIFO、出力失敗、再現性 |
| CLI | 109 アサーション。引数、かな変換、JSON、異常入力、辞書エラー、出力失敗 |
| seccomp | 11 成功・1 SKIP。生存確認の許可、実シグナル拒否、IP ソケット・外部実行等の拒否、既存 IPC、スレッド同期、x32 ABI |
| GLib/GIO | 認証済み D-Bus の送信・受信・flush・切断を、接続後の制限強化下で確認 |
| IBus エンジン | 実メソッド・シグナルを確認。46 回の preedit 更新、4 回の確定、4 回の候補更新、候補クリック、PASSWORD/PIN、focus、修飾キー |

起動・登録試験では、Unix socketpair 上で実 GDBus 認証とバス操作の相手を用意し、本番の登録関数と IBusFactory を通して `nihongo` → Space → Enter → 「日本語」を確認した。単に変換関数だけを直接呼び出す試験ではない。ただし、IBus デーモン全体や LXDE を動かした試験とも異なる。

本番実行ファイルでも、欠落アドレスファイル、古い PID、拒否すべき IP アドレスを検証した。生存 PID のケースでは、旧版の誤った「接続先なし」を通過し、このホストのソケット作成制限による実際の接続エラーまで進むことを確認した。

変更した C ファイル `startup.c`、`ibus.c`、`session.c`、`sandbox.c` は GCC `-fanalyzer` でも指摘なし。プロジェクトの厳格警告フラグでビルド警告なし。

アサーション数は独立した利用シナリオ数や網羅率ではない。LeakSanitizer はホストの ptrace / seccomp 制限と干渉するため `ASAN_OPTIONS=detect_leaks=0` で実行した。リーク検出の合格とは扱わない。

## 実デーモン試験と、この環境の限界

このホストは shizc のフィルターを掛ける前から通常の `socket(AF_UNIX)` を拒否する。したがって、実 IBus デーモンへの通常接続、LXDE / X11 と各アプリでの入力、候補ウィンドウの配置は未確認。

この区別を明示するため、通常の Debian で実行できる optional テストも追加した。

```sh
make check-desktop
```

専用の HOME / XDG ディレクトリ、dbus-run-session、実 ibus-daemon を使う。既存デスクトップやユーザー設定は変更しない。実デーモンが本番エンジンを自動起動し、実 IBusInputContext で「日本語」が一度だけ確定することを確認する構成。表示サーバーは不要だが、実際の GUI アプリの試験は代替しない。

今回の実行結果は次のとおり。成功扱いにしていない。

```text
SKIP: native AF_UNIX socket/bind/connect unavailable: Operation not permitted
SKIP: real-daemon input test was not run
```

前提条件の不足だけを SKIP とし、デーモン起動・エンジン選択・入力・確定の失敗は FAIL になる。

## 配布と実装範囲

配布するバイナリは Debian 13 / amd64 用。arm64 はソースビルド対象であり、今回の実行確認はしていない。`make deb` は独立したビルドディレクトリを使い、`SANITIZE=0`、`PREFIX=/usr` でリリース版を作る。

実行コードと辞書コンパイラーは C17、ビルド補助は Make / POSIX シェル。元の Mozc 全体を C に機械的に移植したものではなく、付属辞書と接続コスト表を使う独立実装。変換エンジンと辞書の構造は 0.1.0 から変更していない。

既存の mmap、探索範囲の絞り込み、接続計算のキャッシュ、バッファ再利用、明示変換時だけの検索、LTO は維持した。0.1.1 の速度比較は実施していない。`benchmark-results.txt` は 0.1.0 の過去の計測結果であり、今回の計測値ではない。

候補は全文単位。文節の伸縮、予測、自動学習は未実装。変換精度・候補順が Mozc と一致する保証はない。通信制限の対象は shizc プロセスであり、必要な IBus のローカル IPC と入力先アプリへの文字列受け渡しは残る。詳細は `architecture.md` と `security.md`。

## 配布物の検証

生成した Debian パッケージを展開し、CLI と IBus エンジンの両方が `shizc 0.1.1` を返すことを確認した。IBus バイナリに新しい起動処理が含まれ、旧版の一般的な接続エラー文は残っていない。パッケージ内の CLI と辞書で `nihongo` → `日本語` の変換が成功した。

辞書の SHA-256 は通常テストに使った辞書と一致し、インストールされる SVG 2 本も修正後のソースと一致した。IBus 登録 XML のバージョン、名前、実行パスを確認した。

実行ファイルは `/usr/share/shizc/shizc.dat` を参照し、作業環境への RPATH / RUNPATH はない。CLI の直接依存は libc のみ。IBus エンジンも C++ ランタイム、ASan、UBSan のランタイムを必要としない。

## 再実行

```sh
make -j2
make check
make check-sanitize
make check-desktop
make deb
```

通常の Debian では `build-essential pkg-config libibus-1.0-dev ibus dbus` を導入して実行する。ソースと辞書は同梱しており、ビルド処理に自動ダウンロードはない。

## 根拠となる実装

- `src/sandbox.c`、`src/startup.c`、`src/ibus.c`、`src/session.c`
- `tests/test_ibus_address.c`、`tests/test_startup.c`、`tests/test_ibus.c`、`tests/test_session.c`、`tests/test_sandbox.c`
- `tests/test_real_ibus.c`、`tests/test_desktop.sh`
- [IBus 1.5.32: アドレスファイルと PID の確認](https://github.com/ibus/ibus/blob/1.5.32/src/ibusshare.c)
- [IBus 1.5.32: コンポーネントの起動](https://github.com/ibus/ibus/blob/1.5.32/bus/component.c)
- [IBus 1.5.32: 接続先の書き出し](https://github.com/ibus/ibus/blob/1.5.32/bus/server.c)
