#include "platform/file_commit.h"
#include "app/epub_reader.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "miniz.h"
#include "esp_rom_crc.h"
#include "esp_heap_caps.h"
#else
#include <zlib.h>
#endif

#define EPUB_MAX_ENTRY_SIZE (16U * 1024U * 1024U)
#define EPUB_PATH_MAX 512

typedef struct {
    uint16_t method;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint32_t local_offset, crc;
} zip_entry_t;

typedef struct {
    char id[96];
    char href[EPUB_PATH_MAX];
    struct nav *links;
} manifest_item_t;

static uint16_t read_le16(const unsigned char *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int zip_central_directory(FILE *file, uint32_t *offset, uint16_t *entries) {
    unsigned char *tail;
    long size;
    long start;
    size_t length;
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 22) return -1;
    length = (size_t)(size > 65557 ? 65557 : size);
    start = size - (long)length;
    tail = malloc(length);
    if (tail == NULL || fseek(file, start, SEEK_SET) != 0 ||
        fread(tail, 1, length, file) != length) {
        free(tail);
        return -1;
    }
    for (size_t i = length - 22;; i--) {
        if (read_le32(tail + i) == 0x06054b50U) {
            *entries = read_le16(tail + i + 10);
            *offset = read_le32(tail + i + 16);
            free(tail);
            return 0;
        }
        if (i == 0) break;
    }
    free(tail);
    return -1;
}

typedef struct {
    char name[EPUB_PATH_MAX];
    zip_entry_t entry;
} zip_record_t;

typedef struct {
    FILE *file;
    zip_record_t *rows;
    size_t count;
} zip_t;

