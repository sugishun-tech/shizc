# Historical verification for shizc 0.1.3

This is the report from 2026-12-10, translated from the original release.
It compares the supplied `shizc.zip` (0.1.2) with 0.1.3 for Debian 13 amd64
and IBus. See [0.1.4 measurements](measurements.md) for the current run.

## Changes verified in 0.1.3

### User dictionary

The previous converter inserted user entries at each position in a reading.
Version 0.1.3 looked them up once for the entire reading. With
`した<TAB>↓` registered, the following results applied.

| Reading | User candidate `↓` |
| --- | --- |
| `した` | Present |
| `けした` | Absent |
| `あした` | Absent |
| `したい` | Absent |
| `したした` | Absent |
| `した` with surrounding spaces | Absent |

Multiple entries for a single reading remained valid. The change preserved
system dictionary segmentation, the user file format and existing user
files. The package and updater did not rewrite them.

### Romaji and pending input

The converter replaced custom `nn` lookahead with a 389-node trie generated
from 322 upstream rules. It tracked input order, pending characters and
resolved kana separately. The session distinguished preedit from explicit
finalization with Enter or Space.

| Keys | Preedit | Enter |
| --- | --- | --- |
| `n` | n | ん |
| `nn` | ん | ん |
| `nnn` | んn | んん |
| `nnnn` | んん | んん |
| `na / ni / nu / ne / no` | な / に / ぬ / ね / の | Same |
| `nya / nyu / nyo` | にゃ / にゅ / にょ | Same |
| `naninuneno` | なにぬねの | Same |
| `nyanyunyo` | にゃにゅにょ | Same |
| `nna` | んあ | Same |
| `nnna` | んな | Same |
| `nnya` | んや | Same |
| `nnnya` | んにゃ | Same |
| `n'na` | んな | Same |
| `n'nya` | んにゃ | Same |

Both keys in `nn` were consumed. The previous test expecting
`konnichiha` to produce `こんにちは` was corrected. The pinned table
uses `kon'nichiha` or `konnnichiha` for that output.

Tests covered Backspace from `ny` to `n` followed by more input, cursor
movement on pending `n`, F6, cancellation and temporary ASCII boundaries.
Pending letters stayed half-width. The comparison covered the table and
composition behavior. It excluded full Mozc display, candidate generation,
phrase editing and prediction.

The IBus `PREEDIT_COMMIT` policy left focus-loss handling to IBus. The
engine did not send a second commit on focus loss. The displayed text at
that point could differ from explicit finalization with Enter or Space.

### Dictionary maintenance

The new [manual updater](dictionary-update.md) used the Python standard
library, with a single resolved revision for all 13 files, HTTPS
verification, staged validation, backups and journal recovery. An actual
download from `2b9916deb8204f121a91e6ddad7bf88f0567d706` reproduced all ten
bundled dictionaries and the matrix byte for byte. The source manifest
recorded the digests and sizes. The updater left the personal dictionary,
romaji tables and C sources untouched.

### Performance changes

- A generated trie replaced linear scans over romaji rules.
- A first-kana index avoided scanning 289 reverse transliteration rules.
- Pure ASCII width conversion skipped redundant UTF-8 normalization.
- A direct kana index skipped broad prefix searches in the system lexicon.
- A single remaining dictionary key allowed a bulk suffix comparison.
- Best transition costs were cached by left POS, and repeated ASCII scans were removed.
- glibc `explicit_bzero` replaced the volatile byte loop for complete session erasure.

Dictionary validation, length limits, memory clearing and runtime socket
restrictions remained in place.

## Historical benchmark

Both versions ran on the same host and dictionary using GCC 14.2, `-O3`,
LTO and the same hardening flags. The comparison alternated five runs per
version on a fixed CPU and took the median of the five values for each
metric. The same 0.1.3 `tools/bench_input.c` was linked against both versions.
Each conversion run used 12 phrases × 1,000 repetitions. The timings
exclude rendering and IBus round trips.

