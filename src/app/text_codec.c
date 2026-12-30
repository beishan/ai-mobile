#include "app/text_codec.h"
#include "platform/file_commit.h"
#include "platform/storage_io.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <errno.h>
#include "app/gb_table.h"

static char preferences[324];
void codec_init(const char *dir) {
    preferences[0]=0;
    if (dir && strlen(dir)<300) snprintf(preferences,sizeof(preferences),"%s/encoding.dat",dir);
}

int codec_mode(uint32_t id) {
    if (!preferences[0]) return TEXT_AUTO;
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *f=fopen(preferences,"r");
    unsigned book,mode,result=0;
    if (f) {
        while (fscanf(f,"%8x %u",&book,&mode)==2)
            if (book==id && mode<TEXT_MODES) result=mode;
        fclose(f);
    }
    storage_io_unlock();
    return (int)result;
}

int codec_set(uint32_t id,int mode) {
    if (!id || !preferences[0] || mode<0 || mode>=TEXT_MODES) return -1;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    file_commit_t tx;
    int rc=-1;
    if (!file_commit_begin(&tx,preferences)) {
        FILE *f=fopen(preferences,"r");
        unsigned book,old;
        int ok=f || errno==ENOENT;
        if (f) {
            while (fscanf(f,"%8x %u",&book,&old)==2)
                if (book!=id) fprintf(tx.file,"%08x %u\n",book,old);
            ok=!ferror(f);
            fclose(f);
        }
        if (mode) fprintf(tx.file,"%08x %d\n",(unsigned)id,mode);
        if (ok) rc=file_commit_finish(&tx);
        else file_commit_abort(&tx);
    }
    storage_io_unlock();
    return rc;
}

static int detect(const unsigned char *b,size_t n) {
    if (n>=2 && b[0]==255 && b[1]==254) return TEXT_LE;
    if (n>=2 && b[0]==254 && b[1]==255) return TEXT_BE;
    size_t odd=0,even=0;
    for (size_t i=0;i<n;i++) if (!b[i]) { if (i%2) odd++; else even++; }
    if (n>=4 && odd>n/6 && !even) return TEXT_LE;
    if (n>=4 && even>n/6 && !odd) return TEXT_BE;
    for (size_t i=0;i<n;) {
        int a=b[i++];
        if (a<128) continue;
        if (a<194 || a>244) return TEXT_GB;
        int need=a<224?1:a<240?2:3;
        while (need-- && i<n) if ((b[i++]&192)!=128) return TEXT_GB;
    }
    return TEXT_UTF8;
}

static int gb(FILE *in,int a) {
    if (a<128) return a;
    if (a==128) return 0x20ac;
    if (a==255) return -1;
    int b=fgetc(in);
    if (b>=64 && b<=254 && b!=127)
        return pairs[(a-129)*190+b-64-(b>127)];
    if (b<48 || b>57) return -1;
    int c=fgetc(in),d=fgetc(in);
    if (c<129 || c>254 || d<48 || d>57) return -1;
    uint32_t pointer=(((a-129)*10+b-48)*126+c-129)*10+d-48;
    size_t lo=0,hi=sizeof(runs)/sizeof(*runs);
    while (lo+1<hi) {
        size_t mid=(lo+hi)/2;
        if (runs[mid][0]<=pointer) lo=mid;
        else hi=mid;
    }
    return runs[lo][1]?(int)(runs[lo][1]+pointer-runs[lo][0]):-1;
}

static int unit(FILE *in,int first,int mode) {
    int second=fgetc(in);
    if (first<0 || second<0) return -1;
    return mode==TEXT_BE?first*256+second:second*256+first;
}

static int emit(FILE *f,int cp) {
    if (cp<=0 || cp>0x10ffff || (cp>=0xd800 && cp<=0xdfff)) return -1;
    if (cp<128) return fputc(cp,f)==EOF?-1:0;
    int shift=cp<2048?6:cp<65536?12:18;
    int prefix=shift==6?192:shift==12?224:240;
    if (fputc(prefix|(cp>>shift),f)==EOF) return -1;
    while (shift) {
        shift-=6;
        if (fputc(128|((cp>>shift)&63),f)==EOF) return -1;
    }
    return 0;
}

/* An empty target means read the original UTF-8 file directly. */
int codec_prepare(const char *path,uint32_t id,const char *dir,char *target,size_t size) {
    int mode=codec_mode(id),rc=-1;
    unsigned char *b=malloc(8192);
    storage_io_lock(STORAGE_IO_BACKGROUND);
    FILE *in=fopen(path,"rb");
    if (!in || !b) goto done;
    size_t n=fread(b,1,8192,in);
    if (!n || ferror(in)) goto done;
    if (!mode) mode=detect(b,n);
    int skip=mode==TEXT_UTF8 && n>=3 && !memcmp(b,"\xef\xbb\xbf",3)?3:
        n>=2 && ((mode==TEXT_LE && b[0]==255 && b[1]==254) ||
                 (mode==TEXT_BE && b[0]==254 && b[1]==255))?2:0;
    if (mode==TEXT_UTF8 && !skip) { target[0]=0; rc=0; goto done; }
#ifndef ESP_PLATFORM
    if (!strcmp(dir,"out/.epub_cache")) (void)mkdir("out",0777);
#endif
    (void)mkdir(dir,0777);
    if (snprintf(target,size,"%s/%08x.u%d",dir,(unsigned)id,mode)>=(int)size) goto done;
    struct stat st;
    if (!stat(target,&st) && st.st_size>0) { rc=0; goto done; }
    file_commit_t tx;
    if (fseek(in,skip,SEEK_SET) || file_commit_begin(&tx,target)) goto done;
    int ok=1;
    if (mode==TEXT_UTF8) {
        while ((n=fread(b,1,8192,in))) if (fwrite(b,1,n,tx.file)!=n) { ok=0; break; }
    } else {
        int a;
        while ((a=fgetc(in))!=EOF) {
            int cp=mode==TEXT_GB?gb(in,a):unit(in,a,mode);
            if (cp>=0xd800 && cp<=0xdbff) {
                int low=unit(in,fgetc(in),mode);
                cp=low>=0xdc00 && low<=0xdfff?65536+(cp-0xd800)*1024+low-0xdc00:-1;
            }
            if (emit(tx.file,cp)) { ok=0; break; }
        }
    }
    if (ok && !ferror(in) && ftell(tx.file)>0) rc=file_commit_finish(&tx);
    else file_commit_abort(&tx);
done:
    if (in) fclose(in);
    free(b);
    storage_io_unlock();
    return rc;
}