static void *table(size_t count, size_t size) {
    if (!count || count > SIZE_MAX / size) return NULL;
#ifdef ESP_PLATFORM
    return heap_caps_calloc(count, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return calloc(count, size);
#endif
}

static int compare_record(const void *a, const void *b) {
    return strcmp(((const zip_record_t *)a)->name, ((const zip_record_t *)b)->name);
}

static int zip_open(zip_t *zip, const char *path) {
    unsigned char header[46];
    uint32_t offset;
    uint16_t count;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (zip_central_directory(f, &offset, &count) || fseek(f, offset, SEEK_SET) ||
        !(zip->rows = table(count, sizeof(*zip->rows)))) goto fail;
    for (int i = 0; i < count; i++) {
        zip_record_t *row = &zip->rows[i];
        if (fread(header, 1, sizeof(header), f) != sizeof(header) ||
            read_le32(header) != 0x02014b50U) goto fail;
        size_t len = read_le16(header + 28);
        if (!len || len >= sizeof(row->name) || fread(row->name, 1, len, f) != len ||
            fseek(f, read_le16(header + 30) + read_le16(header + 32), SEEK_CUR)) goto fail;
        row->entry = (zip_entry_t){read_le16(header+10), read_le32(header+20),
                                  read_le32(header+24), read_le32(header+42), read_le32(header+16)};
    }
    qsort(zip->rows, count, sizeof(*zip->rows), compare_record);
    zip->file = f;
    zip->count = count;
    return 0;
fail:
    free(zip->rows);
    zip->rows = NULL;
    fclose(f);
    return -1;
}

static void zip_close(zip_t *zip) {
    if (zip->file) fclose(zip->file);
    free(zip->rows);
}

static int zip_find_entry(zip_t *zip, const char *name, zip_entry_t *entry) {
    size_t lo = 0, hi = zip->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo)/2;
        int cmp = strcmp(zip->rows[mid].name, name);
        if (cmp == 0) { *entry = zip->rows[mid].entry; return 0; }
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static int inflate_raw(unsigned char *output, size_t output_size,
                       const unsigned char *input, size_t input_size) {
#ifdef ESP_PLATFORM
    size_t result = tinfl_decompress_mem_to_mem(output, output_size, input, input_size, 0);
    return result == output_size ? 0 : -1;
#else
    z_stream stream;
    int result;
    memset(&stream, 0, sizeof(stream));
    stream.next_in = (Bytef *)input;
    stream.avail_in = (uInt)input_size;
    stream.next_out = output;
    stream.avail_out = (uInt)output_size;
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return -1;
    result = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    return result == Z_STREAM_END && stream.total_out == output_size ? 0 : -1;
#endif
}

static unsigned char *zip_read_entry(zip_t *zip, const char *name, size_t *size) {
    FILE *file = zip->file;
    unsigned char local[30];
    unsigned char *compressed = NULL;
    unsigned char *output = NULL;
    zip_entry_t entry;
    uint16_t name_len;
    uint16_t extra_len;
    if (size == NULL || zip_find_entry(zip, name, &entry) != 0 ||
        entry.uncompressed_size > EPUB_MAX_ENTRY_SIZE || entry.compressed_size > EPUB_MAX_ENTRY_SIZE ||
        fseek(file, (long)entry.local_offset, SEEK_SET) != 0 ||
        fread(local, 1, sizeof(local), file) != sizeof(local) ||
        read_le32(local) != 0x04034b50U) return NULL;
    name_len = read_le16(local + 26);
    extra_len = read_le16(local + 28);
    if (fseek(file, (long)name_len + extra_len, SEEK_CUR) != 0) return NULL;
    compressed = malloc(entry.compressed_size > 0 ? entry.compressed_size : 1);
    output = malloc((size_t)entry.uncompressed_size + 1);
    if (compressed == NULL || output == NULL ||
        fread(compressed, 1, entry.compressed_size, file) != entry.compressed_size) goto fail;
    if (entry.method == 0) {
        if (entry.compressed_size != entry.uncompressed_size) goto fail;
        memcpy(output, compressed, entry.uncompressed_size);
    } else if (entry.method == 8) {
        if (inflate_raw(output, entry.uncompressed_size, compressed, entry.compressed_size) != 0) goto fail;
    } else {
        goto fail;
    }
#ifdef ESP_PLATFORM
    if (esp_rom_crc32_le(0, output, entry.uncompressed_size) != entry.crc) goto fail;
#else
    if (crc32(0, output, entry.uncompressed_size) != entry.crc) goto fail;
#endif
    output[entry.uncompressed_size] = '\0';
    *size = entry.uncompressed_size;
    free(compressed);
    return output;
fail:
    free(compressed);
    free(output);
    return NULL;
}

static int xml_attribute(const char *tag, const char *end, const char *name,
                         char *value, size_t value_size) {
    size_t name_len = strlen(name);
    const char *p = tag;
    while (p != NULL && p < end) {
        p = memchr(p, name[0], (size_t)(end-p));
        if (!p || (size_t)(end-p) <= name_len) break;
        if (memcmp(p, name, name_len)) { p++; continue; }
        if ((p == tag || isspace((unsigned char)p[-1])) && p + name_len < end) {
            const char *q = p + name_len;
            while (q < end && isspace((unsigned char)*q)) q++;
            if (q < end && *q == '=') {
                char quote;
                const char *start;
                size_t len;
                q++;
                while (q < end && isspace((unsigned char)*q)) q++;
                if (q >= end || (*q != '\'' && *q != '"')) return -1;
                quote = *q++;
                start = q;
                while (q < end && *q != quote) q++;
                if (q >= end) return -1;
                len = (size_t)(q - start);
                if (len >= value_size) len = value_size - 1;
                memcpy(value, start, len);
                value[len] = '\0';
                return 0;
            }
        }
        p += name_len;
    }
    return -1;
}

static int xml_element_text(const char *xml, const char *element,
                            char *value, size_t value_size) {
    const char *tag = strstr(xml, element);
    const char *start;
    const char *end;
    size_t len;
    if (tag == NULL || (start = strchr(tag, '>')) == NULL) return -1;
    start++;
    end = strchr(start, '<');
    if (end == NULL || end <= start) return -1;
    len = (size_t)(end - start);
    if (len >= value_size) len = value_size - 1;
    memcpy(value, start, len);
    value[len] = '\0';
    return 0;
}

static void utf8_remove_incomplete_tail(char *text) {
    size_t len = strlen(text);
    size_t cursor = 0;
    size_t valid = 0;
    while (cursor < len) {
        unsigned char lead = (unsigned char)text[cursor];
        size_t count = 1;
        int continuation_ok = 1;
        if ((lead & 0xe0U) == 0xc0U) count = 2;
        else if ((lead & 0xf0U) == 0xe0U) count = 3;
        else if ((lead & 0xf8U) == 0xf0U) count = 4;
        else if ((lead & 0x80U) != 0) break;
        if (cursor + count > len) break;
        for (size_t i = 1; i < count; i++) {
            if (((unsigned char)text[cursor + i] & 0xc0U) != 0x80U) continuation_ok = 0;
        }
        if (!continuation_ok) break;
        cursor += count;
        valid = cursor;
    }
    text[valid] = '\0';
}

static void percent_decode(char *path) {
    char *read = path;
    char *write = path;
    while (*read != '\0') {
        if (read[0] == '%' && isxdigit((unsigned char)read[1]) && isxdigit((unsigned char)read[2])) {
            char hex[3] = {read[1], read[2], '\0'};
            *write++ = (char)strtoul(hex, NULL, 16);
            read += 3;
        } else {
            *write++ = *read++;
        }
    }
    *write = '\0';
}

static void normalize_zip_path(char *path, size_t path_size) {
    char normalized[EPUB_PATH_MAX];
    size_t output_len = 0;
    const char *cursor = path;
    while (*cursor != '\0') {
        const char *segment;
        size_t segment_len;
        while (*cursor == '/') cursor++;
        segment = cursor;
        while (*cursor != '\0' && *cursor != '/') cursor++;
        segment_len = (size_t)(cursor - segment);
        if (segment_len == 0 || (segment_len == 1 && segment[0] == '.')) continue;
        if (segment_len == 2 && segment[0] == '.' && segment[1] == '.') {
            while (output_len > 0 && normalized[output_len - 1] != '/') output_len--;
            if (output_len > 0) output_len--;
            continue;
        }
        if (output_len > 0 && output_len < sizeof(normalized) - 1) normalized[output_len++] = '/';
        if (segment_len > sizeof(normalized) - 1 - output_len)
            segment_len = sizeof(normalized) - 1 - output_len;
        memcpy(normalized + output_len, segment, segment_len);
        output_len += segment_len;
    }
    normalized[output_len] = '\0';
    snprintf(path, path_size, "%s", normalized);
}

static int join_resource_path(const char *opf_path, const char *href,
                              char *result, size_t result_size) {
    const char *slash = strrchr(opf_path, '/');
    int written;
    if (slash == NULL) written = snprintf(result, result_size, "%s", href);
    else written = snprintf(result, result_size, "%.*s/%s", (int)(slash - opf_path), opf_path, href);
    if (written < 0 || (size_t)written >= result_size) return -1;
    percent_decode(result);
    normalize_zip_path(result, result_size);
    return 0;
}

static int utf8_write_codepoint(FILE *output, unsigned long cp) {
    unsigned char bytes[4];
    size_t count;
    if (cp <= 0x7f) { bytes[0] = (unsigned char)cp; count = 1; }
    else if (cp <= 0x7ff) {
        bytes[0] = (unsigned char)(0xc0 | (cp >> 6));
        bytes[1] = (unsigned char)(0x80 | (cp & 0x3f));
        count = 2;
    } else if (cp <= 0xffff) {
        bytes[0] = (unsigned char)(0xe0 | (cp >> 12));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
        bytes[2] = (unsigned char)(0x80 | (cp & 0x3f));
        count = 3;
    } else if (cp <= 0x10ffff) {
        bytes[0] = (unsigned char)(0xf0 | (cp >> 18));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3f));
        bytes[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3f));
        bytes[3] = (unsigned char)(0x80 | (cp & 0x3f));
        count = 4;
    } else return -1;
    return fwrite(bytes, 1, count, output) == count ? 0 : -1;
}

