# shizc

An offline Japanese input method for IBus on Debian stable amd64.

## Install or upgrade

Run this in the directory containing the release package.

```sh
sudo apt install ./shizc_0.1.6_amd64.deb ibus-gtk ibus-gtk3 ibus-gtk4 im-config
```

If this is your first time using IBus, run `im-config -n ibus`.
Log out and back in. In `ibus-setup`, add **Japanese → shizc** under
**Input Method**, then run `ibus engine shizc` in the desktop session.

## Type

Type `nihongo` to see `にほんご`. Press Space to convert to `日本語`,
Space again to cycle candidates, and Enter to commit. Esc returns to
the reading. Press Esc again to clear it. Use 半角/全角 or the IBus
input mode control to switch between Japanese and direct input.

See the [documentation](docs/README.md) for the user dictionary, key
bindings, CLI, troubleshooting, source builds and release instructions.
