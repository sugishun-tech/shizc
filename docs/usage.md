# Using shizc

## Keyboard

IBus shows the current composition (preedit) before it reaches the application.
The engine starts in Japanese mode. Keep the desktop's keyboard layout.

| Key | Action |
| --- | --- |
| 半角/全角 or the IBus input mode control | Commit an active composition and toggle Japanese/direct input |
| Space / Shift+Space with no preedit | Insert a full-width / ASCII space in Japanese mode |
| Space, Tab or Henkan with a preedit | Convert the reading, then cycle forward |
| Shift+Space or Shift+Tab | Cycle backward once the candidate list is open |
| Up / Down | Previous / next candidate |
| PageUp / PageDown | Previous / next page, wrapping at the ends |
| 1–9 | Commit a candidate on the current page |
| Enter | Commit the current text or highlighted candidate |
| Esc | Cancel conversion, then clear the reading on a second press |
| Left / Right, Home / End | Edit the reading by character or jump to an end |
| Backspace / Delete | Cancel conversion first, then delete before / at the cursor |
| F6 / F7 / F8 | Hiragana / katakana / half-width katakana |
| F9 / F10 | Full-width / half-width Latin text |
| Shift+letter | Begin temporary ASCII input without committing a Japanese prefix |
| Tap Shift alone | Leave temporary ASCII input |

The candidate list covers the whole composition. To change a reading, press
Esc while viewing a candidate, edit it, then press Space again. For separate
phrase choices, convert one phrase at a time. Typing a new letter while a
candidate is highlighted commits that candidate and starts a new composition.

A single shifted initial keeps later lowercase letters literal, as in
`Google`. After two or more consecutive shifted letters the next unshifted
letter resumes romaji, as in `ABCka` → `ABCか`. A Shift tap works with
either Shift key individually, including when you release the previous
letter during the tap. Overlapping the two Shift keys cancels the
tap. Releasing the Shift used for a letter leaves the word intact.
Shortcuts with Ctrl, Alt or Super pass through to the application.
Keypad Tab and ISO Enter work like Tab and Enter.

Japanese composition widens digits and symbols (e.g. １２３！？).
Backslash and ¥ produce ￥. The romaji rules still take precedence,
including 、。ー「」 and the z shortcuts. Use F10 for the original ASCII
keys. Temporary ASCII and direct input keep their original width.

Convert the entire reading `kyou` (きょう, 今日) or `ima` (いま, 今).
The first dictionary candidate stays selected. Press Space again or use
keys 2–4 for dates (2026年12月24日, 2026/12/24, 2026-12-24) or times
(09:05, 9時05分, 09:05:07). Values use the system's local time at
conversion and stay fixed until you cancel and convert again.

F6–F10 handle direct half-width kana and combining voicing marks.
For example, `ｶﾞ` previews as `が`, `ガ`, `ｶﾞ`, `ｇａ` and `ga` respectively.
Esc restores the original input. Enter without a preview preserves `ｶﾞ`.

A trailing `n` stays editable. Enter finalizes it as `ん`, and Space uses
`ん` for conversion. The two keys in `nn` produce one `ん` and are both
consumed. Type `kon'nichiha` or `konnnichiha` for `こんにちは`.
A doubled consonant such as `kk` leaves the second `k` pending for the
next syllable, as in `gakkou` → `がっこう`.

Commit or cancel before switching fields. IBus handles the displayed
preedit on focus loss, which can differ from pressing Enter on a pending
`n`. The engine clears composition state on focus loss. Reported password
and PIN fields bypass conversion. Late key and panel events after focus
loss or disablement cannot start another composition.

## Personal dictionary

Save a UTF-8 file at `~/.config/shizc/dictionary.tsv`. If `XDG_CONFIG_HOME`
is an absolute path, use `$XDG_CONFIG_HOME/shizc/dictionary.tsv` instead.
Separate the reading and output with **one literal tab**. This example
registers two candidates for the same reading.

```text
した	↓
した	👇
```

These entries are candidates for `した`. They do not match `けした`,
`あした`, `したい` or `したした`. Spaces count as part of the reading.
The system dictionary still segments longer phrases. Repeated identical
pairs collapse to their first occurrence. Equally scored user entries keep
file order. The engine considers up to 31 distinct registrations per reading
and reserves a place for the reading itself in the list of 32 candidates.

Use nonempty fields. Empty lines and lines beginning with `#` are ignored.
The file must be a regular file of at most 4 MiB, with at most 4,096
entry rows before deduplication. A reading can contain up to 1,023 UTF-8
bytes and a surface form up to 4,095. A malformed entry prevents loading.
Check the file with the CLI, then restart IBus or log out and back in to
reload it. Upgrading shizc leaves this file in place.

## Command line

```sh
shizc にほんご
shizc --romaji --limit 1 nihongo
shizc --json --limit 4 した
shizc --user-dictionary "$HOME/.config/shizc/dictionary.tsv" けした
shizc -- -test
```

The CLI loads the default personal dictionary when present. Use
`--user-dictionary FILE` to select a different file. `--romaji` converts
the argument to kana before dictionary lookup. Output defaults to ten
candidates, one per line. `--limit` accepts unsigned decimal integers
from 1 to 32. `--json` returns an array of objects with `text` and integer
`cost` fields. Lower costs are preferred. The unchanged reading may carry
a large fallback cost.

To test a local build without installing it, run this from the source root.

```sh
make core
build/shizc --dictionary build/shizc.dat --romaji --limit 1 nihongo
```

## Troubleshooting

- **No shizc in IBus.** Check `ibus list-engine` and `ibus engine` in
  your desktop session. Confirm that `/usr/share/ibus/component/shizc.xml`,
  `/usr/libexec/ibus-engine-shizc` and `/usr/share/shizc/shizc.dat` are
  installed. Log out and back in after installing or upgrading. If
  `ibus engine shizc` returns a nonzero status, query `ibus engine` and
  confirm the active method with a short input test.
- **CLI works but the desktop cannot connect.** Check that the session
  uses IBus. A stale or empty `IBUS_ADDRESS` overrides file discovery.
  The engine needs a running local daemon, access to `/proc/self/fd` and a
  working Unix socket. A disconnected engine exits. After the daemon
  restarts, select shizc again. See the [startup checks](security.md).
- **The layout lacks 半角/全角.** Use the IBus input mode control. A US
  layout can send a grave accent from the same physical position. shizc
  preserves that character. It recognizes the unmodified key symbols
  `Zenkaku_Hankaku`, `Zenkaku`, `Hankaku` and `Eisu_toggle` for switching.
- **Invalid user dictionary.** Run `shizc した` to see the failing line
  number. Check the tab, field lengths and UTF-8 encoding. To isolate the
  system dictionary, try `shizc --user-dictionary '' した`.
- **A long phrase cannot convert.** The engine limits both reading length
  and conversion work. Shorten the composition or commit it in parts.
  See the [limits](data-format.md).
