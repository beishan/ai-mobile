#ifndef READER_NOTES_H
#define READER_NOTES_H
#include <stdint.h>
typedef struct {
    uint32_t book, offset, page, timestamp;
    char title[96], chapter[96], excerpt[193], comment[256];
    /* Use the alignment gap after the legacy 657-byte record. */
    uint8_t reserved;
    uint16_t source_bytes;
    uint32_t id, favorite;
    char tags[64];
} note_t;
int notes_update(uint32_t id,uint32_t book,const char *comment,const char *tags,int favorite,int deleted);
/* One bit per source byte, least significant bit first. */
void notes_marks(uint32_t book,uint32_t first,unsigned char *marks,unsigned size);
void notes_init(const char *directory);
int notes_add(const note_t *note);
int notes_edit(int index, uint32_t book, const char *comment);
/* Zero book selects all records. Returns count or -1. */
int notes_get(uint32_t book, int index, note_t *out);
int notes_batch(int start, note_t *out, int capacity);
int notes_export(uint32_t book);
#endif