static int html_write_entity(FILE *output, const char *entity, size_t length) {
    if (length == 3 && memcmp(entity, "amp", 3) == 0) return fputc('&', output) == EOF ? -1 : 0;
    if (length == 2 && memcmp(entity, "lt", 2) == 0) return fputc('<', output) == EOF ? -1 : 0;
    if (length == 2 && memcmp(entity, "gt", 2) == 0) return fputc('>', output) == EOF ? -1 : 0;
    if (length == 4 && memcmp(entity, "quot", 4) == 0) return fputc('"', output) == EOF ? -1 : 0;
    if (length == 4 && memcmp(entity, "apos", 4) == 0) return fputc('\'', output) == EOF ? -1 : 0;
    if (length == 4 && memcmp(entity, "nbsp", 4) == 0) return fputc(' ', output) == EOF ? -1 : 0;
    if (length > 1 && entity[0] == '#') {
        char number[16];
        char *end;
        unsigned long cp;
        int base = 10;
        const char *digits = entity + 1;
        size_t digits_len = length - 1;
        if (digits_len > 1 && (*digits == 'x' || *digits == 'X')) { base = 16; digits++; digits_len--; }
        if (digits_len >= sizeof(number)) return 0;
        memcpy(number, digits, digits_len);
        number[digits_len] = '\0';
        cp = strtoul(number, &end, base);
        if (*end == '\0') return utf8_write_codepoint(output, cp);
    }
    return 0;
}

