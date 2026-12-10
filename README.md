# shizc

Debian 13・IBus用の日本語入力。

## インストール・更新

```sh
sudo apt install ./shizc_0.1.3_amd64.deb ibus-gtk ibus-gtk3 ibus-gtk4 im-config
```

初めてIBusを使う場合は `im-config -n ibus` を実行する。
ログアウト・再ログイン後、`ibus-setup` で「日本語」→「shizc」を追加し、`ibus engine shizc` で選ぶ。

## 操作

- 半角/全角：日本語・英数切替。
- ローマ字入力 → Space：変換・次候補、Enter：確定。
- Shift+Space：前候補、PageUp/PageDown：ページ移動、1〜9：候補確定。
- Esc：変換解除・取消。左右/Home/End、Backspace/Delete：編集。
- F6/F7/F8：ひらがな・カタカナ・半角カナ。F9/F10：全角・半角英数。
- Shift+英字：一時的な英数入力。Shiftだけを押して離すと日本語へ戻る。

## 単語登録

`~/.config/shizc/dictionary.tsv` に「よみ<TAB>単語」を1行ずつ書き、IBusを再起動する。
読み全体が一致した場合だけ候補に出る。`した<TAB>↓` は「した」だけに適用され、「けした」には適用されない。

## ソースからビルド・辞書更新

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev python3
make -j"$(nproc)"
make deb
sudo apt install ./dist/shizc_0.1.3_$(dpkg --print-architecture).deb
```

内蔵辞書をMozcのGitHub版から更新する場合は、ソースのディレクトリで次を実行してdebを再インストールする。

```sh
python3 tools/update_mozc_dictionary.py
make deb
```
