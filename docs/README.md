# shizc documentation

- [Quick start](../README.md) covers installation and activation.
- [Usage and troubleshooting](usage.md) covers keys, romaji, the user dictionary, CLI and IBus startup.
- [Architecture](architecture.md) explains composition, conversion, memory and limits.
- [Dictionary format](data-format.md) describes the source records, binary layout and search.
- [Sandbox](security.md) follows IBus discovery, connection and the limits of local isolation.
- [Dictionary maintenance](dictionary-update.md) covers optional updates and recovery.
- [Provenance](source-provenance.txt) identifies source revisions, assets and distribution notices.
- [Debian releases](release.md) covers builds, package checks, installation, upgrades and tags.
- [Change history](../CHANGELOG.md) records the changes in each release.

## Development and tests

From the source root on Debian stable amd64, install the build dependencies
once. The normal build uses the bundled data and generated tables offline.

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev python3 ibus dbus-daemon
make -j"$(nproc)"
make check
make check-sanitize
make check-desktop
make benchmark
```

`make core` builds only the CLI, dictionary compiler and dictionary.
`make check-core` runs C tests without IBus. `make check-scripts` checks
the generated tables and maintenance scripts. `make check-integration`
runs GIO, startup and IBus protocol tests. `make check` combines these three
suites. `make check-sanitize` repeats them under ASan and UBSan with leak
detection disabled.

Run `make check-corpus` separately for a longer offline test. It converts
every reading in the bundled dictionary, compares the first candidate's
cost with an independent dynamic program and checks that every list is
ordered, contains the reading and has no duplicate text.

The IBus peer test queues presses and releases in bursts, mixing romaji,
direct Unicode, cursor edits, conversion and shortcuts. It varies the
gaps between batches from zero to 50 ms. It checks replies as well as
the exact committed text. The reported batch time includes draining
multiple pending requests. To repeat a sequence, use the printed seed.

```sh
make build/test_ibus build/shizc.dat
SHIZC_TEST_SEED=20261222 build/test_ibus build/shizc.dat
```

`make check-desktop` uses a private daemon and temporary configuration.
Read its output for `SKIP` if the environment lacks a prerequisite. A skipped
run leaves real-daemon input unverified. Application and physical keyboard
tests are separate from the IBus protocol checks.

## Measurements and evidence

- [0.1.4 verification and measurements](measurements.md)
- [0.1.3 verification and historical benchmarks](verification.md)