static int tag_is_block(const char *tag, size_t len) {
    static const char *blocks[] = {"p", "div", "br", "h1", "h2", "h3", "h4", "h5", "h6",
                                   "li", "tr", "blockquote", "section", "article", "title"};
    while (len > 0 && (*tag == '/' || isspace((unsigned char)*tag))) { tag++; len--; }
    for (size_t i = 0; i < sizeof(blocks) / sizeof(blocks[0]); i++) {
        size_t block_len = strlen(blocks[i]);
        if (len >= block_len && strncasecmp(tag, blocks[i], block_len) == 0 &&
            (len == block_len || isspace((unsigned char)tag[block_len]) || tag[block_len] == '/' || tag[block_len] == '>')) return 1;
    }
    return 0;
}

static int tag_name_is(const char *tag, size_t len, const char *name, int *closing) {
    size_t name_len = strlen(name);
    while (len > 0 && isspace((unsigned char)*tag)) { tag++; len--; }
    *closing = len > 0 && *tag == '/';
    if (*closing) { tag++; len--; }
    while (len > 0 && isspace((unsigned char)*tag)) { tag++; len--; }
    return len >= name_len && strncasecmp(tag, name, name_len) == 0 &&
           (len == name_len || isspace((unsigned char)tag[name_len]) || tag[name_len] == '/' || tag[name_len] == '>');
}

/* Preserve heading depth in the cached text so pagination and the
 * catalog see identical line boundaries on every reopen. */
typedef struct {
    uint32_t offset;
    char label[96];
} toc_row_t;

typedef struct nav {
    toc_row_t item;
    char anchor[96];
    struct nav *next;
} nav_t;

static int by_id(const void *a, const void *b) {
    return strcmp(((const manifest_item_t *)a)->id, ((const manifest_item_t *)b)->id);
}

static int by_path(const void *a, const void *b) {
    return strcmp(((const manifest_item_t *)a)->href, ((const manifest_item_t *)b)->href);
}

static int by_offset(const void *a, const void *b) {
    const toc_row_t *x = a, *y = b;
    return (x->offset > y->offset) - (x->offset < y->offset);
}

static size_t tag_count(const char *p, const char *prefix) {
    size_t count = 0;
    while ((p = strstr(p, prefix))) { count++; p++; }
    return count;
}

/* Resolve NAV/NCX links against the navigation document. Save byte positions,
 * independent of font and display, alongside the extracted text. */
