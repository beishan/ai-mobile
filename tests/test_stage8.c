#define _DARWIN_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "app/archive.h"
#include "app/app_persistence.h"
#include "app/notes.h"
#include "app/shelf.h"
#include "app/text_codec.h"
#include "app/reader_library.h"
#include "app/reading_position.h"
#include "app/book_search.h"
#include "platform/resume.h"
#include "font/font.h"
#include <assert.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

static void write_bytes(const char *name,const void *p,size_t n) {
    FILE *f=fopen(name,"wb");
    assert(f && fwrite(p,1,n,f)==n && !fclose(f));
}

static void check_bytes(const char *name,const char *text) {
    char data[256]={0};
    FILE *f=fopen(name,"rb");
    assert(f && fread(data,1,sizeof(data)-1,f)==strlen(text) && !strcmp(data,text));
    assert(!fclose(f));
}

static void clean(const char *dir) {
    DIR *d=opendir(dir);
    assert(d);
    struct dirent *e;
    while ((e=readdir(d))) {
        if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
        char path[640];
        assert(snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)<(int)sizeof(path));
        struct stat st;
        assert(!lstat(path,&st));
        if (S_ISDIR(st.st_mode)) { clean(path); assert(!rmdir(path)); }
        else assert(!unlink(path));
    }
    closedir(d);
}

static void backup_test(void) {
    assert(!mkdir("state",0700));
    app_state_t app;
    app_init(&app);
    app.goal_index=3;
    assert(!app_persistence_save_app_file("state/app_state.cfg",&app));
    write_bytes("state/platform.cfg","private",7);
    write_bytes("state/reading-000000ab.dat","progress",8);
    write_bytes("state/activity.dat","activity",8);
    assert(!archive_create("state","copy.air") && !archive_validate("copy.air"));
    assert(archive_restore("state","copy.air","missing/undo.air")<0);
    check_bytes("state/activity.dat","activity");
    assert(!unlink("state/platform.cfg"));
    for (int i=0;i<100;i++) {
        write_bytes("state/activity.dat","other",5);
        assert(!archive_restore("state","copy.air","undo.air"));
        check_bytes("state/activity.dat","activity");
        check_bytes("state/reading-000000ab.dat","progress");
        assert(access("state/platform.cfg",F_OK)!=0);
    }
    write_bytes("state/restore.pending","1",1);
    write_bytes("state/activity.dat","power loss",10);
    assert(!archive_recover("state","undo.air"));
    check_bytes("state/activity.dat","other");
    FILE *f=fopen("copy.air","r+b");
    assert(f && !fseek(f,-1,SEEK_END));
    int byte=fgetc(f);
    assert(!fseek(f,-1,SEEK_END) && fputc(byte^1,f)!=EOF && !fclose(f));
    assert(archive_restore("state","copy.air","undo.air")<0);
    check_bytes("state/activity.dat","other");
    assert(!app_persistence_load_app_file("state/app_state.cfg",&app) && app.goal_index==3);
    puts("100 backup restores, credential exclusion, CRC rollback and boot recovery passed");
}

static void codecs(void) {
    static const char *data[]={"中文","中文","\xef\xbb\xbf中文","\xd6\xd0\xce\xc4",
        "\xff\xfe\x2d\x4e\x87\x65","\xfe\xff\x4e\x2d\x65\x87","\x90\x30\x81\x30",
        "\xff\xfe\x00\xd8\x00\xdc","\xfe\xff\xd8\x00\xdc\x00"};
    codec_init("state");
    for (unsigned i=0;i<sizeof(data)/sizeof(data[0]);i++) {
        char path[96];
        char name[36];
        snprintf(name,sizeof(name),"test%u.txt",i);
        write_bytes(name,data[i],i>=7?6:strlen(data[i]));
        assert(!codec_prepare(name,100+i,"cache",path,sizeof(path)));
        check_bytes(path[0]?path:name,i>=6?"𐀀":"中文");
        if (i<6) {
            assert(!reader_library_load_book_file(0,name));
            assert(!strcmp(reader_library_page_text(0,0),"中文"));
            book_search_t search;
            search_begin(&search,"中文");
            while (!search_step(&search,0)) {}
            assert(search.count==1 && search.pages[0]==0);
        }
    }
    assert(!codec_set(10,TEXT_BE) && codec_mode(10)==TEXT_BE);
    assert(!codec_set(10,TEXT_AUTO) && !codec_mode(10));
    assert(!mkdir("shelf",0700) && !mkdir("shelf/小说",0700) && !mkdir("shelf/小说/科幻",0700));
    write_bytes("shelf/小说/科幻/一.txt","book",4);
    assert(reader_library_load_directory("shelf")==1);
    assert(!strcmp(shelf_folder(0),"小说/科幻"));
    uint32_t id=reader_library_book_id(0);
    reader_library_test_fail_growth();
    assert(reader_library_load_directory("shelf")<0 && reader_library_book_id(0)==id);
    assert(!strcmp(reader_library_page_text(0,0),"book"));
    assert(reader_library_find_id(id)==0 && reader_library_find_id(0)==-1);
    assert(!rename("shelf/小说/科幻/一.txt","shelf/new.txt"));
    assert(reader_library_load_directory("shelf")==1 && reader_library_book_id(0)==id);
    assert(book_relative_path("小说/科幻/一.txt",0) && !book_relative_path("../x.txt",0));
    assert(!book_relative_path("x//a.txt",0) && !book_relative_path("a/../b.txt",0));
    puts("UTF-8, BOM, GBK/GB2312, GB18030, UTF-16 LE/BE, supplementary text, nested shelf and rename passed");
}

