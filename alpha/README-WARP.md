# Simh-Alpha_Warp

Warp adds a fast interpreter and an optional native JIT to the AlphaServer 1000 4/266 (Mikasa), DEC 3000 and experimental AlphaServer ES40 6/500 simulators.

## Running the simulator

1. Build with `make alpha`.
2. Supply the firmware, ROMs and guest disk images. Adjust the paths in the [AlphaServer example](../AS1000.ini) or the [DEC 3000 example](../DEC3000.ini). The [combined example](../example.ini) describes both machines, optional graphics and JIT settings.
3. Start the selected machine with `BIN/alpha AS1000.ini` or `BIN/alpha DEC3000.ini`.

The examples enable the JIT with `set cpu jit` after model selection. The simulator defaults to the interpreter. Native code generation supports little-endian Linux hosts running x86-64 or AArch64 (ARM64) and macOS on Apple silicon. Select `set cpu nojit` when running on a host without native JIT support. Use `show cpu jit` to check the current setting. The DEC 3000 guest clock follows host time by default. To reproduce instruction-based timing, run `ALPHA_M300X_FIXED=1 BIN/alpha DEC3000.ini`.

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
across pages return to the interpreter. Linux must allow generated
pages to switch from writable to executable. On macOS, the JIT uses
`MAP_JIT` and switches write access on the translating thread.

On both hosts, ES40, AlphaServer 1000 and DEC 3000 use the same
inline RAM lookup for ordinary loads and stores. The AlphaServer 1000
and DEC 3000 also update the data mini TLB and its replacement pointer.
A Mikasa store needs a page where the platform allows direct writes.
Locked accesses, translation misses and device addresses use the
checked CPU paths.

Run these tests with `JIT` and repeat with `CACHE` to compare execution modes.

```sh
BIN/alpha alpha/tests/jit-integer.ini JIT
BIN/alpha alpha/tests/es40-jit-ram.ini JIT
BIN/alpha alpha/tests/es40-cache.ini JIT
BIN/alpha alpha/tests/legacy-jit-loads.ini dec3000-m300x JIT
BIN/alpha alpha/tests/legacy-jit-pal.ini JIT
```

On x86-64, consecutive RAM accesses can share a page translation.
A loop can reuse its initial instruction checks until a store or an
event requires another check. Each iteration still checks the event
budget.

On the AlphaServer 1000 and DEC 3000, cached page transfers replay the
instruction TLB replacement decision using the current victim. A mode
change retains cached RAM accesses only when the page permissions still
allow them. A change to the data TLB mapping invalidates the cached rows.

The AlphaServer 1000 translates hot PALcode loops on a single page.
The DEC 3000 also translates straight-line PALcode, including transfers
to and from PAL temporary registers. Combined processor-register writes,
PAL returns and device accesses still use the CPU handlers.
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

For OpenVMS, OSF/1, Digital UNIX and Tru64 UNIX, add `SET CPU IDLE`
to let the host sleep when the kernel polls a recognized idle loop.
This works with the interpreter, cache and JIT. Use `SHOW CLOCKS` to check
accumulated idle time. `SET CPU NOIDLE` disables sleeping.

For Tru64 UNIX, add `SET ES40 RTC=OSF` before booting. This supplies UTC
and counts years from 1952. The default `SET ES40 RTC=LOCAL` uses local
time with a two-digit calendar year. Use COM1 for the host console. COM2
emulates a disconnected serial port with its own interrupt and loopback.

### ES40 firmware

Use your own AlphaServer ES40 SRM update. A build with zlib reads the
original Clipper LFU file directly, including the V7.3-1 update tested here.
The loader expands the WimC record into guest RAM at boot. It leaves the
firmware file unchanged and writes no intermediate image.

```text
set es40 rom=clsrmrom.exe
attach -e dka0 system.img
boot cpu
```

Replace `system.img` with a writable copy of an installed system disk.
At the SRM prompt, use `boot dka0`.

Both image formats start after the board's SROM initialization. The simulator
supplies the CPU and chipset status, 4 MB backup cache size, power-on time
and TIG completion state in dual-port RAM. It does not execute the board
SROM or program the TIG from flash. With `SET ES40 FLASH=filename`, the
simulator exposes the supplied 2 MiB raw flash read-only and leaves the
SROM and TIG validity flags unset because it cannot verify those images.
Use `SET ES40 NOFLASH` to return to direct SRM startup without a flash file.

For firmware update tests, use `SET ES40 FLASHRW=filename` with a disposable
copy. This creates a 2 MiB erased flash if the file is absent. Existing
files must be exactly 2 MiB. Guest programming and erase commands change
the file in place, including the SRM environment sector. Both raw flash
modes are mutually exclusive with `SET ES40 NVRAM`. The processor still
starts from the image selected by `SET ES40 ROM`.

Existing `set es40 rom=clsrmrom.decompressed.rom` commands still work,
including on builds without zlib. The decompressed format contains the
little-endian PC and PAL base followed by 2 MiB of RAM.

### Floppy distribution media

On the AlphaServer 1000 and ES40, use `ATTACH -R DVA0 drivers.img` for a
raw 1,474,560-byte floppy image. Drive A supports reads through the data
port or ISA DMA channel 2. Media are always write protected. To change
disks at a driver prompt, stop the simulator with Ctrl-E, use `DETACH DVA0`,
attach the next image and enter `CONTINUE`.

### ES40 console settings

Use `SET ES40 NVRAM=es40.nvr` before `BOOT CPU` to load or create a file
for the SRM environment sector and RMC FRU EEPROMs. Give each machine
its own file. Without a file, these settings last until the simulator exits.
`SHOW ES40 NVRAM` reports the current mode. `SET ES40 NONVRAM` closes
the file and keeps the current settings in memory. Raw `FLASH` and
file-backed `NVRAM` are mutually exclusive.

With an installed disk attached as DKA0, use the SRM console to save
the default boot device and verify it after restarting SIMH.

```text
P00>>> set bootdef_dev dka0
P00>>> show bootdef_dev
P00>>> boot
```

Set `sys_serial_num` at the SRM prompt to assign your system's identifier.
The environment file is separate from the firmware and disk images.

### Optional ES40 peripherals

Use `SET ES40 TGA` before `BOOT CPU` to install a DEC ZLXp-E1
(DECchip 21030) on PCI hose 0, slot 3, with PS/2 keyboard and mouse.
The default is `SET ES40 NOTGA`. Local graphics require a video-enabled
SIMH build. The SRM console remains serial. The board starts in
1024 x 768 packed 8-bit mode with 2 MB of video memory. It does not
run a graphics option ROM or emulate the 24-bit boards.

On Tru64 UNIX, install X11 and CDE. If the installed kernel lacks the
TGA driver, boot the generic kernel with `boot dka0 -file genvmunix -fl a`,
check for `tga0` and rebuild the system kernel with `doconfig -m -s`.
Save the original kernel before installing the new one as `/vmunix`.
After a normal reboot, Xdec drives the SIMH window. Click inside the
window to capture input. Right Ctrl and Right Shift release it.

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
