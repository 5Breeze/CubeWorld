# W25N01GV QIO 40 MHz profile

The external W25N01GV is configured as follows:

- SPI host: `SPI2_HOST`
- Clock: 40 MHz
- Transfer mode: half-duplex
- NAND I/O mode: QIO
- IO0: GPIO11
- IO1: GPIO13
- IO2: GPIO14
- IO3: GPIO9
- CS#: GPIO10
- Per-write read-back verification: disabled
- Automatic format of existing or damaged volumes: disabled
- Automatic first-boot provisioning of a fully erased NAND: enabled

The firmware temporarily enables internal pull-ups on IO2/WP# and IO3/HOLD#
during reset and device initialisation. After the NAND driver enables quad mode,
the pull-ups are removed because those pins become QIO data lines.

After changing `sdkconfig.defaults`, delete both the generated SDK configuration
and the PlatformIO build directory before rebuilding:

```powershell
Remove-Item .\sdkconfig.esp32s3_n16r8 -Force -ErrorAction SilentlyContinue
Remove-Item .\.pio -Recurse -Force -ErrorAction SilentlyContinue
pio run
```

Expected boot log:

```text
world_nand: W25N01GV initialized: QIO, 40 MHz, write verify disabled
```

A mount failure does not format an existing volume in this profile. The
firmware formats only after logical page zero has been read successfully and is
entirely `0xFF`, which confirms that the NAND has never contained a FAT boot
sector. A damaged or foreign filesystem is preserved for recovery.
