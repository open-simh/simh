# Simh-Alpha_Warp

Warp adds a fast interpreter and an optional native JIT to the AlphaServer 1000 4/266 (Mikasa), DEC 3000 and experimental AlphaServer ES40 6/500 simulators.

## Running the simulator

1. Build with `make alpha`.
2. Supply the firmware, ROMs and guest disk images. Adjust the paths in the [AlphaServer example](../AS1000.ini) or the [DEC 3000 example](../DEC3000.ini). The [combined example](../example.ini) describes both machines, optional graphics and JIT settings.
3. Start the selected machine with `BIN/alpha AS1000.ini` or `BIN/alpha DEC3000.ini`.

The examples enable the JIT with `set cpu jit` after model selection. The simulator defaults to the interpreter. Native code generation supports little-endian Linux hosts running x86-64 or AArch64 (ARM64). Select `set cpu nojit` when running on a host without native JIT support. Use `show cpu jit` to check the current setting. The DEC 3000 guest clock follows host time by default. To reproduce instruction-based timing, run `ALPHA_M300X_FIXED=1 BIN/alpha DEC3000.ini`.

For x86-64 ES40 experiments, `ALPHA_JIT_FLAGS=7 BIN/alpha` enables
mixed-width RAM groups when the JIT is active. The default mask is 3
(inline loads and stores). Bit 2 allows consecutive LDL and LDQ loads
or STL and STQ stores to share a checked translation on one page.
Measure your workload before enabling it. DCL benchmarks showed no
consistent benefit.

On AArch64, translated blocks can chain across instruction pages after
the CPU validates the target mapping. Every block checks the event
budget and verifies the live instruction words. After a store, the JIT
rechecks the next instructions before executing them. PALcode transfers
across pages return to the interpreter. The host must allow generated
pages to switch from writable to executable.

For ES40, ordinary loads and stores can reuse verified RAM mappings.
Locked accesses, translation misses and device addresses use the checked
CPU paths. To compare with the interpreter, run each test with `JIT` and
then repeat with `CACHE`.

```sh
BIN/alpha alpha/tests/jit-integer.ini JIT
BIN/alpha alpha/tests/es40-jit-ram.ini JIT
BIN/alpha alpha/tests/es40-cache.ini JIT
```

On x86-64, the AlphaServer 1000 4/266 and DEC 3000 JIT can resume translated blocks
after an event and chain blocks across instruction pages. Consecutive RAM
accesses can share a page translation. Inline Mikasa stores still require
the page to pass the platform's store checks.

On these models, the JIT also translates repeatedly taken PALcode
loops that fit on one instruction page and use supported operations. These
include common integer instructions, simple physical RAM loads, and unlocked
physical RAM stores on DEC 3000. Processor-register operations, PAL returns,
and accesses to device space use the existing interpreter.
Use `SET CPU JIT=NOPAL` to disable PALcode translation and
`SET CPU JIT=PAL` to re-enable it.

## AlphaServer ES40

Select the processor before enabling acceleration. Add these commands before
the firmware and disk setup in your SIMH command file.

```text
set cpu es40
set cpu 512m
set cpu jit
```

JIT enables the decoded instruction cache automatically. Use `SET CPU NOJIT`
to keep the cache alone or `SET CPU CACHE=DISABLE` to turn both off.
`SHOW CPU JIT` reports the number of blocks and instructions compiled.
Breakpoints, instruction history and debug output suspend accelerated execution.

### Optional ES40 peripherals

Use `SET ES40 DE500` before `BOOT CPU` to install a DE500-BA on PCI
hose 1, slot 4. Attach the `TULIP` device to a host network backend.
For example, the following attaches an isolated UDP link with a peer
listening locally on port 19010.

```text
set es40 de500
attach tulip udp:19009:127.0.0.1:19010
```

