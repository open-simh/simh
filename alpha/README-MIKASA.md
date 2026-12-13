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

## Regression checks

Run these commands from the repository root:

```sh
BIN/alpha RegisterSanityCheck
BIN/alpha alpha/tests/500au-io-isolation.ini
BIN/alpha alpha/tests/mikasa-cpu-model.ini
BIN/alpha alpha/tests/ncr-sg-boundary.ini
python3 alpha/tests/mikasa_idle.py
```

The 500au test checks that switching models changes which hardware responds
at the Mikasa memory controller address. The NCR test checks DMA across a
scatter/gather boundary. The idle test exercises timer and interrupt wakeups.

The SRM and OpenVMS CD integration scripts in `alpha/tests/` list their
firmware and media arguments in the first comment. These scripts attach disk
and CD fixtures read-only.
