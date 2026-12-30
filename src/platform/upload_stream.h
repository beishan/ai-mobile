#ifndef UPLOAD_STREAM_H
#define UPLOAD_STREAM_H
#include "platform/storage_io.h"
#include <stdint.h>
#include <stdio.h>

/* Network waits are outside the storage lock. The caller owns the staged
 * file and performs publish or rollback after the receive loop returns. */
typedef struct {
    void *context;
    int (*receive)(void *, char *, int);
    int64_t (*now)(void);
    int64_t deadline;
    int timeout_error;
} upload_stream_t;

static inline int upload_read(upload_stream_t *stream, char *buffer, int length) {
    int timeouts = 0;
    while (length > 0) {
        if (stream->now() >= stream->deadline) return -1;
        int n = stream->receive(stream->context, buffer, length);
        if (n == stream->timeout_error && ++timeouts < 3) continue;
        if (n <= 0 || n > length) return -1;
        timeouts = 0;
        buffer += n;
        length -= n;
    }
    return 0;
}

static inline int upload_copy(upload_stream_t *stream, FILE *file,
                              char *buffer, int capacity, int remaining) {
    if (capacity <= 0 || remaining <= 0) return -1;
    while (remaining) {
        int wanted = remaining < capacity ? remaining : capacity;
        if (upload_read(stream, buffer, wanted)) return -1;
        storage_io_lock(STORAGE_IO_BACKGROUND);
        int ok = stream->now() < stream->deadline &&
                 fwrite(buffer, 1, (size_t)wanted, file) == (size_t)wanted;
        storage_io_unlock();
        if (!ok) return -1;
        remaining -= wanted;
    }
    return 0;
}
#endif
