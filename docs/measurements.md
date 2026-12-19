# shizc 0.1.4 verification, 2026-12-19

The comparison starts from a fresh Git clone of `sugishun-tech/shizc`.
The remote default branch was `main`, at
`fd9881204e2f51789c2b31655793379f434419ef`. The header, changelog,
CLI and NOTICE identified 0.1.3. The component XML still said 0.1.2.
No remote tags were advertised. The fixes keep the dictionary format and
key bindings compatible, so this is a patch release.

## What changed in daily use

- At the byte limit, deleting the `y` in `ny` followed by 340 copies of
  `ka` and a final `1` expanded the composition past 1,023 bytes. Further
  edits could fail. The new session rejects that edit before replacing
  text. Backspace and subsequent editing still work.
- Moving the cursor could change `wwっわ` into `っwっわ`. Navigating
  through `shi` then using F10 yielded `si`. The session now preserves
  the visible reading and the original spelling until the next edit.
  F9/F10 followed by Space retains temporary ASCII such as `Google`.
- After FocusOut or Disable, a late keystroke could create a new preedit.
  The adapter ignores late key and panel events. Overlapping Shift keys
  no longer count as a tap. Escape and preview changes clear old candidates.
- With `A1, B2, C3, A1, D4` registered for one reading, the old search
  could return `A1, D4, C3, B2`. The new result is `A1, B2, C3, D4`.
  Whole-reading matching and duplicate removal still apply. A new test
  loads the actual XDG path and checks `した` and `けした`.

## Conversion accuracy

The fixed evaluation set in `tests/fixtures/readings.tsv`
has 40 synthetic readings and one intended surface each. It is separate
from the benchmark cases. We used no personal dictionary and did not
tune weights on the examples. The two CLI runs returned identical text,
ordering and costs for all 1,263 candidates. Both scored 38/40 at rank
one and 40/40 within the first ten and within 32. For `あさごはん`,
`朝ごはん` preceded the reference `朝ご飯` at rank two. For `かんじへんかん`,
`感じ変換` came first and `漢字変換` third. This small test cannot predict
general Japanese conversion accuracy.

```sh
python3 tools/evaluate.py build/shizc build/shizc.dat
```

An independent enumerator covered all 780 length 1–4 readings over
`あいうえお` on the tiny fixture. It checked Viterbi and bounded alternatives
against unique surface costs, including unknowns, ties and negative edges.
An extra differential run compared all candidates on 1,024 random strings
(Python seed 12345, 1–24 characters) and 160 repeated phrases. No differences
were found. The source lexicons, matrix, manifest, notices and two TSVs
were unchanged. Both compilers produced the same 75,838,344-byte dictionary,
SHA-256 `f74c9611cc679080496b019a315f1c0a3b383bbabf3b48553e500aaf6302437e`.

## Native measurements

Debian 13.7 amd64, AMD EPYC 9V74, Linux 6.18.64, GCC 14.2.0-19,
binutils 2.44, glibc 2.41, Make 4.4.1, dpkg-deb 1.22.22 and Python
3.12.16. The signed Debian stable index identified trixie 13.8.
The native build used staged trixie IBus 1.5.32-2 and GLib 2.84.4-3~deb13u5.
Both builds used the Makefile C17 defaults, `-O3 -g -flto`, PIE and
hardening. Each ran on logical CPU 4. The host was shared.

The table gives medians of five runs per version, with the starting
version alternating each round. The maximum column in the second table
is the largest observation across all five runs. See the
[per-run values, counts and checksums](measurements-0.1.4.json).
The benchmarks exclude the desktop and rendering.

