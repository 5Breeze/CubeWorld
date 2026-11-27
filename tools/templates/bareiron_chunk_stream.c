#include "bareiron_chunk_stream.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "tools.h"

#define CHUNK_STREAM_PREFERRED_BYTES (32U * 1024U)
#define CHUNK_STREAM_MINIMUM_BYTES   (8U * 1024U)

static const char *TAG = "chunk_tx";
static uint8_t *s_buffer;
static size_t s_capacity;
static size_t s_used;
static int s_client_fd = -1;
static int s_locked_client_fd = -1;
static bool s_active;
static bool s_flushing;
static bool s_logged;
static SemaphoreHandle_t s_chunk_lock;

static bool ensure_lock(void)
{
    if (s_chunk_lock != NULL) {
        return true;
    }
    s_chunk_lock = xSemaphoreCreateMutex();
    if (s_chunk_lock == NULL) {
        ESP_LOGE(TAG, "failed to allocate chunk serialization mutex");
        return false;
    }
    return true;
}

static bool allocate_buffer(void)
{
    if (s_buffer != NULL) {
        return true;
    }

    static const size_t candidates[] = {
        32U * 1024U,
        16U * 1024U,
        8U * 1024U,
    };

    for (unsigned i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        s_buffer = heap_caps_malloc(candidates[i],
                                    MALLOC_CAP_INTERNAL |
                                        MALLOC_CAP_DMA |
                                        MALLOC_CAP_8BIT);
        if (s_buffer != NULL) {
            s_capacity = candidates[i];
            break;
        }
    }

    if (s_buffer == NULL) {
        s_buffer = heap_caps_malloc(CHUNK_STREAM_PREFERRED_BYTES,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_buffer != NULL) {
            s_capacity = CHUNK_STREAM_PREFERRED_BYTES;
        }
    }

    if (s_buffer == NULL) {
        s_buffer = malloc(CHUNK_STREAM_MINIMUM_BYTES);
        if (s_buffer != NULL) {
            s_capacity = CHUNK_STREAM_MINIMUM_BYTES;
        }
    }

    if (s_buffer != NULL && !s_logged) {
        ESP_LOGI(TAG, "aggregated chunk TCP buffer: %u bytes",
                 (unsigned)s_capacity);
        s_logged = true;
    }
    return s_buffer != NULL;
}

bool bareiron_chunk_stream_begin(int client_fd)
{
    if (!ensure_lock()) {
        return false;
    }

    /*
     * Upstream worldgen uses shared chunk_section/anchor buffers. Serialize a
     * complete chunk packet so two client tasks cannot corrupt those buffers.
     * The lock is retained even when the aggregate buffer cannot be allocated.
     */
    if (xSemaphoreTake(s_chunk_lock, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    s_locked_client_fd = client_fd;

    s_client_fd = client_fd;
    s_used = 0U;
    s_active = allocate_buffer();
    return true;
}

int bareiron_chunk_stream_flush(int client_fd)
{
    if (!s_active || s_client_fd != client_fd || s_used == 0U) {
        return 0;
    }

    s_flushing = true;
    const ssize_t result = send_all(client_fd, s_buffer, (ssize_t)s_used);
    s_flushing = false;
    if (result < 0 || (size_t)result != s_used) {
        s_used = 0U;
        s_active = false;
        s_client_fd = -1;
        return -1;
    }
    s_used = 0U;
    return 0;
}

ssize_t bareiron_chunk_stream_write(int client_fd, const void *data,
                                    ssize_t length)
{
    if (!s_active || s_flushing || s_client_fd != client_fd) {
        return BAREIRON_CHUNK_STREAM_BYPASS;
    }
    if (length <= 0) {
        return length;
    }

    const uint8_t *input = (const uint8_t *)data;
    size_t remaining = (size_t)length;
    while (remaining > 0U) {
        if (s_used == s_capacity && bareiron_chunk_stream_flush(client_fd) != 0) {
            return -1;
        }
        const size_t available = s_capacity - s_used;
        const size_t copy_size = remaining < available ? remaining : available;
        memcpy(s_buffer + s_used, input, copy_size);
        s_used += copy_size;
        input += copy_size;
        remaining -= copy_size;
    }
    return length;
}

static void release_lock(int client_fd)
{
    if (s_locked_client_fd == client_fd && s_chunk_lock != NULL) {
        s_locked_client_fd = -1;
        xSemaphoreGive(s_chunk_lock);
    }
}

int bareiron_chunk_stream_end(int client_fd)
{
    int result = 0;
    if (s_active && s_client_fd == client_fd) {
        result = bareiron_chunk_stream_flush(client_fd);
    }
    s_active = false;
    s_client_fd = -1;
    s_used = 0U;
    s_flushing = false;
    release_lock(client_fd);
    return result;
}

void bareiron_chunk_stream_abort(int client_fd)
{
    if (s_client_fd == client_fd || s_locked_client_fd == client_fd) {
        s_active = false;
        s_client_fd = -1;
        s_used = 0U;
        s_flushing = false;
        release_lock(client_fd);
    }
}

size_t bareiron_chunk_stream_capacity(void)
{
    return s_capacity;
}
