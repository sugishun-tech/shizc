# shizc

Debian 13・amd64/arm64・IBus用の日本語入力。

## インストール・更新

```sh
sudo apt install ./shizc_0.1.1_amd64.deb ibus-gtk ibus-gtk3 ibus-gtk4 im-config
```

LXDE/X11でFcitxから移る場合だけ、一般ユーザーで次を実行する。

```sh
im-config -n ibus
```

インストール・更新後はログアウト・再ログインする。

`ibus-setup` →「入力メソッド」→「追加」→「日本語」→ `shizc`。

```sh
ibus engine shizc
```

選択直後は日本語モード。そのまま入力する。「あ/A」または半角/全角キーで切り替える。

## 操作

- ローマ字で入力、Spaceで変換・次候補、Enterで確定。
- Shift+Spaceで前候補、PageUp/PageDownでページ移動、1〜9で候補確定。
- Escで変換解除・入力取消。左右/Home/End、Backspace/Deleteで編集。
- F6/F7/F8でひらがな・カタカナ・半角カナ、F9/F10で全角・半角英数。

単語登録: `~/.config/shizc/dictionary.tsv` に「よみ<TAB>単語」を1行ずつ書き、IBusを再起動する。

## ソースからビルド

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev
make -j"$(nproc)"
make deb
sudo apt install ./dist/shizc_0.1.1_$(dpkg --print-architecture).deb
```

CLI: `shizc --romaji nihongo`
