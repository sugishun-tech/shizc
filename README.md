# shizc

Debian 13・amd64/arm64・IBus用の日本語入力。

## インストール

配布されたdebを使う場合:

```sh
sudo apt install ./shizc_0.1.0_amd64.deb
```

ソースからビルドする場合:

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev
make -j"$(nproc)"
make deb
sudo apt install ./dist/shizc_0.1.0_$(dpkg --print-architecture).deb
```

IBusを有効な入力メソッドに設定し、ログインし直して `shizc` を追加する。Fcitx/Fcitx5には接続しない。

## 操作

- ローマ字で入力、Spaceで変換・次候補、Enterで確定。
- Shift+Spaceで前候補、PageUp/PageDownで候補のページ移動。
- 1〜9で表示中の候補を選択、Escで変換解除・入力取消。
- F6/F7/F8でひらがな・カタカナ・半角カナ、F9/F10で全角・半角英数。
- 左右矢印・Home/Endで移動、Backspace/Deleteで編集。
- 半角/全角キー、またはパネルの「あ/A」で入力を切り替える。

単語登録は `~/.config/shizc/dictionary.tsv` に「よみ<TAB>単語」を1行ずつ書き、IBusを再起動する。

```sh
shizc --romaji nihongo
```
