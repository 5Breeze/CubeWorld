#pragma once

#include "driver/gpio.h"
#include "driver/spi_master.h"

/* Pin mapping transcribed from the supplied schematic. */
#define BOARD_I2C_PORT              I2C_NUM_0
#define BOARD_I2C_SCL               GPIO_NUM_15
#define BOARD_I2C_SDA               GPIO_NUM_16
#define BOARD_LED_DATA              GPIO_NUM_17
#define BOARD_LIS2DW_INT1            GPIO_NUM_18
#define BOARD_BUZZER                 GPIO_NUM_8

#define BOARD_WORLD_SPI_HOST         SPI2_HOST
#define BOARD_WORLD_FLASH_CS         GPIO_NUM_10
#define BOARD_WORLD_FLASH_IO0_MOSI   GPIO_NUM_11
#define BOARD_WORLD_FLASH_CLK        GPIO_NUM_12
#define BOARD_WORLD_FLASH_IO1_MISO   GPIO_NUM_13
#define BOARD_WORLD_FLASH_IO2_WP     GPIO_NUM_14
#define BOARD_WORLD_FLASH_IO3_HD     GPIO_NUM_9

#define BOARD_STATUS_LED_COUNT        9
#define BOARD_LIS2DW_ADDRESS_PRIMARY  0x19
#define BOARD_LIS2DW_ADDRESS_ALT      0x18
