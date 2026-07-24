# W25N01GV integration

This package replaces the previous external SPI NOR storage path with the
Espressif SPI NAND driver and legacy NAND FatFS adapter for ESP-IDF 5.5.x.

Pinned managed components:

- espressif/spi_nand_flash 1.3.0
- espressif/spi_nand_flash_fatfs 1.1.0

Default bus settings: SPI2, QIO, half-duplex, 40 MHz, 16 KiB FAT allocation
unit. Per-write read-back verification is disabled in `sdkconfig.defaults` for
higher write throughput. GPIO14 is IO2/WP# and GPIO9 is IO3/HOLD#; both become
quad data lines after the driver enables QIO.


For data safety, `format_if_mount_failed` is disabled in this QIO profile. A
mount error stops startup instead of formatting an existing NAND volume.
