#include "platform/resume.h"
#include "platform/file_commit.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef ESP_PLATFORM
#include "esp_rom_crc.h"
#else
#include <zlib.h>
#endif

typedef struct { uint32_t total, expected, offset, crc; } checkpoint_t;

uint32_t upload_crc(uint32_t crc, const void *data, size_t size) {
#ifdef ESP_PLATFORM
    return esp_rom_crc32_le(crc, data, size);
#else
    return (uint32_t)crc32(crc, data, (uInt)size);
#endif
}

int resume_upload(const char *path, upload_request_t req, upload_stream_t *stream,
                  uint32_t length, uint64_t available, upload_reply_t *reply) {
    char partial[544], meta[544];
    if (!req.total || req.total > BOOK_UPLOAD_LIMIT || length > BOOK_UPLOAD_CHUNK ||
        req.offset > req.total || length > req.total-req.offset ||
        snprintf(partial, sizeof(partial), "%s.resume", path) >= (int)sizeof(partial) ||
        snprintf(meta, sizeof(meta), "%s.state", path) >= (int)sizeof(meta)) return -1;
    int rc = -1;
    *reply = (upload_reply_t){0};
    struct stat st;
    checkpoint_t state = {0};
    storage_io_lock(STORAGE_IO_BACKGROUND);
    if (file_commit_recover(path)) goto done;
    reply->exists = stat(path, &st) == 0;
    (void)file_commit_recover(meta);
    FILE *f = fopen(meta, "rb");
    if (f) {
        if (fread(&state, sizeof(state), 1, f) != 1) state.offset = 0;
        fclose(f);
    }
    if (state.expected == req.crc && state.total == req.total &&
        state.offset < req.total && !stat(partial,&st) &&
        (st.st_size == state.offset || (st.st_size > state.offset && !truncate(partial,state.offset))))
        reply->offset = state.offset;
    if (available < (uint64_t)req.total-reply->offset+65536) { rc = -2; goto done; }
    if (!length) { rc = 0; goto done; }
    if ((reply->exists && !req.replace) || req.offset != reply->offset || !stream) goto done;
    if (!req.offset) state = (checkpoint_t){req.total, req.crc, 0, 0};
    f = fopen(partial, req.offset ? "ab" : "wb");
    if (!f) goto done;
    char *block = malloc(16384);
    int ok = block != NULL;
    while (ok && length) {
        int n = length > 16384 ? 16384 : (int)length;
        storage_io_unlock();
        ok = !upload_read(stream, block, n);
        if (ok) state.crc = upload_crc(state.crc, block, n);
        storage_io_lock(STORAGE_IO_BACKGROUND);
        if (!ok || fwrite(block, 1, n, f) != (size_t)n) { ok = 0; break; }
        state.offset += n;
        length -= n;
    }
    free(block);
    if (fflush(f) || fsync(fileno(f))) ok = 0;
    if (fclose(f)) ok = 0;
    if (!ok) {
        /* Restore the last acknowledged offset, never touch the live book. */
        if (truncate(partial, req.offset)) unlink(meta);
        goto done;
    }
    file_commit_t tx;
    if (state.offset == req.total) {
        if (state.crc != req.crc) { unlink(meta); unlink(partial); rc = -3; goto done; }
        if (file_commit_publish(path, partial)) goto done;
        unlink(meta);
        reply->published = 1;
    } else {
        if (file_commit_begin(&tx, meta)) goto done;
        if (fwrite(&state, sizeof(state), 1, tx.file) != 1) {
            file_commit_abort(&tx);
            goto done;
        }
        if (file_commit_finish(&tx)) goto done;
    }
    reply->offset = state.offset;
    rc = 0;
done:
    storage_io_unlock();
    return rc;
}