| Measurement | 0.1.3 | 0.1.4 |
| --- | ---: | ---: |
| Mean time per key, 232,000 keys per run (µs) | 0.935 | 0.108 |
| Type nihongo and commit, 10,000 iterations (µs) | 2.485 | 0.883 |
| Full session reset, 10,000 iterations (µs) | 1.467 | 1.517 |
| Open, validate and index the dictionary (ms) | 158.620 | 152.343 |
| Mean conversion time, 12 readings × 1,000 (µs) | 78.204 | 69.513 |
| Peak RSS of the latency benchmark (KiB) | 75,936 | 75,808 |
| Bytes per session | 141,816 | 142,864 |

All times below are in microseconds. Each cell lists 0.1.3 → 0.1.4.

| Workload per run | p50 | p95 | p99 | Maximum |
| --- | ---: | ---: | ---: | ---: |
| Mixed conversions, 12,000 | 60.35 → 56.11 | 141.65 → 117.89 | 283.05 → 185.79 | 45,906 → 3,838 |
| Appends, 100 lines × 336 keys | 2.073 → 0.090 | 3.866 → 0.130 | 4.887 → 0.140 | 2,160 → 214 |
| Next page, 10,000 | 0.040 → 0.041 | 0.050 → 0.050 | 0.060 → 0.051 | 98 → 242 |
| Repeated にほんご, 2,000 | 9.34 → 8.87 | 16.67 → 13.02 | 54.51 → 74.18 | 1,198 → 14,744 |
| 96 kana, 200 | 195.01 → 177.50 | 264.12 → 314.15 | 406.09 → 506.85 | 891 → 1,645 |

The append path reuses completed input. Reset touches an additional
1,048 bytes. Packed heap priorities and shorter path records reduce
the maximum combined A* buffers from 3.5 to 2 MiB on amd64. An earlier
experiment that only removed the redundant suffix cost had mixed timings.
The direct priority comparison retained insertion order and reduced
indirection. Its memory bound is separate from process RSS.

The long and repeated lookup tails regressed in the first series. In
12 additional alternating runs of `bench_latency` alone, median p99
changed from 431.35 to 354.82 µs for long input and 37.76 to 36.23 µs for
repeated input. The direction was inconsistent, so no reliable improvement
is claimed for those tails. Wall time includes scheduling interruptions.
Clock overhead matters especially for individual page changes.

For seven alternating CLI trials per version, a private copy of the
dictionary was synced and evicted with `posix_fadvise(POSIX_FADV_DONTNEED)`.
`mincore` reported zero resident pages before each cold run. We timed
`build/shizc --dictionary FILE --limit 1 --romaji nihongo` through exit
with Python `perf_counter_ns`, followed by the same command again.
Median cold time was 184.163 → 184.992 ms. Immediate repeats took
172.804 → 168.875 ms. This measures dictionary page-cache state only.
Storage caches and the executable were not flushed.

To repeat the main comparison from a checkout containing the base commit,
build an exported copy using the same three benchmark drivers. The extra
trials use the same CPU and alternate the order for 12 pairs.

```sh
old=$(mktemp -d)
git archive fd9881204e2f51789c2b31655793379f434419ef | tar -x -C "$old"
cp Makefile "$old/"
cp tools/bench_latency.c "$old/tools/"
for dir in "$old" .; do
    make -C "$dir" core build/bench build/bench_input build/bench_latency
done
for i in 1 2 3 4 5; do
    if [ $((i % 2)) = 1 ]; then set -- "$old" .; else set -- . "$old"; fi
    for dir do taskset -c 4 make -s -C "$dir" benchmark; done
done
for i in $(seq 1 12); do
    if [ $((i % 2)) = 1 ]; then set -- "$old" .; else set -- . "$old"; fi
    for dir do taskset -c 4 "$dir/build/bench_latency" build/shizc.dat; done
done
```

## Regression and package checks

Both versions passed `make check` and `make check-sanitize`. The latter
uses ASan and UBSan with leak detection disabled. The 0.1.4 run included

- 102,768 differential romaji cases, 322 rules and both generator checks
- 200,000 input transforms, 25,000 session transitions, 37,453 editing
  strings and 32,768 cached versus full-render events
