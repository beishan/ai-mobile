#include "platform/resume.h"
#include "platform/file_commit.h"
#include <stdlib.h>
#include <dirent.h>
#include <errno.h>
#include "app/reader_library_path.h"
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

int book_relative_path(const char *s,int directory) {
    if (!s || !*s || strlen(s)>480) return 0;
    int depth=0;
    const char *p=s;
    for (;;) {
        size_t length=strcspn(p,"/");
        if (!length || length>240 || p[0]=='.' || p[length-1]=='.' || p[length-1]==' ' ||
            depth>8) return 0;
        for (size_t i=0;i<length;i++)
            if ((unsigned char)p[i]<32 || strchr("\\:\"*?<>|",p[i])) return 0;
        if (!p[length]) return directory ? depth<8 : reader_path_has_book_extension(p);
        depth++;
        p+=length+1;
    }
}

uint64_t upload_pending_bytes(const char *dir) {
    DIR *d=opendir(dir);
    uint64_t total=0;
    if (!d) return UINT64_MAX;
    struct dirent *e;
    while ((e=readdir(d))) {
        size_t n=strlen(e->d_name);
        if (n<=7 || strcmp(e->d_name+n-7,".resume")) continue;
        char path[544];
        struct stat st;
        if (snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)<(int)sizeof(path) &&
            !stat(path,&st) && S_ISREG(st.st_mode)) total+=st.st_size;
    }
    closedir(d);
    return total;
}

int upload_discard(const char *path) {
    if (!path || !reader_path_has_book_extension(path) || strlen(path)>512) return -1;
    char p[544];
    snprintf(p,sizeof(p),"%s.resume",path);
    if (unlink(p) && errno!=ENOENT) return -1;
    snprintf(p,sizeof(p),"%s.state",path);
    if (file_commit_recover(p)) return -1;
    return unlink(p) && errno!=ENOENT ? -1 : 0;
}

/* Only a retry probe for a lost final ACK needs a read-back of the live file. */
static int published_match(const char *path,upload_request_t req) {
    struct stat st;
    if (stat(path,&st) || (uint64_t)st.st_size!=req.total) return 0;
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    unsigned char buf[2048];
    uint32_t crc=0;
    size_t n;
    while ((n=fread(buf,1,sizeof(buf),f))) {
        crc=upload_crc(crc,buf,n);
        storage_io_unlock();
        storage_io_lock(STORAGE_IO_BACKGROUND);
    }
    int match=!ferror(f) && crc==req.crc && ftell(f)==(long)req.total;
    fclose(f);
    return match;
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
    if (!length && req.offset==req.total && reply->exists && published_match(path,req)) {
        reply->offset=req.total;
        reply->published=1;
        rc=0;
        goto done;
    }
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
    if (!length || !req.offset) {
        char dir[544];
        strcpy(dir,path);
        char *slash=strrchr(dir,'/');
        if (slash) *slash=0;
        uint64_t pending=upload_pending_bytes(slash?dir:".");
        if (pending>UPLOAD_BUDGET || req.total-reply->offset>UPLOAD_BUDGET-pending) {
            rc=-2; goto done;
        }
    }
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
