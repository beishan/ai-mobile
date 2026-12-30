#include "app/notes.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"
#include <errno.h>
#include <string.h>
#include <inttypes.h>

static char path[320], root[290];

void notes_init(const char *directory) {
    path[0] = 0;
    if (!directory || strlen(directory) >= sizeof(root)) return;
    strcpy(root, directory);
    snprintf(path, sizeof(path), "%s/notes.dat", root);
}

static FILE *open_notes(void) {
    if (!*path || file_commit_recover(path)) { errno = EIO; return NULL; }
    return fopen(path, "rb");
}

/* Explicit wire size avoids compiler padding between records. */
#define RECORD_BYTES (16 + 96 + 96 + 193 + 256)
static int read_note(FILE *file, note_t *n) {
    size_t bytes = fread(n, 1, RECORD_BYTES, file);
    if (!bytes && feof(file)) return 0;
    if (bytes != RECORD_BYTES || !n->book || !n->offset ||
        n->title[95] || n->chapter[95] || n->excerpt[192] || n->comment[255]) return -1;
    return 1;
}

int notes_get(uint32_t book, int index, note_t *out) {
    storage_io_lock(STORAGE_IO_FOREGROUND);
    FILE *file = open_notes();
    int count = 0, status = file || errno == ENOENT ? 0 : -1;
    note_t n = {0};
    if (out) *out = n;
    if (file) {
        while ((status = read_note(file, &n)) > 0) {
            if (book && book != n.book) continue;
            if (count++ == index && out) *out = n;
        }
        fclose(file);
    }
    storage_io_unlock();
    return status < 0 ? -1 : count;
}

static int update(const note_t *append, int index, uint32_t book, const char *comment) {
    int result = -1;
    file_commit_t tx;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    FILE *src = open_notes();
    if (!src && (errno != ENOENT || !append)) goto done;
    if (file_commit_begin(&tx, path)) goto done;
    int changed = 0, row = 0, rc = 0;
    note_t n;
    while (src && (rc = read_note(src, &n)) > 0) {
        if (row++ == index && book == n.book) {
            memset(n.comment, 0, sizeof(n.comment));
            strcpy(n.comment, comment);
            changed = 1;
        }
        if (fwrite(&n,1,RECORD_BYTES,tx.file) != RECORD_BYTES) goto abort;
    }
    if (rc < 0) goto abort;
    if (src) { fclose(src); src = NULL; }
    if (append) changed = fwrite(append,1,RECORD_BYTES,tx.file) == RECORD_BYTES;
    if (!changed) goto abort;
    result = file_commit_finish(&tx);
    goto done;
abort:
    file_commit_abort(&tx);
done:
    if (src) fclose(src);
    storage_io_unlock();
    return result;
}

int notes_edit(int index, uint32_t book, const char *comment) {
    if (index < 0 || !comment || strlen(comment) >= sizeof(((note_t *)0)->comment)) return -1;
    return update(NULL, index, book, comment);
}

int notes_add(const note_t *note) {
    if (!note || !note->book || !note->offset || !note->excerpt[0] ||
        note->excerpt[192] || note->comment[255] || note->title[95] || note->chapter[95]) return -1;
    return update(note, -1, 0, NULL);
}

static int export_format(uint32_t book, int md) {
    char target[340];
    snprintf(target,sizeof(target),"%s/notes-%08" PRIx32 ".%s",root,book,md?"md":"txt");
    FILE *src = open_notes();
    if (!src) return -1;
    file_commit_t tx;
    if (file_commit_begin(&tx,target)) { fclose(src); return -1; }
    int rc, count = 0;
    note_t n;
    while ((rc = read_note(src,&n)) > 0) {
        if (n.book != book) continue;
        if (fprintf(tx.file,"%s%s / %s   p.%" PRIu32 "   @%" PRIu32 "   %" PRIu32 "\n\n%s%s\n\n%s\n\n",
                    md?"## ":"",n.title,n.chapter,n.page,n.offset,n.timestamp,md?"> ":"",n.excerpt,n.comment)<0) break;
        count++;
    }
    fclose(src);
    if (rc || !count) { file_commit_abort(&tx); return -1; }
    return file_commit_finish(&tx);
}

int notes_export(uint32_t book) {
    storage_io_lock(STORAGE_IO_FOREGROUND);
    int rc = export_format(book,0) || export_format(book,1);
    storage_io_unlock();
    return rc ? -1 : 0;
}

int notes_batch(int start, note_t *out, int capacity) {
    if (start < 0 || start > 1000000 || !out || capacity <= 0) return -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *src = open_notes();
    int count = 0;
    if (src) {
        if (fseek(src,(long)start * RECORD_BYTES,SEEK_SET)) count = -1;
        while (count >= 0 && count < capacity) {
            int rc = read_note(src,out+count);
            if (!rc) break;
            if (rc < 0) { count = -1; break; }
            count++;
        }
        fclose(src);
    } else if (errno != ENOENT) count = -1;
    storage_io_unlock();
    return count;
}