- 367,187 engine checks, 509 dictionary compiler checks, 185 CLI checks,
  20 updater tests, three release test groups and 47 address cases
- two simultaneous engine instances, a five-second authentication stall,
  connection loss, actual GDBus messages and 1,250 stress commits
- 6,152 preedit signals, 1,259 commits and 761 lookup updates in the full
  peer test, with 464 KiB live ASan allocations before and after stress

Seeds were `0x7368697a63` for the Python romaji model, `0xa19fbb02` for
input, `0x79292fe2` for sessions, `0x39d40b7a` for cached rendering
and `0xa3874a29` for engine tests. GCC `-fanalyzer` emitted no diagnostics
for the seven runtime translation units, dictc and the latency driver.

The native host denied new AF_UNIX sockets. Its sandbox tests passed
11 checks and skipped one. The real-daemon target skipped at preflight.
The separate VM passed all 12 sandbox checks and the real-daemon target.
Both CLI and engine reported 0.1.4. Local checks covered `make deb`,
metadata, modes, installed files, licenses and the user dictionary.
Actionlint 1.7.7, ShellCheck 0.10.0 and stubbed GitHub CLI checks covered
the workflow, tag validation, previous packages, checksum errors, moved
tags and existing releases. The hosted jobs, live GitHub publication,
the owner's LXDE desktop and physical hardware remain untested.

## Disposable desktop VM

QEMU 10.0.13 TCG booted Debian's 6.12.117+deb13-cloud-amd64 kernel with
a disposable initramfs, no network card, shared host mount or existing
profile. Most userland packages came from the verified Debian stable
trixie 13.8 index. Some supporting runtime libraries were copied from
the trixie host. IBus 1.5.32-2, GLib 2.84.4-3~deb13u5,
D-Bus 1.16.2-2, GTK 3.24.49-3, Xvfb 2:21.1.16-1.3+deb13u4 and Firefox
ESR 153.5.1esr-1~deb13u1 were used. The VM used the production binaries from a
0.1.4 package built before the final verification notes were added.
The desktop ran as uid 1000. A separate smoke test also ran as root.

The real daemon activated shizc through the installed component XML
after fresh installation and after upgrade. GTK3 accepted `日本語`
on both the Japanese and US maps. Keycode 49 toggled on the Japanese
map and produced a grave accent on the US map. The engine exited after
daemon loss, and reselection after restart restored Japanese input.
The password, PIN and refocus check passed. The offline Firefox ESR
field received exactly `日本語`. No personal text was used.

The VM launch configuration was

```sh
timeout -k 1s 190s qemu-system-x86_64 -accel tcg -smp 2 -cpu max -m 1800 \
  -nodefaults -display none -monitor none -serial stdio -nic none -nographic \
  -no-reboot -L "$QEMU_DATA" -bios "$SEABIOS" -kernel "$KERNEL" \
  -initrd "$INITRD" -append "console=ttyS0 quiet panic=1 random.trust_cpu=on"
```

The VM reused native amd64 test executables. To avoid rebuilding them,
the following Make invocation marked the three input artifacts as old.
The standalone script was also invoked directly to ensure a missing
prerequisite could not silently skip the run.

```sh
build/test_sandbox
build/test_startup build/shizc.dat
xvfb-run -a make BUILD=build -o build/test_real_ibus -o build/ibus-engine-shizc -o build/shizc.dat check-desktop
sh tests/test_desktop.sh build/test_real_ibus build/ibus-engine-shizc build/shizc.dat
SHIZC_TEST_COMPONENT=/usr/share/ibus/component/shizc.xml \
  sh tests/test_desktop.sh build/test_real_ibus /usr/libexec/ibus-engine-shizc /usr/share/shizc/shizc.dat
```

