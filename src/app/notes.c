#ifndef ESP_PLATFORM
#define _POSIX_C_SOURCE 200809L
#endif
#include "app/notes.h"
#include "platform/file_commit.h"
#include "platform/resume.h"
#include "platform/storage_io.h"
#include <errno.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Keep the original notes.dat immutable. New versions append checksummed
 * records to notes.log. Stable IDs survive edits and deletions. */
#define OLD_BYTES 657
#define BUCKETS 257
_Static_assert(offsetof(note_t,id)==660 && sizeof(note_t)==732,"notes.log record layout");
typedef struct { uint32_t version,deleted; note_t note; uint32_t crc; } event_t;
typedef struct {
    uint32_t book,offset,length,previous;
    long pos;
    int legacy,deleted;
} entry_t;
static char root[290],path[320],journal[320];
static entry_t *index_rows;
static uint32_t heads[BUCKETS],used,capacity;
static int ready;
static long end;

static int valid(const note_t *n) {
    return n->book && n->offset && n->excerpt[0] && !n->excerpt[192] && !n->comment[255] &&
        !n->title[95] && !n->chapter[95] && !n->tags[63];
}

static int reserve(void) {
    if (used<capacity) return 0;
    if (used>=65536) return -1;
    uint32_t next=capacity?capacity*2:32;
    entry_t *rows=realloc(index_rows,next*sizeof(*rows));
    if (!rows) return -1;
    capacity=next;
    index_rows=rows;
    return 0;
}

static int index_note(const note_t *n,long pos,int legacy,int deleted) {
    if (!valid(n) || !n->id || n->id>used+1) return -1;
    if (n->id==used+1) {
        if (reserve()) return -1;
        unsigned key=n->book%BUCKETS;
        index_rows[used++]=(entry_t){n->book,n->offset,n->source_bytes?n->source_bytes:(uint32_t)strlen(n->excerpt),heads[key],0,0,0};
        heads[key]=n->id;
    }
    entry_t *row=index_rows+n->id-1;
    if (row->book!=n->book) return -1;
    row->pos=pos;
    row->legacy=legacy;
    row->deleted=deleted;
    return 0;
}

static int recover(void) {
    if (file_commit_recover(path) || file_commit_recover(journal)) return -1;
    FILE *f=fopen(path,"rb");
    if (f) {
        note_t n={0};
        size_t got;
        while ((got=fread(&n,1,OLD_BYTES,f))==OLD_BYTES) {
            n.id=used+1;
            if (index_note(&n,ftell(f)-OLD_BYTES,1,0)) { fclose(f); return -1; }
        }
        int bad=got || ferror(f);
        fclose(f);
        if (bad) return -1;
    } else if (errno!=ENOENT) return -1;
    f=fopen(journal,"rb");
    if (!f) return errno==ENOENT?0:-1;
    event_t event;
    size_t got;
    while ((got=fread(&event,1,sizeof(event),f))==sizeof(event)) {
        if (event.version!=1 || upload_crc(0,&event,offsetof(event_t,crc))!=event.crc ||
            index_note(&event.note,end,0,event.deleted)) { fclose(f); return -1; }
        end+=sizeof(event);
    }
    int bad=ferror(f);
    fclose(f);
    if (bad || !got) return bad?-1:0;
    /* FAT implementations without truncate can still recover a torn tail. */
#ifndef ESP_PLATFORM
    if (!truncate(journal,end)) return 0;
#endif
    f=fopen(journal,"rb");
    if (!f) return -1;
    file_commit_t tx;
    if (file_commit_begin(&tx,journal)) { fclose(f); return -1; }
    for (long pos=0;pos<end;pos+=(long)sizeof(event)) {
        if (fread(&event,sizeof(event),1,f)!=1 || fwrite(&event,sizeof(event),1,tx.file)!=1) {
            fclose(f);
            file_commit_abort(&tx);
            return -1;
        }
    }
    fclose(f);
    return file_commit_finish(&tx);
}

void notes_init(const char *dir) {
    storage_io_lock(STORAGE_IO_FOREGROUND);
    memset(heads,0,sizeof(heads));
    free(index_rows);
    index_rows=NULL;
    used=capacity=ready=end=0;
    if (dir && strlen(dir)<sizeof(root)) {
        strcpy(root,dir);
        snprintf(path,sizeof(path),"%s/notes.dat",root);
        snprintf(journal,sizeof(journal),"%s/notes.log",root);
        ready=!recover();
    }
    storage_io_unlock();
}

static int get(uint32_t id,note_t *out) {
    if (!id || id>used || !ready) return -1;
    const entry_t *row=&index_rows[id-1];
    if (row->deleted) return -1;
    FILE *file=fopen(row->legacy?path:journal,"rb");
    if (!file) return -1;
    int ok=0;
    *out=(note_t){0};
    if (!fseek(file,row->pos,SEEK_SET)) {
        if (row->legacy) {
            ok=fread(out,1,OLD_BYTES,file)==OLD_BYTES;
            out->id=id;
        } else {
            event_t e;
            ok=fread(&e,sizeof(e),1,file)==1 && e.crc==upload_crc(0,&e,offsetof(event_t,crc));
            if (ok) *out=e.note;
        }
    }
    fclose(file);
    return ok && valid(out) && out->id==id && out->book==row->book ? 0:-1;
}

