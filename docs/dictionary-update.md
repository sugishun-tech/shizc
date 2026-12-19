# Updating the bundled Mozc dictionary

An ordinary build, installation or conversion uses the bundled data offline.
Run the updater only to refresh the system lexicon in a source checkout.
It uses the Python 3.9+ standard library. Do not build in the same tree
during an update.

## Choosing the source

The remote default resolves `master` from [google/mozc](https://github.com/google/mozc)
once to a full commit ID. Every download uses that commit over verified
HTTPS, keeping the dictionary and matrix in sync. From the shizc source
root, the following command downloads and validates proposed data without
installing it.

```sh
python3 tools/update_mozc_dictionary.py --check-only
```

To refresh from the default revision, run `make update-dictionary`
or `python3 tools/update_mozc_dictionary.py`. To reproduce a specific
revision, supply the full ID. This command selects the bundled revision.

```sh
python3 tools/update_mozc_dictionary.py --revision 2b9916deb8204f121a91e6ddad7bf88f0567d706
```

For a local copy containing `LICENSE` and `src/`, use the offline path.

```sh
python3 tools/update_mozc_dictionary.py --source-dir /path/to/mozc
```

When available, Git supplies the commit and modification status for a local
checkout. An archive without Git metadata records an unknown revision.
The manifest records actual hashes in both cases.

## Files and checks

| Mozc source | shizc destination |
| --- | --- |
| `src/data/dictionary_oss/dictionary00.txt` through `dictionary09.txt` | `data/dictionary00.txt` through `dictionary09.txt` |
| `src/data/dictionary_oss/connection_single_column.txt` | `data/connection.txt` |
| `LICENSE` | `data/upstream/LICENSE.mozc` |
| `src/data/dictionary_oss/README.txt` | `data/upstream/README.dictionary.txt` |

`data/upstream/manifest.json` records the source, update time, SHA-256
digests, sizes, POS count and entry statistics. The digests support later
comparisons. The tool does not modify `dictionary.tsv`, the romaji tables
or C code.

The updater stages files in a temporary directory. It validates UTF-8, line
lengths, field counts, readings, surfaces, POS IDs, costs, matrix dimensions,
every cell, file sizes and download completeness. Unsupported formats or
missing files stop the update. It validates `SPELLING_CORRECTION` records
and counts them separately. The compiler excludes them.

Only after validation does the updater back up the previous data and replace
the files. It attempts to restore them after an exception or interruption.
A lock prevents concurrent updates. **After a forced stop, rerun the updater
before building.** It reads the journal and restores incomplete transactions
at startup. If recovery fails, preserve `.mozc-dictionary-update/`, correct
the underlying problem and retry. A malformed journal leaves the backup in
place for inspection.

## Verify and rebuild

Review the manifest and both upstream notices before distributing new data.
Check the [source and license record](source-provenance.txt) for any
corresponding changes.

```sh
python3 -m unittest discover -s tests -p 'test_update_mozc_dictionary.py'
make -j"$(nproc)"
make check
make deb
```

Install the rebuilt [Debian package](release.md). If it has the same
version as the installed package, use `sudo apt install --reinstall` with
the path to the new .deb. Log out and back in to reload the dictionary.

## Historical validation

On 2026-12-10 the updater retrieved all 13 files at the revision above.
The matrix was 2,672 × 2,672, with 1,281,914 eligible dictionary entries
before deduplication and 60 spelling corrections. All ten dictionary files
and the matrix matched the original supplied archive by SHA-256. This
verified the vocabulary already present.
