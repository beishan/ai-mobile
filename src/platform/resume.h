#ifndef READER_RESUME_H
#define READER_RESUME_H
#include <stdint.h>
#include "platform/upload_stream.h"
#define BOOK_UPLOAD_LIMIT (200U * 1024U * 1024U)
#define BOOK_UPLOAD_CHUNK (512U * 1024U)
typedef struct {
    uint32_t total, crc, offset;
    int replace;
} upload_request_t;
typedef struct { uint32_t offset; int exists, published; } upload_reply_t;
/* A zero-length request queries the last durable offset. One HTTP writer. */
int resume_upload(const char *path, upload_request_t req, upload_stream_t *stream,
                  uint32_t length, uint64_t available, upload_reply_t *reply);
uint32_t upload_crc(uint32_t crc, const void *data, size_t size);
#endif
