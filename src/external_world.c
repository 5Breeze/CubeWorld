#include "external_world.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "esp_vfs_fat_nand.h"
#include "spi_nand_flash.h"

#define WORLD_NAND_CLOCK_HZ          (40 * 1000 * 1000)
#define WORLD_NAND_IO_MODE           SPI_NAND_IO_MODE_QIO
#define WORLD_NAND_IO_MODE_NAME      "QIO"
#define WORLD_NAND_MAX_TRANSFER_SIZE (8 * 1024)
#define WORLD_NAND_ALLOCATION_UNIT   (16 * 1024)

static const char *TAG = "world_nand";
static const char *MOUNT_PATH = "/world";

static spi_device_handle_t s_spi_device;
static spi_nand_flash_device_t *s_nand_device;
static bool s_bus_owned;
static bool s_ready;

static void enable_nand_idle_pullups(void)
{
    /*
     * W25N01GV uses IO2 as WP# and IO3 as HOLD# while it is in single-I/O
     * mode.  Keep the control signals inactive during startup even on boards
     * that only have the external pull-up on CS#.
     */
    (void)gpio_pullup_en(BOARD_WORLD_FLASH_CS);
    (void)gpio_pullup_en(BOARD_WORLD_FLASH_IO2_WP);
    (void)gpio_pullup_en(BOARD_WORLD_FLASH_IO3_HD);
}

static void release_quad_data_pullups(void)
{
    /*
     * IO2 and IO3 are WP#/HOLD# only before the driver enables quad mode.
     * Once QIO is active they are high-speed data lines, so remove the
     * temporary internal pull-ups used during reset/initialisation.
     */
    (void)gpio_set_pull_mode(BOARD_WORLD_FLASH_IO2_WP, GPIO_FLOATING);
    (void)gpio_set_pull_mode(BOARD_WORLD_FLASH_IO3_HD, GPIO_FLOATING);
}

static void release_nand_resources(void)
{
    if (s_nand_device != NULL) {
        (void)spi_nand_flash_deinit_device(s_nand_device);
        s_nand_device = NULL;
    }
    if (s_spi_device != NULL) {
        (void)spi_bus_remove_device(s_spi_device);
        s_spi_device = NULL;
    }
    if (s_bus_owned) {
        (void)spi_bus_free(BOARD_WORLD_SPI_HOST);
        s_bus_owned = false;
    }
}

static bool nand_volume_is_blank(void)
{
    uint32_t page_size = 0;
    if (spi_nand_flash_get_page_size(s_nand_device, &page_size) != ESP_OK ||
        page_size == 0) {
        return false;
    }

    uint8_t *page = heap_caps_malloc(page_size,
                                     MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (page == NULL) {
        page = malloc(page_size);
    }
    if (page == NULL) {
        ESP_LOGE(TAG, "cannot allocate page buffer for blank-NAND check");
        return false;
    }

    /*
     * A FAT volume always uses logical page zero for its boot sector.  Only
     * format when the complete page is erased; a damaged or foreign
     * filesystem must remain untouched so that its data can still be recovered.
     */
    bool blank = true;
    if (spi_nand_flash_read_page(s_nand_device, page, 0) != ESP_OK) {
        blank = false;
    } else {
        for (uint32_t index = 0; index < page_size; ++index) {
            if (page[index] != 0xFFU) {
                blank = false;
                break;
            }
        }
    }
    free(page);
    return blank;
}

esp_err_t external_world_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    enable_nand_idle_pullups();

    const spi_bus_config_t bus_config = {
        .mosi_io_num = BOARD_WORLD_FLASH_IO0_MOSI,
        .miso_io_num = BOARD_WORLD_FLASH_IO1_MISO,
        .sclk_io_num = BOARD_WORLD_FLASH_CLK,
        .quadwp_io_num = BOARD_WORLD_FLASH_IO2_WP,
        .quadhd_io_num = BOARD_WORLD_FLASH_IO3_HD,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = WORLD_NAND_MAX_TRANSFER_SIZE,
    };

    esp_err_t err = spi_bus_initialize(BOARD_WORLD_SPI_HOST, &bus_config,
                                       SPI_DMA_CH_AUTO);
    if (err == ESP_OK) {
        s_bus_owned = true;
    } else if (err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }

    const uint32_t spi_flags = SPI_DEVICE_HALFDUPLEX;
    const spi_device_interface_config_t device_config = {
        .clock_speed_hz = WORLD_NAND_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = BOARD_WORLD_FLASH_CS,
        .queue_size = 10,
        .flags = spi_flags,
    };

    err = spi_bus_add_device(BOARD_WORLD_SPI_HOST, &device_config,
                             &s_spi_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
        release_nand_resources();
        return err;
    }

    spi_nand_flash_config_t nand_config = {
        .device_handle = s_spi_device,
        .io_mode = WORLD_NAND_IO_MODE,
        .flags = spi_flags,
    };

    err = spi_nand_flash_init_device(&nand_config, &s_nand_device);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "W25N01GV initialization failed: %s",
                 esp_err_to_name(err));
        release_nand_resources();
        return err;
    }

    release_quad_data_pullups();

#ifdef CONFIG_NAND_FLASH_VERIFY_WRITE
    const char *verify_status = "enabled";
#else
    const char *verify_status = "disabled";
#endif
    ESP_LOGI(TAG,
             "W25N01GV initialized: %s, %d MHz, write verify %s",
             WORLD_NAND_IO_MODE_NAME, WORLD_NAND_CLOCK_HZ / 1000000,
             verify_status);

    const esp_vfs_fat_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 8,
        .allocation_unit_size = WORLD_NAND_ALLOCATION_UNIT,
    };

    err = esp_vfs_fat_nand_mount(MOUNT_PATH, s_nand_device, &mount_config);
    if (err != ESP_OK && nand_volume_is_blank()) {
        ESP_LOGW(TAG,
                 "W25N01GV contains no FAT filesystem and is fully erased; "
                 "provisioning a new FAT volume");
        esp_vfs_fat_mount_config_t format_config = mount_config;
        format_config.format_if_mount_failed = true;
        err = esp_vfs_fat_nand_mount(MOUNT_PATH, s_nand_device,
                                     &format_config);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG,
                 "NAND FATFS mount failed: %s; non-blank volume preserved "
                 "because automatic repair is disabled",
                 esp_err_to_name(err));
        release_nand_resources();
        return err;
    }

    uint64_t total_bytes = 0;
    uint64_t free_bytes = 0;
    err = esp_vfs_fat_info(MOUNT_PATH, &total_bytes, &free_bytes);
    if (err == ESP_OK) {
        ESP_LOGI(TAG,
                 "world volume mounted at %s, total=%" PRIu64
                 " KiB, free=%" PRIu64 " KiB",
                 MOUNT_PATH, total_bytes / 1024U, free_bytes / 1024U);
    } else {
        ESP_LOGW(TAG, "mounted, but FATFS size query failed: %s",
                 esp_err_to_name(err));
    }

    s_ready = true;
    return ESP_OK;
}

bool external_world_is_ready(void)
{
    return s_ready;
}

const char *external_world_mount_path(void)
{
    return MOUNT_PATH;
}
