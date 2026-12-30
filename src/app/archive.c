#include "app/archive.h"
#include "app/app_persistence.h"
#include "platform/file_commit.h"
#include "platform/resume.h"
#include <dirent.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>

/* Format 1: magic, repeated fixed-size name and little-endian size followed by
 * payload, zero end record, CRC32 of everything through the end record. */
#define MAGIC "AIREAD01"
#define NAME 40
#define CHUNK 4096
static int portable(const char *s) {
    const char *exact[]={"app_state.cfg","activity.dat","notes.dat","notes.log","shelf.dat",
                         "shelf.log","search.dat","categories.dat","encoding.dat"};
    for (unsigned i=0;i<sizeof(exact)/sizeof(*exact);i++) if (!strcmp(s,exact[i])) return 1;
    return !strncmp(s,"reading-",8) && strspn(s+8,"0123456789abcdef")==8 &&
           (!strcmp(s+16,".dat") || !strcmp(s+16,".bak"));
}

static int join(char *path,const char *dir,const char *name) {
    return snprintf(path,448,"%s/%s",dir,name)>=448 ? -1:0;
}

static int put(FILE *f,const void *buf,size_t n,uint32_t *crc) {
    *crc=upload_crc(*crc,buf,n);
    return fwrite(buf,1,n,f)==n?0:-1;
}

int archive_create(const char *root,const char *output) {
    DIR *dir=opendir(root);
    if (!dir) return -1;
    file_commit_t tx={0};
    unsigned char *buf=malloc(CHUNK);
    int rc=-1,settings=0;
    uint32_t crc=0;
    if (!buf || file_commit_begin(&tx,output) || put(tx.file,MAGIC,8,&crc)) goto done;
    struct dirent *e;
    for (;;) {
        errno=0;
        e=readdir(dir);
        if (!e) { if (errno) goto done; break; }
        if (!portable(e->d_name)) continue;
        char path[448],name[NAME]={0};
        strcpy(name,e->d_name);
        struct stat st;
        if (join(path,root,name) || stat(path,&st) || !S_ISREG(st.st_mode) || st.st_size<0 ||
            (uint64_t)ftell(tx.file)+st.st_size+92>ARCHIVE_LIMIT) goto done;
        uint32_t left=st.st_size;
        if (put(tx.file,name,NAME,&crc) || put(tx.file,&left,4,&crc)) goto done;
        FILE *src=fopen(path,"rb");
        if (!src) goto done;
        while (left) {
            unsigned n=left>CHUNK?CHUNK:left;
            if (fread(buf,1,n,src)!=n || put(tx.file,buf,n,&crc)) break;
            left-=n;
        }
        fclose(src);
        if (left) goto done;
        settings+=!strcmp(name,"app_state.cfg");
    }
    if (settings==1 && !put(tx.file,(char[NAME+4]){0},NAME+4,&crc) &&
        fwrite(&crc,4,1,tx.file)==1) rc=file_commit_finish(&tx);
done:
    if (tx.file) file_commit_abort(&tx);
    closedir(dir);
    free(buf);
    return rc;
}

static int read_archive(const char *file,const char *root) {
    FILE *src=fopen(file,"rb");
    if (!src) return -1;
    char *buf=malloc(CHUNK);
    int rc=-1,settings=0;
    uint32_t crc=0,expected;
    file_commit_t tx={0};
    if (!buf || fread(buf,1,8,src)!=8 || memcmp(buf,MAGIC,8)) goto done;
    crc=upload_crc(crc,buf,8);
    for (int i=0;i<50000;i++) {
        char name[NAME],path[448];
        uint32_t left;
        if (fread(name,1,NAME,src)!=NAME || name[NAME-1] || fread(&left,4,1,src)!=1 ||
            (uint64_t)ftell(src)+left+4>ARCHIVE_LIMIT) goto done;
        crc=upload_crc(crc,name,NAME);
        crc=upload_crc(crc,&left,4);
        if (!name[0]) {
            if (!left && settings==1 && fread(&expected,4,1,src)==1 && crc==expected &&
                fgetc(src)==EOF && !ferror(src)) rc=0;
            break;
        }
        if (!portable(name)) goto done;
        int config=!strcmp(name,"app_state.cfg");
        if (config && (!left || left>=APP_PERSISTENCE_TEXT_MAX || ++settings!=1)) goto done;
        if (root && (join(path,root,name) || file_commit_begin(&tx,path))) goto done;
        while (left) {
            unsigned n=left>CHUNK?CHUNK:left;
            if (fread(buf,1,n,src)!=n) goto done;
            crc=upload_crc(crc,buf,n);
            if (config) {
                app_persisted_state_t snapshot;
                buf[n]=0;
                if (strlen(buf)!=n || app_persistence_decode(buf,&snapshot)) goto done;
            }
            if (root && fwrite(buf,1,n,tx.file)!=n) goto done;
            left-=n;
        }
        if (root && file_commit_finish(&tx)) goto done;
    }
done:
    if (tx.file) file_commit_abort(&tx);
    free(buf);
    fclose(src);
    return rc;
}

int archive_validate(const char *input) { return read_archive(input,NULL); }

/* Recovery runs at boot before opening any reader state. Only remove names
 * from the allowlist. Leave books, exports, caches and platform data alone. */
static int clear_state(const char *root) {
    DIR *dir=opendir(root);
    if (!dir) return -1;
    struct dirent *entry;
    int rc=0;
    for (;;) {
        errno=0;
        entry=readdir(dir);
        if (!entry) { if (errno) rc=-1; break; }
        if (!portable(entry->d_name)) continue;
        char path[448];
        if (join(path,root,entry->d_name) || unlink(path)) { rc=-1; break; }
    }
    closedir(dir);
    return rc;
}

int archive_recover(const char *root,const char *undo) {
    char marker[448];
    if (join(marker,root,"restore.pending")) return -1;
    if (file_commit_recover(marker)) return -1;
    if (access(marker,F_OK)) return errno==ENOENT?0:-1;
    if (archive_validate(undo) || clear_state(root) || read_archive(undo,root) || unlink(marker))
        return -1;
    return 0;
}

int archive_restore(const char *root,const char *input,const char *undo) {
    char marker[448];
    if (!strcmp(input,undo) || archive_recover(root,undo) || archive_validate(input) ||
        join(marker,root,"restore.pending") || archive_create(root,undo) || archive_validate(undo)) return -1;
    file_commit_t tx;
    if (file_commit_begin(&tx,marker)) return -1;
    if (fputs("1",tx.file)<0) { file_commit_abort(&tx); return -1; }
    if (file_commit_finish(&tx)) return -1;
    if (!clear_state(root) && !read_archive(input,root) && !unlink(marker)) return 0;
    (void)archive_recover(root,undo);
    return -1;
}