| Operation | 0.1.2 | 0.1.3 | Old/new time |
| --- | ---: | ---: | ---: |
| Ordinary input, one key | 1.410 µs | 0.792 µs | 1.78× |
| `nihongo`, seven keys and Enter | 42.746 µs | 2.311 µs | 18.50× |
| Kana sentence to Latin | 42.596 µs | 1.670 µs | 25.51× |
| 512 ASCII bytes to full width | 4.564 µs | 1.025 µs | 4.45× |
| Complete session reset | 40.388 µs | 1.326 µs | 30.46× |
| 512 `a` characters to hiragana | 4.047 µs | 4.003 µs | 1.01× |
| Conversion p50 | 62.464 µs | 57.308 µs | 1.09× |
| Conversion mean | 66.974 µs | 63.401 µs | 1.06× |

Ordinary key time fell by about 43.8% and median conversion time by about
8.3%. Dictionary load, validation and indexing rose from 131.153 to
140.695 ms. Conversion p95 moved from 107.442 to 107.132 µs and p99 rose
from 158.669 to 176.195 µs. Scheduling on the shared host contributed
variability. The [raw log](benchmark-results.txt) and
[machine-readable results](benchmark-results.json) retain all five runs.

## Historical tests

The 0.1.3 report recorded successful `make check` and `make check-sanitize`
runs with the following coverage.

| Area | Historical result |
| --- | --- |
| Romaji | 322 rules, 102,768 comparisons with the independent TSV string model matched |
| Input transforms | 200,000 randomized cases including invalid UTF-8 and capacity limits passed |
| Session | 25,000 transitions plus n/ny/nn, Shift/Caps Lock, cursor and candidate regressions passed |
| Editing | 37,449 strings checked for navigation, deletion, end no-ops and UTF-8 boundaries |
| Engine | 124,150 checks passed |
| Candidate equivalence | All text, ordering and costs matched across 8,198 inputs with no exclusions |
| User dictionary | Exact matches, multiple choices, duplicates and rejection of substring matches verified |
| Kana-to-Latin index | 20,578 comparisons matched |
| Pure ASCII shortcut | 34,738 comparisons matched on return value and buffer, including controls, boundaries and overlap |
| Dictionary compiler | 424 checks passed |
| CLI | 109 checks passed |
| Dictionary updater | 20 tests passed and remote retrieval succeeded |
| IBus address discovery | 37 cases passed |
| IBus integration | D-Bus calls, signals, registration, CreateEngine, conversion, commit, disconnect and timeout over a socketpair |
| Sustained IBus input | 1,257 total commits including 1,250 stress commits, and 5,984 preedits |
| Sandbox | 11 passed, 1 skipped |
| Static analysis | GCC `-fanalyzer` produced no diagnostics across eight C translation units or the final ASCII rerun |
| Generated data | Forward and reverse tables matched their source TSV files |

The sanitizer runs used `ASAN_OPTIONS=detect_leaks=0`. Live ASan
allocations measured 475 KiB both before and after the IBus stress run.
LeakSanitizer coverage was unavailable. See the [test log](test-results.txt)
and [package extraction checks](package-verification.txt).

## Limitations of that run

The host denied new AF_UNIX socket, bind and connect calls with
`Operation not permitted` before shizc's filter. The optional desktop
test skipped before daemon launch. The run used existing socketpairs for
local IPC. The owner's Debian desktop, applications such as Firefox,
side-by-side input against a running Mozc process and native arm64 builds
were untested. The romaji comparison relied on upstream rules, source,
tests and the independent model.

## Upstream references used in that run

- [Google Mozc](https://github.com/google/mozc)
- [Default romaji-to-kana table](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/data/preedit/romanji-hiragana.tsv)
- [Kana-to-romaji table](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/data/preedit/hiragana-romanji.tsv)
- [CharChunk input](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/composer/char_chunk.cc)
- [CharChunk tests](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/composer/char_chunk_test.cc)
- [Composition tests](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/composer/composition_test.cc)
- [Dictionary notes and licenses](https://github.com/google/mozc/blob/2b9916deb8204f121a91e6ddad7bf88f0567d706/src/data/dictionary_oss/README.txt)