static void notes_test(void) {
    note_t n={.book=3,.offset=8,.page=1,.excerpt="legacy"};
    write_bytes("state/notes.dat",&n,657);
    notes_init("state");
    assert(notes_get(3,0,&n)==1 && !strcmp(n.excerpt,"legacy"));
    for (int i=0;i<10000;i++) {
        n.book=10+i%10;
        n.offset=i+1;
        assert(!notes_add(&n));
    }
    assert(notes_get(10,999,&n)==1000 && n.offset==9991);
    uint32_t id=n.id;
    assert(!notes_update(id,10,"edited","tag",1,0));
    assert(!notes_update(1,3,"","",0,1));
    FILE *f=fopen("state/notes.log","ab");
    assert(f && fputs("partial",f)>=0 && !fclose(f));
    notes_init("state");
    assert(notes_get(0,0,NULL)==10000);
    assert(notes_get(10,999,&n)==1000 && n.id==id && n.favorite && !strcmp(n.tags,"tag"));
    assert(notes_batch(9999,&n,1)==1);
    unsigned char marked[2];
    notes_marks(10,1,marked,12);
    assert(marked[0]==0x3f && marked[1]==0x0c);
    puts("10000 notes, legacy migration, edit, delete, tags, paging and torn log recovery passed");
}

static int64_t now(void) { return 1; }
static int receive(void *ctx,char *block,int length) {
    if (!*(int *)ctx) return -1;
    memset(block,'X',length);
    return length;
}

static void transfers(void) {
    char bytes[256];
    memset(bytes,'X',sizeof(bytes));
    int online=1;
    upload_stream_t stream={&online,receive,now,2,-9};
    upload_reply_t reply;
    for (int i=0;i<100;i++) {
        upload_request_t req={256,upload_crc(0,bytes,256),0,1};
        assert(!resume_upload("b.txt",req,&stream,128,UINT64_MAX,&reply));
        req.offset=128;
        online=0;
        assert(resume_upload("b.txt",req,&stream,128,UINT64_MAX,&reply)<0);
        online=1;
        assert(!resume_upload("b.txt",req,NULL,0,UINT64_MAX,&reply) && reply.offset==128);
        assert(!resume_upload("b.txt",req,&stream,128,UINT64_MAX,&reply) && reply.published);
        req.offset=256;
        assert(!resume_upload("b.txt",req,NULL,0,UINT64_MAX,&reply) && reply.published);
    }
    upload_request_t req={256,upload_crc(0,bytes,256),0,1};
    assert(resume_upload("b.txt",req,&stream,128,0,&reply)==-2);
    assert(!resume_upload("b.txt",req,&stream,128,UINT64_MAX,&reply));
    assert(upload_pending_bytes(".")==128 && !upload_discard("b.txt") && !upload_pending_bytes("."));
    puts("100 interrupted transfers, lost final responses and temporary file reclamation passed");
}

/* Measure CPU time separately from the correctness tests. Use a fresh
 * directory and report the cold scan separately from five warm scans. */
static void benchmark(void) {
    reading_history_init(".");
    for (int i=0;i<5000;i++) {
        char name[32],body[32];
        snprintf(name,sizeof(name),"book%d.txt",i);
        snprintf(body,sizeof(body),"book %d",i);
        write_bytes(name,body,strlen(body));
    }
    double warm[5];
    for (int i=0;i<=5;i++) {
        clock_t start=clock();
        assert(reader_library_load_directory(".")==5000);
        double ms=1000.0*(clock()-start)/CLOCKS_PER_SEC;
        if (!i) { printf("5000 books, cold %.1f ms",ms); continue; }
        int j=i-1;
        while (j && warm[j-1]>ms) { warm[j]=warm[j-1]; j--; }
        warm[j]=ms;
    }
    printf(", warm median %.1f ms CPU time over five scans\n",warm[2]);
}

int main(int argc,char **argv) {
    font_t font;
    assert(font_load_default(&font));
    char dir[]="out/stage8-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    if (argc==2 && !strcmp(argv[1],"--benchmark")) benchmark();
    else {
        backup_test();
        codecs();
        notes_test();
        transfers();
    }
    clean(".");
    assert(!chdir("../..") && !rmdir(dir));
    return 0;
}