static int append(note_t n,int deleted) {
    if (!ready || !valid(&n) || (n.id==used+1 && reserve())) return -1;
    event_t e={.version=1,.deleted=deleted,.note=n};
    e.crc=upload_crc(0,&e,offsetof(event_t,crc));
    FILE *f=fopen(journal,"ab");
    if (!f) return -1;
    int ok=!fseek(f,0,SEEK_END) && ftell(f)==end &&
           fwrite(&e,sizeof(e),1,f)==1 && !fflush(f) && !fsync(fileno(f));
    if (fclose(f)) ok=0;
    if (!ok) { ready=0; return -1; }
    if (index_note(&n,end,0,deleted)) return -1;
    end+=sizeof(e);
    return 0;
}

int notes_get(uint32_t book,int index,note_t *out) {
    storage_io_lock(STORAGE_IO_FOREGROUND);
    int count=0;
    if (out) *out=(note_t){0};
    if (book) {
        for (uint32_t i=heads[book%BUCKETS];i;i=index_rows[i-1].previous)
            if (!index_rows[i-1].deleted && index_rows[i-1].book==book) count++;
        if (index>=0 && index<count && out) {
            int pos=count;
            for (uint32_t i=heads[book%BUCKETS];i;i=index_rows[i-1].previous) {
                if (index_rows[i-1].deleted || index_rows[i-1].book!=book || --pos!=index) continue;
                if (get(i,out)) count=-1;
                break;
            }
        }
    } else {
        for (uint32_t i=0;i<used;i++) if (!index_rows[i].deleted && count++==index && out &&
            get(i+1,out)) { count=-1; break; }
    }
    if (!ready) count=-1;
    storage_io_unlock();
    return count;
}

void notes_marks(uint32_t book,uint32_t first,unsigned char *marks,unsigned size) {
    memset(marks,0,(size+7)/8);
    storage_io_lock(STORAGE_IO_FOREGROUND);
    for (uint32_t i=heads[book%BUCKETS];i;i=index_rows[i-1].previous) {
        entry_t *row=&index_rows[i-1];
        if (row->deleted || row->book!=book) continue;
        int64_t begin=(int64_t)row->offset-first,stop=begin+row->length;
        if (begin<0) begin=0;
        if (stop>size) stop=size;
        for (int64_t j=begin;j<stop;j++) marks[j/8]|=1u<<(j%8);
    }
    storage_io_unlock();
}

int notes_update(uint32_t id,uint32_t book,const char *text,const char *tags,int favorite,int deleted) {
    if (!text || strlen(text)>=256 || (tags && strlen(tags)>=64)) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    note_t n;
    int result=-1;
    if (!get(id,&n) && n.book==book) {
        memset(n.comment,0,sizeof(n.comment));
        strcpy(n.comment,text);
        if (tags) { memset(n.tags,0,sizeof(n.tags)); strcpy(n.tags,tags); }
        if (favorite>=0) n.favorite=!!favorite;
        result=append(n,deleted);
    }
    storage_io_unlock();
    return result;
}

int notes_edit(int index,uint32_t book,const char *text) {
    return index<0?-1:notes_update((uint32_t)index+1,book,text,NULL,-1,0);
}

int notes_add(const note_t *note) {
    if (!note) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    note_t n=*note;
    n.id=used+1;
    int rc=append(n,0);
    storage_io_unlock();
    return rc;
}

int notes_batch(int start,note_t *out,int capacity) {
    if (start<0 || !out || capacity<=0) return -1;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    int count=0;
    for (uint32_t i=0;i<used && count<capacity;i++) {
        if (index_rows[i].deleted) continue;
        if (start>0) { start--; continue; }
        if (get(i+1,out+count)) { count=-1; break; }
        count++;
    }
    if (!ready) count=-1;
    storage_io_unlock();
    return count;
}

static int export_format(uint32_t book, int md) {
    char target[340];
    snprintf(target,sizeof(target),"%s/notes-%08" PRIx32 ".%s",root,book,md?"md":"txt");
    file_commit_t tx;
    if (!ready || file_commit_begin(&tx,target)) return -1;
    int rc=0,count=0;
    note_t n;
    for (uint32_t i=0;i<used;i++) {
        if (index_rows[i].deleted || index_rows[i].book!=book) continue;
        if (get(i+1,&n)) { rc=-1; break; }
        if (fprintf(tx.file,"%s%s / %s   p.%" PRIu32 "   @%" PRIu32 "   %" PRIu32 "\n\n%s%s\n\n%s\n\n",
                    md?"## ":"",n.title,n.chapter,n.page,n.offset,n.timestamp,md?"> ":"",n.excerpt,n.comment)<0 || fprintf(tx.file,"%s %s\n",n.favorite?"*":"",n.tags)<0) { rc=-1; break; }
        count++;
    }
    if (rc || !count) { file_commit_abort(&tx); return -1; }
    return file_commit_finish(&tx);
}

int notes_export(uint32_t book) {
    storage_io_lock(STORAGE_IO_FOREGROUND);
    int rc = export_format(book,0) || export_format(book,1);
    storage_io_unlock();
    return rc ? -1 : 0;
}
