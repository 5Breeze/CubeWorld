#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

#define BAREIRON_CHUNK_STREAM_BYPASS ((ssize_t)-2)

bool bareiron_chunk_stream_begin(int client_fd);
ssize_t bareiron_chunk_stream_write(int client_fd, const void *data,
                                    ssize_t length);
int bareiron_chunk_stream_flush(int client_fd);
int bareiron_chunk_stream_end(int client_fd);
void bareiron_chunk_stream_abort(int client_fd);
size_t bareiron_chunk_stream_capacity(void);
