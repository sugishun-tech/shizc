# Architecture

shizc is a C17 input method for IBus and a one-shot CLI. Both use the
same converter and bundled Mozc lexicon. The project implements its own
search and composition logic. The release target is Debian stable amd64.
The sandbox also has an arm64 implementation for native source builds.

## From a key to a commit

1. `ibus-daemon` discovers `shizc.xml` and launches
   `/usr/libexec/ibus-engine-shizc --ibus`. The process loads the system
   dictionary once, reads the optional user file and registers an
   `IBusFactory` on the existing local bus. See [sandbox and startup](security.md).
2. Each engine instance owns a `shizc_session` and UI objects.
   `src/ibus.c` translates key events and distinguishes a Shift tap from
   a Shift chord. It passes the Caps Lock state to the session. The IBus
   panel displays the mode, preedit and candidates.
3. `src/session.c` keeps raw input, a UTF-8 cursor and flags for literal
   ASCII runs. `src/input.c` uses a generated trie to convert romaji.
   A following literal span or explicit finalization closes the previous
   romaji run. Pending letters display at half width. Reverse transliteration
   uses an index by first kana character. Appends can reuse a completed
   prefix. Editing invalidates it. Moving the cursor preserves the original
   spelling for F9/F10 until the next text edit. See [typing examples](usage.md).
4. Ordinary keystrokes only update composition. A conversion request calls
   `shizc_convert` on the complete reading. The IBus main loop serializes
   conversions so one converter can reuse its work buffers for all sessions.
   Candidate navigation uses the session's existing results.
5. The adapter publishes changed UI state and drains commits. A commit
   forces the next preedit to be republished, even if its text is identical.
   Focus loss and changes to password or PIN input clear composition state.
   Session resets use glibc's `explicit_bzero`. The engine keeps no input
   history, automatic learning database, telemetry or keystroke log.

The CLI in `src/main.c` runs without an IBus session or graphical libraries.
Each invocation opens its dictionary, converts one reading and exits. See
[CLI options](usage.md#command-line).

## Dictionary and search

`tools/dictc.c` compiles the ten local source lexicons and the connection
matrix at build time. A read-only mapping holds the sorted key index,
word records, strings and part-of-speech (POS) transition costs.
The loader checks the full file on startup. The underlying pages can be
shared by processes. Each converter owns its working memory.

For each reachable boundary, a first-byte or kana index narrows the
system lexicon search. The converter caches the best predecessors by
right and left POS and clears only entries touched at the previous
boundary. A single full-reading lookup handles the user dictionary.
Viterbi decoding finds the lowest-cost path through this lattice.
A bounded backward search produces other complete readings. After 256
expansions it reuses the forward pass's cost buffer to remember recent
suffixes. At a given input boundary, suffixes with identical output bytes
and the same left POS have identical possible prefixes and connection
costs. The first one removed from the queue has minimum cost. A later
equivalent suffix can be skipped even if it has different word boundaries.
The cache verifies matches byte for byte. A collision only evicts an entry.

The engine enforces a cooperative 50 ms budget and separate work limits.
If lattice construction times out, the session retains the preedit.
If alternative search runs out of time, the converter retains the best
candidate and the alternatives already found. The original reading is
available in the full result on successful conversion. See
[format, scoring and limits](data-format.md).

## Scope

The converter has no interactive phrase resizing, prediction, contextual
rewriters or automatic learning. Its segmentation, proper nouns and
candidate ordering can differ from Mozc. It excludes spelling-correction
records, special emoji, kaomoji and postal-code tables. Dictionary words
such as `日付` and `おみくじ` still appear as ordinary words.

The runtime launches no helpers. There is no custom renderer, external
service, update agent, calculator or URL launcher. For きょう and いま,
the session adds local date and time candidates at conversion. The
[optional dictionary updater](dictionary-update.md) is a separate source
maintenance tool. The release build uses portable amd64 flags and avoids
`-march=native`. The [measurements](measurements.md) compare shizc versions
on the recorded host.