The last command was run after fresh installation and after upgrade. The
minimal initramfs had the actual runtime libraries extracted without a
complete package database. Each package was installed using
`dpkg --force-depends -i` only in that fixture. Fresh install followed by
`dpkg --purge shizc` was tested independently from the 0.1.3 → 0.1.4
upgrade followed by `dpkg --remove shizc` and `dpkg --purge shizc`. The
synthetic `した` → `↓` dictionary was checked by SHA-256, including
after removal. A separate `apt-get -s --no-install-recommends install ./shizc_0.1.4_amd64.deb`
used empty status and a verified Debian stable amd64 package index.
It resolved 182 dependencies plus shizc. Actual APT installation on a
clean stable image remains a release job check.

Each interactive test used a fresh profile and a private D-Bus session.
Inside the session, the GTK and Firefox input checks used

```sh
export DISPLAY=:99 GTK_IM_MODULE=ibus GDK_BACKEND=x11 GSETTINGS_BACKEND=memory
export IBUS_COMPONENT_PATH=/usr/share/ibus/component IBUS_ADDRESS_FILE="$HOME/address"
export XDG_RUNTIME_DIR="$HOME/run"
mkdir -p -m700 "$XDG_RUNTIME_DIR"
Xvfb :99 -screen 0 800x600x24 -nolisten tcp -noreset &
ibus-daemon --single --emoji-extension=disable --cache=none --timeout=5000 --verbose \
    --address="unix:path=$XDG_RUNTIME_DIR/ibus.sock" &
buspid=$!
sleep 1
ibus engine shizc || echo 'Check the selected engine'
test "$(ibus engine)" = shizc
setxkbmap jp  # repeated with us
# With a synthetic GTK3 GtkEntry focused
xdotool key --delay 125 n i h o n g o space Return
```

In this minimal daemon the selector exited with status 1. The query
showed shizc and the exact text was checked in the target widget.
An XTest harness sent physical X11 keycode 49 before and after x on
the Japanese map and once followed by Enter on the US map. Another
case killed the private daemon with `kill -KILL "$buspid"`, checked the
old engine had exited, restarted the daemon, selected shizc and tested
input again. A separate local HTML input set its title to a pass marker
only for the expected text. It ran in Firefox ESR under
`firefox-esr --no-remote --profile "$HOME/profile" file:///test.html`
using `xdotool key --delay 240 n i h o n g o space Return`.

Idle CPU was sampled after the same US GTK3 input and exit in each
version, with no user dictionary. The command checked the PID start
time and sampled process CPU fields three seconds apart.

```sh
pid=$(pgrep -P "$buspid" -f '/usr/libexec/ibus-engine-shizc')
sleep 1
getconf CLK_TCK
for i in 0 1 2 3; do
  if [ "$i" != 0 ]; then sleep 3; fi
  awk '{print $14, $15, $22}' /proc/"$pid"/stat
  awk '/^VmRSS:|^VmHWM:/{print $0}' /proc/"$pid"/status
done
```

This is a lightweight test of desktop integration and package file
handling. VM timing is separate from the native performance comparison.

For the final GTK focus check, four vertically arranged `GtkEntry`
widgets included a hidden password and a hidden PIN field. After a
normal entry received `n i h o n g o space Escape Escape Tab`, the
second received `k a Tab`, the third `3 4 Tab`, the fourth
`n i h o n g o space Return`. The test compared all four widgets against
the synthetic expected values (empty, `ka`, `34`, `日本語`). Key delay was
130 ms, with 400 ms between fields.

Both versions recorded zero additional process CPU ticks over the three
idle intervals (100 Hz). The old and new samples each came from a single
engine after one US-layout GtkEntry conversion and no user dictionary.
All four old readings were 91 user ticks, 9 system ticks, and 80,848 KiB
RSS/high-water mark. The four new readings were 107 user ticks, 14 system
ticks and 80,880 KiB. The CPU values accrued before the idle measurement
are not a comparison of startup times. An additional 0.1.4 sample with the
synthetic user entry after upgrade gave 82+11 ticks and 80,912 KiB at
all four points.