static int read_nav(zip_t *zip, const char *path, int ncx, manifest_item_t *items, int count) {
    size_t length;
    char *xml = (char *)zip_read_entry(zip, path, &length);
    if (!xml) return 0;
    const char *p = xml, *end;
    int depth = 0, found = 0;
    char title[96] = "";
    if (!ncx) {
        const char *toc = strstr(xml, "epub:type=\"toc\"");
        if (!toc) toc = strstr(xml, "epub:type='toc'");
        if (toc) p = toc;
    }
    while ((p = strchr(p, '<')) && (end = strchr(p, '>'))) {
        const char *tag = p + 1;
        size_t size = (size_t)(end - tag);
        int closing;
        if (tag_name_is(tag, size, ncx ? "navPoint" : "ol", &closing)) {
            if (!closing) depth++;
            else if (depth) depth--;
        } else if (!ncx && tag_name_is(tag, size, "nav", &closing) && closing && found) break;
        else if (ncx && tag_name_is(tag, size, "text", &closing) && !closing) {
            (void)xml_element_text(p, "<text", title, sizeof(title));
        } else if (tag_name_is(tag, size, ncx ? "content" : "a", &closing) && !closing) {
            manifest_item_t key = {0};
            char href[EPUB_PATH_MAX];
            if (!ncx) {
                const char *stop = strstr(end, "</a>");
                size_t used = 0;
                int inside = 0;
                for (const char *q = end+1; stop && q < stop && used+1 < sizeof(title); ++q) {
                    if (*q == '<') inside = 1;
                    else if (*q == '>') inside = 0;
                    else if (!inside && *q != '\n' && *q != '\r') title[used++] = *q;
                }
                title[used] = 0;
            }
            if (*title && !xml_attribute(p, end, ncx ? "src" : "href", href, sizeof(href))) {
                char *anchor = strchr(href, '#');
                if (anchor) { *anchor++ = 0; percent_decode(anchor); }
                if (!join_resource_path(path, href, key.href, sizeof(key.href))) {
                    manifest_item_t *target = bsearch(&key, items, count, sizeof(*items), by_path);
                    if (target) {
                        nav_t *link = table(1, sizeof(*link));
                        if (!link) { found = -1; break; }
                        link->item.offset = UINT32_MAX;
                        int pad = depth > 6 ? 10 : depth > 1 ? (depth-1)*2 : 0;
                        snprintf(link->item.label, 96, "%*s%.*s", pad, "", 95-pad, title);
                        utf8_remove_incomplete_tail(link->item.label);
                        if (anchor) snprintf(link->anchor, sizeof(link->anchor), "%.95s", anchor);
                        link->next = target->links;
                        target->links = link;
                        found++;
                    }
                }
            }
        }
        p = end+1;
    }
    free(xml);
    return found;
}

