# W25N01GV integration

This package replaces the previous external SPI NOR storage path with the
Espressif SPI NAND driver and legacy NAND FatFS adapter for ESP-IDF 5.5.x.

Pinned managed components:

- espressif/spi_nand_flash 1.3.0
- espressif/spi_nand_flash_fatfs 1.1.0

Default bus settings: SPI2, SIO, half-duplex, 20 MHz, 16 KiB FAT allocation
unit. Write verification is enabled in sdkconfig.defaults for bring-up.