SRM lists the adapter as `ewa0`. OpenVMS identifies it as `EWA0:`;
the adapter supports 10BASE-T and 100BASE-TX. SIMH models an attached
backend as a 10/100 link partner for autonegotiation. The selected
media describes the guest link. Actual throughput depends on the
simulator and the host backend. `SET ES40 NODE500` removes the adapter.
The adapter starts disabled.

On OpenVMS, select and check the link mode with LANCP.

```text
$ MCR LANCP SET DEVICE EWA0 /SPEED=AUTONEGOTIATE
$ MCR LANCP SHOW DEVICE EWA0 /CHARACTERISTICS
```

Use `/SPEED=100/FULL_DUPLEX` to select 100BASE-TX full duplex explicitly.

`SET WSS ENABLED` exposes the optional AD1848-compatible playback
codec at ISA ports 0x604–0x60b. The ES40 routes WSS DMA through
PCI hose 0 and the interrupt through the cascaded ISA PICs. SDL2 audio
is required for host playback. The direct playback diagnostic in
`alpha/tools/wssplay.c` works from OpenVMS Alpha V7.3. To build it for
ES40, use a C compiler that supports EV56 or later instructions.

```text
$ CC/ARCHITECTURE=EV56/DEFINE=WSSPLAY_ES40 WSSPLAY.C
$ LINK/NOUSERLIBRARY WSSPLAY.OBJ
$ SET PROCESS/PRIVILEGE=PFNMAP
$ WSSPLAY :== $SYS$DISK:[]WSSPLAY.EXE
$ WSSPLAY SAMPLE.AU
```

The diagnostic needs exclusive access to the codec. Supply an 8 kHz µ-law
AU file as shown above. The default input for older OpenVMS installations
is `SYS$EXAMPLES:SOUND_SAMPLE.SND`. On OpenVMS V7.3 the diagnostic played
the 8 kHz test clip without gaps in the SDL2 capture.
Native MMOV driver initialization and application playback still need
validation with the Multimedia Services kit and its runtime license.

```sh
python3 alpha/tests/es40_tulip.py
python3 alpha/tests/mikasa_wss.py --es40
```

### EV6 validation

The EV6 translator checks the current address space and access rights before
mapping a RAM page. The JIT can also execute supported EV6 PAL instructions.
Unsupported instructions, device accesses and faults use the interpreter.
To compare execution modes on a supported host, run the same regression in
each mode.

```sh
BIN/alpha alpha/tests/es40-cache.ini PLAIN
BIN/alpha alpha/tests/es40-cache.ini CACHE
BIN/alpha alpha/tests/es40-cache.ini JIT
```

## Performance

On an AMD Ryzen 7 5700G with GCC 13.3 and OpenVMS V7.3, the Warp author reported roughly 11 times the original Mikasa throughput in the VUPSX DCL loop (about 8,100–8,750 iterations/s versus 718). On the DEC 3000, the author measured 2,865 iterations/s in VUPSX.COM and 23 VUPS in VUPS.COM.

## GCC profile-guided builds

From a clean checkout, `make alpha` builds without a profile. With GCC, it
can use a compatible local profile in `pgo-profile/`. Use `make alpha PGO=0`
to skip local profiles. To generate a profile, run these steps from the
repository root:

1. Run `./build-alpha-pgo.sh gen` to build an instrumented `BIN/alpha`.
2. Run a representative guest workload and exit SIMH normally to write the counters.
3. Run `./build-alpha-pgo.sh` to rebuild using the generated profile.

The generation step moves the previous profile to `pgo-profile.old/`. Keep
profiles produced by local test runs in the working copy.

## Credits

Robert M. Supnik and the Open SIMH contributors developed the SIMH Alpha
simulator. The Museo Interattivo di Archeologia Informatica (MIAI) in Rende
and the Museo dell’Informatica Funzionante (MusIF) in Palazzolo Acreide
contributed the Alpha simulator improvements.
[About the museums](https://miai.musif.eu/chi-siamo/)