static int save_toc(const char *text, manifest_item_t *items, int count, int links) {
    char path[528];
    if (snprintf(path, sizeof(path), "%s.toc", text) >= (int)sizeof(path)) return -1;
    if (!links) { remove(path); return 0; }
    toc_row_t *rows = table(links, sizeof(*rows));
    if (!rows) return -1;
    int n = 0, rc = -1;
    for (int i=0; i<count; i++)
        for (nav_t *l=items[i].links; l; l=l->next)
            if (l->item.offset != UINT32_MAX) rows[n++] = l->item;
    qsort(rows, n, sizeof(*rows), by_offset);
    file_commit_t tx;
    if (!file_commit_begin(&tx, path)) {
        if (fwrite(rows, sizeof(*rows), n, tx.file) == (size_t)n) rc = file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
    free(rows);
    return rc;
}

int epub_catalog(reader_book_slot_t *slot) {
    char path[528];
    snprintf(path, sizeof(path), "%s.toc", slot->content_path);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    toc_row_t row;
    /* Some publishers ship only a cover link. Retain the richer HTML headings. */
    if (slot->chapter_count > 1 && !fseek(f,0,SEEK_END) && ftell(f) <= (long)sizeof(row)) {
        fclose(f);
        return 0;
    }
    rewind(f);
    int page = 0, count = 0;
    while (fread(&row, sizeof(row), 1, f) == 1) {
        if (row.offset >= slot->page_offsets[slot->page_count]) break;
        if (!*row.label || row.label[95]) continue;
        while (page+1 < slot->page_count && slot->page_offsets[page+1] <= row.offset) page++;
        if (reader_reserve_index(slot, 0, count+1)) { fclose(f); return -1; }
        slot->chapters[count].page = page;
        memcpy(slot->chapters[count++].title, row.label, sizeof(row.label));
    }
    fclose(f);
    if (count) slot->chapter_count = count;
    return count;
}


static int html_to_text(FILE *output, const unsigned char *html, size_t size, nav_t *links) {
    for (nav_t *l = links; l; l = l->next) l->item.offset = (uint32_t)ftell(output);
    size_t i = 0;
    int last_newline = 1;
    int suppressed = 0, whitespace = 0;
    while (i < size) {
        if (html[i] == '<') {
            size_t end = i + 1;
            int closing = 0;
            while (end < size && html[end] != '>') end++;
            if (end >= size) break;
            if (tag_name_is((const char *)html + i + 1, end - i - 1, "style", &closing) ||
                tag_name_is((const char *)html + i + 1, end - i - 1, "script", &closing)) {
                suppressed = closing ? 0 : 1;
            } else if (!suppressed &&
                       tag_is_block((const char *)html + i + 1, end - i - 1) && !last_newline) {
                if (fputc('\n', output) == EOF) return -1;
                last_newline = 1;
            }
            const char *tag = (const char *)html + i + 1;
            if (links && !suppressed && tag[0] != '/') {
                char id[96];
                if (!xml_attribute(tag, (const char *)html + end, "id", id, sizeof(id)) ||
                    !xml_attribute(tag, (const char *)html + end, "name", id, sizeof(id))) {
                    for (nav_t *l=links; l; l=l->next)
                        if (*l->anchor && !strcmp(l->anchor, id)) l->item.offset = (uint32_t)ftell(output);
                }
            }
            if (!suppressed && end >= i + 3 && (tag[0] == 'h' || tag[0] == 'H') &&
                tag[1] >= '1' && tag[1] <= '6' &&
                (tag[2] == '>' || isspace((unsigned char)tag[2]))) {
                if (fputc(EPUB_HEADING_BASE + tag[1] - '0', output) == EOF) return -1;
                whitespace = 1;
                last_newline = 0;
            }
            i = end + 1;
        } else if (suppressed) {
            i++;
        } else if (html[i] == '&') {
            whitespace = 0;
            size_t end = i + 1;
            while (end < size && end - i < 16 && html[end] != ';') end++;
            if (end < size && html[end] == ';') {
                if (html_write_entity(output, (const char *)html + i + 1, end - i - 1) != 0) return -1;
                last_newline = 0;
                i = end + 1;
            } else {
                if (fputc('&', output) == EOF) return -1;
                last_newline = 0;
                i++;
            }
        } else {
            unsigned char ch = html[i++];
            if (ch == '\r') continue;
            if (ch == '\n' || ch == '\t') ch = ' ';
            if (ch == ' ' && (last_newline || whitespace)) continue;
            whitespace = ch == ' ';
            if (fputc(ch, output) == EOF) return -1;
            last_newline = ch == '\n';
        }
    }
    if (!last_newline && fputc('\n', output) == EOF) return -1;
    return 0;
}

int epub_extract_text(const char *epub_path, const char *text_path,
                      epub_metadata_t *metadata) {
    manifest_item_t *manifest = NULL;
    manifest_item_t **spine = NULL;
    char nav[512] = "", ncx[512] = "";
    file_commit_t tx = {0};
    char opf_path[EPUB_PATH_MAX];
    unsigned char *container = NULL;
    unsigned char *opf = NULL;
    zip_t archive = {0};
    FILE *output = NULL;
    size_t size;
    int manifest_count = 0;
    int spine_count = 0;
    int written_sections = 0;
    int result = -1;
    if (epub_path == NULL || text_path == NULL || metadata == NULL) return -1;
    memset(metadata, 0, sizeof(*metadata));
    if (zip_open(&archive, epub_path)) goto cleanup;
    container = zip_read_entry(&archive, "META-INF/container.xml", &size);
    if (container == NULL) goto cleanup;
    {
        const char *rootfile = strstr((const char *)container, "<rootfile ");
        const char *end = rootfile != NULL ? strchr(rootfile, '>') : NULL;
        if (rootfile == NULL || end == NULL ||
            xml_attribute(rootfile, end, "full-path", opf_path, sizeof(opf_path)) != 0) goto cleanup;
        percent_decode(opf_path);
        normalize_zip_path(opf_path, sizeof(opf_path));
    }
    opf = zip_read_entry(&archive, opf_path, &size);
    if (opf == NULL) goto cleanup;
    (void)xml_element_text((const char *)opf, "<dc:title", metadata->title, sizeof(metadata->title));
    (void)xml_element_text((const char *)opf, "<dc:creator", metadata->author, sizeof(metadata->author));
    utf8_remove_incomplete_tail(metadata->title);
    utf8_remove_incomplete_tail(metadata->author);
    const char *xml = (const char *)opf, *p = xml, *end;
    size_t capacity = tag_count(xml, "<item") - tag_count(xml, "<itemref");
    manifest = table(capacity, sizeof(*manifest));
    spine = table(tag_count(xml, "<itemref"), sizeof(*spine));
    if (!manifest || !spine) goto cleanup;
    while ((p = strstr(p, "<item"))) {
        if (!strncmp(p, "<itemref", 8)) { p += 8; continue; }
        if (!(end = strchr(p, '>')) || (size_t)manifest_count >= capacity) goto cleanup;
        manifest_item_t *item = &manifest[manifest_count++];
        char href[512], props[96] = "", type[96] = "";
        if (xml_attribute(p,end,"id",item->id,sizeof(item->id)) ||
            xml_attribute(p,end,"href",href,sizeof(href)) ||
            join_resource_path(opf_path, href, item->href, sizeof(item->href))) goto cleanup;
        (void)xml_attribute(p,end,"properties",props,sizeof(props));
        (void)xml_attribute(p,end,"media-type",type,sizeof(type));
        if (strstr(props,"nav")) strcpy(nav, item->href);
        if (strstr(type,"ncx")) strcpy(ncx, item->href);
        p = end + 1;
    }
    qsort(manifest, manifest_count, sizeof(*manifest), by_path);
    int links = *nav ? read_nav(&archive,nav,0,manifest,manifest_count) : 0;
    if (!links && *ncx) links = read_nav(&archive,ncx,1,manifest,manifest_count);
    if (links < 0) goto cleanup;
    qsort(manifest, manifest_count, sizeof(*manifest), by_id);
    p = xml;
    while ((p = strstr(p, "<itemref"))) {
        manifest_item_t key = {0};
        if (!(end = strchr(p, '>')) || xml_attribute(p,end,"idref",key.id,sizeof(key.id))) goto cleanup;
        manifest_item_t *item = bsearch(&key,manifest,manifest_count,sizeof(*manifest),by_id);
        if (!item) { result = EPUB_MISSING_SECTION; goto cleanup; }
        spine[spine_count++] = item;
        p = end+1;
    }
    if (!spine_count || file_commit_begin(&tx, text_path)) goto cleanup;
    output = tx.file;
    for (int i=0; i<spine_count; i++) {
        unsigned char *html = zip_read_entry(&archive, spine[i]->href, &size);
        if (!html || !size) {
            zip_entry_t entry;
            result = zip_find_entry(&archive,spine[i]->href,&entry) ?
                EPUB_MISSING_SECTION : EPUB_INVALID_SECTION;
            free(html);
            goto cleanup;
        }
        int ok = html_to_text(output,html,size,spine[i]->links) == 0;
        free(html);
        if (!ok || fputc('\n', output) == EOF) goto cleanup;
        written_sections++;
    }
    if (written_sections == spine_count && !save_toc(text_path,manifest,manifest_count,links) &&
        !file_commit_finish(&tx)) {
        metadata->sections = written_sections;
        result = 0;
    }
cleanup:
    for (int i=0; i<manifest_count; i++) {
        nav_t *l = manifest[i].links;
        while (l) { nav_t *next = l->next; free(l); l = next; }
    }
    free(manifest);
    free(spine);
    free(container);
    free(opf);
    if (tx.file) file_commit_abort(&tx);
    zip_close(&archive);
    return result;
}

static int epub_inspect(const char *path, int index, unsigned char **data, size_t *length, epub_metadata_t *metadata) {
    if (!path || index < 0 || (data && !length)) return 0;
    if (data) *data = NULL;
    zip_t zip = {0};
    zip_t *f = &zip;
    if (zip_open(f, path)) return 0;
    size_t n;
    int count = 0;
    char opf_path[EPUB_PATH_MAX], cover[96] = "";
    char *container = (char *)zip_read_entry(f, "META-INF/container.xml", &n);
    char *opf = NULL;
    const char *root = container ? strstr(container, "<rootfile ") : NULL;
    const char *end = root ? strchr(root, '>') : NULL;
    if (!end || xml_attribute(root, end, "full-path", opf_path, sizeof(opf_path))) goto done;
    percent_decode(opf_path);
    normalize_zip_path(opf_path, sizeof(opf_path));
    opf = (char *)zip_read_entry(f, opf_path, &n);
    if (!opf) goto done;
    if (metadata) {
        (void)xml_element_text(opf, "<dc:title", metadata->title, sizeof(metadata->title));
        (void)xml_element_text(opf, "<dc:creator", metadata->author, sizeof(metadata->author));
        goto done;
    }
    for (const char *p = opf; (p = strstr(p, "<meta ")) && (end = strchr(p, '>')); p = end+1) {
        char name[32];
        if (!xml_attribute(p, end, "name", name, sizeof(name)) && !strcmp(name, "cover"))
            (void)xml_attribute(p, end, "content", cover, sizeof(cover));
    }
    for (int pass = 0; pass < 2; pass++) {
        for (const char *p = opf; (p = strstr(p, "<item")) && (end = strchr(p, '>')); p = end+1) {
            char href[EPUB_PATH_MAX], id[96] = "", props[128] = "";
            if (xml_attribute(p, end, "href", href, sizeof(href))) continue;
            const char *ext = strrchr(href, '.');
            if (!ext || (strcasecmp(ext, ".jpg") && strcasecmp(ext, ".jpeg"))) continue;
            (void)xml_attribute(p, end, "id", id, sizeof(id));
            (void)xml_attribute(p, end, "properties", props, sizeof(props));
            int first = strstr(props, "cover-image") || (*cover && !strcmp(id, cover)) ||
                        (!*cover && !strcasecmp(id, "cover"));
            if (first != (pass == 0)) continue;
            if (count++ == index && data) {
                char member[EPUB_PATH_MAX];
                zip_entry_t entry;
                if (!join_resource_path(opf_path, href, member, sizeof(member)) &&
                    !zip_find_entry(f, member, &entry) && entry.uncompressed_size <= 2U*1024*1024)
                    *data = zip_read_entry(f, member, length);
                goto done;
            }
        }
    }
done:
    free(opf);
    free(container);
    zip_close(f);
    return count;
}

int epub_images(const char *path, int index, unsigned char **data, size_t *length) {
    return epub_inspect(path,index,data,length,NULL);
}

void epub_read_metadata(const char *path, epub_metadata_t *metadata) {
    (void)epub_inspect(path,0,NULL,NULL,metadata);
}
