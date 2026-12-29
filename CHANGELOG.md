# Changelog

## 0.1.8 (2026-12-29)

- Keep the caret on the correct side of kana formed next to literal ASCII.
  Convert half-width kana and combining marks in F6–F10 previews.
- Preserve the reading when inserting local dates and times. Use the last
  candidate slot when the reading is already present. Allow reconversion
  from a candidate stored in the destination result.
- Reject missing or empty dictionary shards and prevent the compiler from
  overwriting its inputs. Check backups before restoring and allow recovery
  after interrupted cleanup. Report help and version output failures.
- Add editing, IBus and recovery regressions and an optional full-dictionary
  cost comparison with `make check-corpus`. No dictionary migration is needed.

## 0.1.7 (2026-12-24)

- Use full-width spaces, symbols, yen and digits in Japanese input.
  Shift+Space inserts an ASCII space when the preedit is empty.
- Offer local dates for きょう and times for いま after the first candidate.

## 0.1.6 (2026-12-22)

- A Shift tap now exits temporary ASCII even if the previous letter is
  released during the tap. Repeated IBus mode notifications no longer
  toggle the mode twice or commit text unexpectedly. Keypad Tab and
  ISO Enter follow the usual conversion and commit bindings.
- Keep the cursor past completed romaji rules when typing before an
  existing letter. For example, `n`, Home, `n`, `a` now gives `んあ`.
- Skip equivalent suffixes during long candidate searches so repeated
  readings such as ten copies of `あれ` can offer alternatives. Check the
  time budget even while discarding duplicate states.
- Avoid redundant IBus hide signals on ordinary commits. Add a repeatable
  [burst test](docs/README.md#development-and-tests) for asynchronous keys.
  The dictionary format and user files are unchanged.

## 0.1.5 (2026-12-19)

- Fix release tests on Debian slim by including shizc documentation during
  installation of both the current and previous packages. Keep all installed
  file comparisons. No input engine or dictionary changes.

## 0.1.4 (2026-12-19)

- Ignore late key events after focus loss or disable. Keep overlapping Shift
  keys from ending temporary ASCII input. Recognize the standalone Zenkaku
  keysym and preserve the grave key on US layouts.
- Keep the original spelling for F9/F10 after cursor motion, respect literal
  ASCII when reconverting and discard stale candidates on cancellation.
  Moving through repeated `w` no longer rewrites the reading. Reject an edit
  that would leave an oversized composition while keeping the text editable.
- Reuse completed romaji chunks on append. The spelling buffer and offsets
  add about 1 KiB per active session. See [measurements](docs/measurements.md).
- Reduce the maximum combined A* path and heap buffers from 3.5 MiB to
  2 MiB on amd64. Reject duplicate or oversized IBus addresses and malformed
  GUIDs before connecting. Use an absolute path for a manual `unix:path`.
- Preserve first occurrence order for equally scored personal dictionary
  entries. Validate skipped spelling corrections during dictionary compilation.
  The CLI rejects signs and leading whitespace in `--limit`.
- Add Debian stable amd64 package checks and publication for bare numeric
  tags. Correct the installed IBus XML version. No dictionary format change
  or user file migration is needed. Restart IBus after upgrading.

## 0.1.3 (2026-12-10)

- Match personal entries only against the entire reading.
- Use Mozc's romaji table and pending `n` and chunk rules. Speed up roman
  input and dictionary lookup and extend regression coverage.
- Add a manual updater with revision pinning and verification.

## 0.1.2 (2026-12-10)

- Bound conversion time and address-file reads. Deduplicate personal entries.
- Support temporary ASCII and Shift taps. Fix width conversion and mixed
  ASCII/kana editing. Reduce input work and repeated IBus updates.
- Add coverage for deadlines, malformed files, modifiers, sustained IBus
  input and randomized transitions.

## 0.1.1 (2026-12-10)

- Fix daemon discovery under seccomp and improve startup diagnostics.
- Avoid unnecessary IBusBus filesystem initialization and reconnections.
- Correct input normalization and replace the icons with a single し stroke.

## 0.1.0 (2026-12-10)

- Introduce the C implementation with local dictionary data, IBus input
  and seccomp network restrictions.
