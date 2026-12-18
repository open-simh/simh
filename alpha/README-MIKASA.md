# AlphaServer 1000

Build with `make alpha`, then run `BIN/alpha`. The simulator starts with the
AlphaStation 500au selected. Select an AlphaServer 1000 model before booting
its firmware.

| SIMH command | Processor |
| --- | --- |
| `SET CPU ALPHASERVER1000-4/200` | 21064, 200 MHz |
| `SET CPU ALPHASERVER1000-4/233` | 21064A, 233 MHz |
| `SET CPU ALPHASERVER1000-4/266` | 21064A, 266 MHz |

The `MIKASA-4/200`, `MIKASA-4/233`, and `MIKASA-4/266` selectors are
aliases for the same models. `SET CPU MIKASA` selects the 4/266. Use
`SET MIKASA` for platform settings such as firmware and NVRAM.

## Boot an installed system

Use your own AlphaServer 1000 SRM firmware. To extract the SRM payload from
a DEC LFU firmware image, run:

```sh
python3 alpha/tools/extract-lfu-rom.py mksrmrom.exe mksrmrom.payload.bin
```

The following SIMH commands start a 4/266 with an existing writable system
disk. Supply local filenames for the firmware, NVRAM and disk. Use a copy
of the system disk when testing a historical installation.

```
set mikasa referenceboot
set cpu alphaserver1000-4/266
set cpu 1g
set cpu conhalt
set cpu idle
dep mikasa sccscale 2048
set mikasa rompayload=mksrmrom.payload.bin
set mikasa nvram=system.rtc
set mikasa eisanvram=system.eisa
attach -e dka0 system.img
boot cpu
```

At the SRM prompt (`>>>`), save the default boot device with
`SET BOOTDEF_DEV DKA0`. Enter `SHOW BOOTDEF_DEV` to check the setting, then
enter `BOOT` to start from that device. Reuse the same EISA NVRAM file
between sessions to retain the setting. The separate `system.rtc` file
stores RTC and CMOS state.

Additional targets are DKA100 through DKA600 in steps of 100. ID 7 is
reserved for the controller. For example, `ATTACH -R DKA600 archive.img`
attaches an existing image read-only at target 6.

## OpenVMS installation media

Set DKA100 to an RRD42 CD-ROM and attach the installation image read-only
before `BOOT CPU`. At SRM enter `BOOT DKA100`. The installer can initialize
DKA0, so use a separate target disk. To launch the scripted V7.3 setup:

```sh
BIN/alpha alpha/mikasa-v73-install.ini install.iso target.img mksrmrom.payload.bin
```

Use paths without spaces for the target disk and SRM payload. The script keeps
the RTC/NVRAM image alongside the target as `target.img.rtc`.

## Digital UNIX installation media

For Digital UNIX V4.0D, use the 4/266 setup above with a separate target
disk and fresh NVRAM files. Replace `SET CPU 1G` with the following commands
before booting SRM.

```
set cpu 128m
set mikasa srmbanks=full
set dka100 rrd42
attach -r dka100 du40d.iso
```

The full bank map lets SRM place its page tables above the kernel load
area. At the `>>>` prompt enter `BOOT DKA100 -FI VMUNIX -FL A`. Press
Return at the pager to see the installation menu.

To check the installer shell automatically with both drives read-only, run

```sh
BIN/alpha alpha/tests/mikasa-du40d.ini du40d.iso blank.img mksrmrom.payload.bin
```

## Optional ISA audio

Place `SET WSS ENABLED` before `SET MIKASA EISANVRAM=system-audio.eisa`
and `BOOT CPU`. Use a new EISA NVRAM file to provision the ISA sound
option in slot 1. Its WSS ports start at 0x604 and its IRQ is 9. SIMH
preserves configurations already saved in existing EISA NVRAM files.
The host build needs SDL2 audio for playback.

`alpha/tools/wssplay.c` exercises the codec directly on OpenVMS Alpha.
Compile and link it on the guest, enable PFNMAP for the diagnostic, and
run it from an authorized account:

```text
$ CC WSSPLAY.C
$ LINK/NOUSERLIBRARY WSSPLAY.OBJ
$ SET PROCESS/PRIVILEGE=PFNMAP
$ RUN WSSPLAY
```

By default the diagnostic plays `SYS$EXAMPLES:SOUND_SAMPLE.SND`. The WSS
device currently provides playback. On OpenVMS V6.2, direct
playback works and `AUA0:` remains offline after attaching the system
driver. The DECwindows DECsound shipped with that installation expects
the earlier DEC 3000 audio interface.

## Regression checks

Run these commands from the repository root:

```sh
BIN/alpha RegisterSanityCheck
BIN/alpha alpha/tests/500au-io-isolation.ini
BIN/alpha alpha/tests/mikasa-cpu-model.ini
BIN/alpha alpha/tests/ncr-sg-boundary.ini
python3 alpha/tests/mikasa_idle.py
python3 alpha/tests/mikasa_eisanvram.py
python3 alpha/tests/mikasa_wss.py
```

The 500au test checks that switching models changes which hardware responds
at the Mikasa memory controller address. The NCR test checks DMA across a
scatter/gather boundary. The idle test exercises timer and interrupt wakeups.

The SRM, Digital UNIX and OpenVMS integration scripts in `alpha/tests/` list their
firmware and media arguments in the first comment. These scripts attach disk
and CD fixtures read-only.
