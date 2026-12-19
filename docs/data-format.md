# Dictionary format and search

`tools/dictc.c` compiles the bundled text files into a deterministic,
little-endian `shizc.dat` using C and local data only. `make core` builds
both the compiler and the system dictionary. To run the compiler directly
after building it, use the following command.

```sh
build/dictc build/shizc.dat data/connection.txt data/dictionary*.txt
```

## Source records

A row has five tab-separated fields in the order
`reading<TAB>lid<TAB>rid<TAB>word_cost<TAB>surface`. The only supported
sixth field is `SPELLING_CORRECTION`. The compiler validates these rows
and excludes them. For a matching reading, surface and both part-of-speech
(POS) IDs, only the lowest cost is kept. Identical surfaces with distinct
POS IDs remain available for different contexts.

The first line of `connection.txt` gives the POS count. Exactly its square
in signed 16-bit values must follow, one per line, in row-major order
`cost[previous_rid][next_lid]`. Sentence start and end use ID 0.

The bundled sources have 1,281,974 records, including 60 marked spelling
corrections. After exclusions and deduplication, 1,217,397 records cover
744,003 readings. The matrix is 2,672 × 2,672. The resulting file occupies
75,838,344 bytes. See the [source record](source-provenance.txt).

## Binary layout

All integer fields are little-endian. Offsets in the 96-byte header are
absolute byte positions, measured from the start of the file.

| Offset | Type | Meaning |
| ---: | --- | --- |
| 0 | 8 bytes | `SHIZCD01` |
| 8 | u32 | Format version 1 |
| 12 | u32 | Header size 96 |
| 16 | u64 | Total file size |
| 24 | u64 | Reading index offset |
| 32 | u64 | Word records offset |
| 40 | u64 | String pool offset |
| 48 | u64 | String pool size before alignment padding |
| 56 | u64 | Connection matrix offset |
| 64 | u32 | Reading count |
| 68 | u32 | Word record count |
| 72 | u32 | POS count |
| 76 | u32 | Longest reading in UTF-8 bytes |
| 80 | u64 | Matrix cell count |
| 88 | u64 | 64-bit FNV-1a checksum |

The checksum covers bytes 0–87 and all bytes starting at offset 96.
It detects accidental corruption. It cannot establish who produced
the dictionary. The loader also checks offsets, counts, strings, POS,
costs, reserved fields and reading order.

- The reading index has 16-byte records in strictly increasing UTF-8 byte
  order, each with `string_offset:u32, first_word:u32, word_count:u32,
  byte_length:u16, reserved:u16`.
- Each 16-byte word record contains `surface_offset:u32, word_cost:i32,
  lid:u16, rid:u16, byte_length:u16, reserved:u16`.
- Both string offsets are relative to the pool. Strings are NUL-terminated
  UTF-8. Entries with the same reading and surface share the surface string.
  Zero padding aligns the matrix to eight bytes. Each matrix cell is an i16.

## Search and scoring

The converter narrows sorted ranges by prefix, adding matched system words
at every reachable boundary. Fallback edges preserve individual Unicode
scalars (cost 14,000) and runs of at least two ASCII letters, digits or
underscores (cost 8,000). A [personal dictionary](usage.md#personal-dictionary)
match spans the entire reading. It uses the same POS as an unknown word
(ID 1851 for the bundled matrix) and word cost −2,000.

Viterbi decoding minimizes the sum of word and transition costs, including
the transitions at sentence start and end. A backward A* search uses the
best prefix costs as lower bounds to enumerate alternatives. Identical
output strings appear once. Up to 32 complete candidates include the
original reading, even when it only appears as a fallback. The CLI may
display a shorter prefix of this list.

One converter reuses its work memory. Serialize calls to the same
`shizc_engine` object.

## Limits and failure behavior

- Reading and output limits are 1,023 and 4,095 UTF-8 bytes respectively,
  excluding the terminator. Text fields reject malformed UTF-8, ASCII
  controls and embedded NULs.
- The binary dictionary allows up to 512 MiB, 4,000,000 records and 8,192
  POS IDs. Word costs range from −100,000 to 100,000.
- The lattice allows 131,072 nodes and 32,000,000 forward transition
  evaluations. Exceeding those limits or overflowing the best candidate's
  output buffer fails the conversion without silently truncating text.
- Alternative search stops at 131,072 states or 8,192 expansions.
  Fewer than 32 alternatives may be returned.
- The shared 50 ms monotonic deadline is checked in batches. Scheduling,
  page faults and I/O can still add wall-clock time. See the
  [timeout behavior](architecture.md#dictionary-and-search).

The loader maps a root-owned, immutable file read-only and validates it
at startup. To update a dictionary, create a separate file and replace it
with `rename`. Overwriting or truncating a live mapping can cause `SIGBUS`.
Restart the engine to load new system or personal dictionary contents.
