# shizc 0.1.3 implementation

## Scope

This project is an independent C17 implementation using the supplied Mozc
lexicon and POS connection costs. It does not wrap Mozc's C++ executable or
link libstdc++. The release target is Debian 13 with IBus, on amd64 or arm64.
The binary release is built for amd64; arm64 requires a native source build.

The conversion model is a dictionary lattice with POS transition costs and
Viterbi decoding. The best candidate is the minimum-cost path of this model;
resource-bounded backward search produces alternatives. This is not the whole
Mozc conversion pipeline. Upstream predictive, contextual rewriter,
collocation and segmentation heuristics have not been ported. Consequently,
some readings, proper nouns and candidate ordering will differ from Mozc.
IBus selects candidates for the complete preedit. Interactive bunsetsu resizing
is not implemented; shorter phrases can be converted individually.

## Executables

- `shizc`: one-shot CLI converter. Its default result is a newline-separated
  list of at most ten candidates. `--romaji` converts Latin input to kana first;
  `--json` emits escaped UTF-8 JSON; `--limit` is 1..32. Explicit dictionary paths
  are supported. `--` allows a reading beginning with a hyphen.
- `ibus-engine-shizc`: IBus engine, one shared loaded system dictionary, separate
  volatile composition state per input context. Uses the IBus panel, not a
  custom renderer. No runtime helper process is launched. Startup uses the public
  GDBusConnection and IBusFactory APIs directly. It reads one existing local IBus
  address, performs the standard bus handshake/name registration, then seals the
  socket policy. It does not instantiate IBusBus or watch/recreate its bus directory.
- `dictc`: build-time C dictionary compiler. Not installed as a runtime daemon.
- `tools/update_mozc_dictionary.py`: manually run Python source-data updater.
  Pins one official Google/Mozc revision, validates all downloaded files before
  replacement, and retains provenance and upstream licenses. It is never run by
  the input engine or by an ordinary build. See dictionary-update.md.

## Data and performance

The ten source lexicon files and connection table are included, so `make` does
not download anything. `dictc` sorts/deduplicates records and excludes explicit
spelling-correction records. Postal-code, emoji, kaomoji and auxiliary rewriter
data are not compiled. Ordinary dictionary words such as “日付” or “おみくじ”
are still words; removing a special feature does not erase those words.

The binary format is versioned, explicitly little-endian and alignment-safe.
A read-only memory mapping holds sorted key indexes, word records, strings
and a dense signed 16-bit connection matrix. The loader validates sizes,
offsets, UTF-8, POS IDs, sort order and a checksum before use. The checksum
checks accidental corruption, not cryptographic authenticity. The dictionary
must remain immutable while mapped; a malicious concurrent truncation can
cause SIGBUS. Install it root-owned rather than edit the mapped file in place.

Lookup starts with a first-byte index or a direct kana-character index and
progressively narrows a sorted key interval. User entries are deduplicated and
looked up once against the complete reading; they never match internal lattice
segments. File order is retained for equally scored entries with the same
reading. The lattice reuses work
buffers and caches the best predecessor by right POS and left POS; only touched
POS cache entries are cleared between boundaries. There is no candidate search
on ordinary keystrokes. No build uses
`-march=native`, so amd64 packages do not assume the build machine's CPU.
Benchmark numbers describe this implementation in the measured environment;
they are not evidence of being faster than Mozc.

## State and limits

No automatic learning, history database, input telemetry or debug keystroke
log is implemented. The system dictionary and optional two-column UTF-8 user
dictionary are read-only. The default user dictionary is under
`$XDG_CONFIG_HOME/shizc/dictionary.tsv`, or `~/.config/shizc/dictionary.tsv`.
The user dictionary is limited to 4 MiB and 4096 entries. Entries use noun POS
and a preferred cost; this minimal format has no user-defined POS classes.
An entry applies only if its reading equals the entire conversion input.
There is no prefix, suffix, inflection or substring expansion of user entries.

The input limit is 1023 UTF-8 bytes, output 4095 bytes and candidate list 32
unique strings. Overlong input is rejected while preserving the current
composition. Lattice/search work is bounded so hostile or unusually ambiguous
input cannot allocate memory without limit. Alternative search may end before
32 candidates; the best Viterbi path and unchanged reading remain available
when the conversion succeeds.

A cooperative 50 ms monotonic-clock budget covers lattice construction and
alternative search, in addition to node/transition/search-state limits.
The clock is checked in batches. A lattice timeout fails while the session
keeps its preedit; an alternative-search timeout retains the already computed
best candidate and candidates found so far. This does not provide a hard
real-time bound on scheduler delays, page faults or kernel I/O.

Composition records per-byte literal ASCII spans to reproduce Mozc's default
Shift-to-ASCII behavior without committing an existing Japanese prefix.
Roman input follows the upstream default table and keeps pending characters
separate from finalized output. A trailing `n` remains `n` while editing and
becomes `ん` on Enter/Space; `nn` consumes both letters. Pending ASCII is shown
at half width in shizc. The generated trie avoids rescanning all rules.
IBus distinguishes a Shift tap from a Shift+character chord and propagates
CapsLock. UI objects are retained only for the current context; unchanged
preedit/candidate/auxiliary UI is not republished on every event. Focus loss
and password/PIN transitions clear the session and its UI caches.
Memory erasure uses glibc's `explicit_bzero`, retaining complete erasure while
avoiding a byte-by-byte volatile loop over the candidate buffers. Kana-to-Latin
transliteration uses a first-character index instead of scanning every rule.

## Removed functionality

The input executables have no application-network clients, Google-specific services,
telemetry/crash upload, update service, URL launchers, external process
launchers, fortune/dice/calculator commands, emoji/kaomoji special conversion,
postal lookup, date/time insertion, Unicode-codepoint conversion, usage
popups, English-variant/correction/number-format rewriters, prediction,
real-time conversion, automatic learning, Qt settings tools or custom renderer.
Other OS frontends and Fcitx plugins are not included. The graphical front end
uses IBus only; plain CLI conversion has no GUI dependency.

Crash core dumps are disabled; seccomp denies creating/writing new files and
IPv4/IPv6 sockets. The precise local IPC trust boundary is in security.md.
This is a bounded, tested release, not a claim that all possible bugs have been
eliminated or that the desktop itself cannot communicate.

## Verification

`make check` runs input, session, engine, sandbox, and startup/integration tests.
`make check-sanitize` builds separate ASan/UBSan executables.
`make check-integration` exercises bounded IBus address/PID discovery, GLib/GIO,
IBus registration/factory protocols, and input/commit signals.
`make check-desktop` is an optional isolated real-daemon test when local Unix
sockets, ibus-daemon and dbus-run-session are available. It does not need a display
server, modify the current desktop, or replace checks in actual applications.
`make benchmark` measures repeated conversions after dictionary initialization.
See verification.md for the actual run results and limitations of this release.
