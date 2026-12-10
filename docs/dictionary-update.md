# Mozc内蔵辞書の更新

shizcのソースディレクトリで実行する。

```sh
python3 tools/update_mozc_dictionary.py
make -j"$(nproc)"
make deb
```

Python 3.9以降の標準ライブラリを使う。外部Pythonパッケージは不要。
更新スクリプトを実行している間は、同じソースで`make`を並行実行しない。
完成したdebをインストール後、ログアウト・再ログインする。

## 取得元と更新対象

取得元は公式の [google/mozc](https://github.com/google/mozc)。既定では`master`を一度だけ
完全なcommit IDに解決し、すべてのファイルをそのcommitのHTTPS URLから取得する。
ブランチが取得途中で進んでも、異なる世代の辞書と接続行列は混ざらない。

| Mozc側のファイル | shizc側のファイル |
| --- | --- |
| `src/data/dictionary_oss/dictionary00.txt`〜`dictionary09.txt` | `data/dictionary00.txt`〜`dictionary09.txt` |
| `src/data/dictionary_oss/connection_single_column.txt` | `data/connection.txt` |
| `LICENSE` | `data/upstream/LICENSE.mozc` |
| `src/data/dictionary_oss/README.txt` | `data/upstream/README.dictionary.txt` |

取得commit、取得時刻、各ファイルのSHA-256、サイズ、POS数、単語件数を
`data/upstream/manifest.json`に記録する。SHA-256は取得した内容を後から照合するための記録。
取得時の出所確認にはHTTPSの証明書検証を使う。

`~/.config/shizc/dictionary.tsv`の単語登録は変更しない。ローマ字入力規則とCのコードも変更しない。
IME本体からこのスクリプトを呼ぶ処理や、自動更新処理はない。

## commitの固定・取得せずに更新

特定のcommitを指定する場合:

```sh
python3 tools/update_mozc_dictionary.py --revision 2b9916deb8204f121a91e6ddad7bf88f0567d706
```

ローカルにあるMozcのソースから更新する場合:

```sh
python3 tools/update_mozc_dictionary.py --source-dir /path/to/mozc
```

`--source-dir`には`LICENSE`と`src/`のあるディレクトリを指定する。このモードは通信しない。
Gitが利用可能ならHEADと対象ファイルの変更有無を記録する。Gitのないソースアーカイブでも
利用でき、その場合はcommitを不明として記録する。どちらも実際のファイルのSHA-256を残す。

取得と検証のみを行う場合:

```sh
python3 tools/update_mozc_dictionary.py --check-only
```

## 検証と失敗時の動作

取得先は一時ディレクトリ。UTF-8、行長、フィールド数、読み・表記の長さ、品詞ID、
単語コスト、接続行列の次元・全セル数・値の範囲、ファイルサイズを検証する。
未対応の形式変更、欠落したファイル、短いダウンロードはエラーとして停止する。
`SPELLING_CORRECTION`行は形式を検証した上で、既存の辞書コンパイラと同じく登録対象から除外する。

全ファイルの検証完了後に既存ファイルをバックアップし、置換する。通常の例外や割り込みで
置換が途中になった場合はバックアップから戻す。強制終了で処理が中断された場合も、
次回のスクリプト起動時に保存したjournalを読み、未完了の置換を元に戻してから処理を始める。
強制終了後は、ビルドする前にスクリプトを再実行する。

書き込み先の故障などで復旧自体が失敗した場合は、`.mozc-dictionary-update/`にバックアップを
残して停止する。この場合は原因を解消してから再実行する。同時に二つの更新スクリプトは起動できない。

## 検証履歴

2026-12-10に公式commit `2b9916deb8204f121a91e6ddad7bf88f0567d706`から13ファイルを実取得した。
接続行列は2672×2672、重複排除前の有効エントリは1,281,914件、除外対象は60件。
辞書10ファイルと接続行列は入力アーカイブ内のファイルとSHA-256が一致した。
この更新で新しい語彙が増えたわけではなく、現行の公式ソースと一致することを確認した。

回帰テスト:

```sh
python3 -m unittest discover -s tests -p 'test_update_mozc_dictionary.py'
```
