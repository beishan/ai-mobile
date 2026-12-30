#include "ui/reader_image.h"
#include "ui/page_internal.h"
#include "app/epub_reader.h"
#include "app/reader_library.h"
#include "platform/storage_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp32s3/rom/tjpgd.h"
#define CUSTOM_IMAGE "/sdcard/sleep.jpg"
#else
#ifdef USE_TURBOJPEG
#include <turbojpeg.h>
#endif
#define CUSTOM_IMAGE "out/sleep.jpg"
#endif

#if defined(ESP_PLATFORM) || defined(USE_TURBOJPEG)
typedef struct {
    gfx_framebuffer_t *fb;
    const unsigned char *data;
    size_t left;
    int w, h, x, y, width, height;
} image_t;

static int fit(image_t *im, int w, int h, int left,int top,int width,int height) {
    if (w < 1 || h < 1 || w > 8192 || h > 8192 || w*h > 16000000) return 0;
    im->w = w;
    im->h = h;
    im->width = width;
    im->height = width*h/w;
    if (im->height > height) {
        im->height = height;
        im->width = height*w/h;
    }
    im->x = left+(width-im->width)/2;
    im->y = top + (height - im->height)/2;
    return im->width && im->height;
}

static void pixel(image_t *im, int x, int y, int lum) {
    static const int dither[16] = {0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    for (int dy = y*im->height/im->h; dy < (y+1)*im->height/im->h; ++dy)
        for (int dx = x*im->width/im->w; dx < (x+1)*im->width/im->w; ++dx)
            gfx_set_pixel(im->fb, im->x+dx, im->y+dy,
                          lum < 8 + 16*dither[(dy%4)*4 + dx%4] ? GFX_BLACK : GFX_WHITE);
}
#endif

#ifdef ESP_PLATFORM
static UINT get_bytes(JDEC *jd, BYTE *out, UINT n) {
    image_t *im = jd->device;
    if (n > im->left) n = im->left;
    if (out) memcpy(out, im->data, n);
    im->left -= n;
    im->data += n;
    return n;
}

static UINT draw_block(JDEC *jd, void *data, JRECT *r) {
    image_t *im = jd->device;
    const unsigned char *p = data;
    for (int y = r->top; y <= r->bottom; y++) {
        for (int x = r->left; x <= r->right; x++, p+=3)
            pixel(im, x, y, (77*p[0] + 150*p[1] + 29*p[2]) >> 8);
    }
    return 1;
}
#endif

static int jpeg_box(gfx_framebuffer_t *fb,const unsigned char *data,size_t n,int x,int y,int width,int h) {
    if (!fb || !data || n < 4 || n > 2097152 || y < 0 || h <= 0 || y > GFX_HEIGHT-h) return 0;
    int ok = 0;
#ifdef ESP_PLATFORM
    image_t im = {.fb=fb, .data=data, .left=n};
    JDEC decoder;
    void *pool = malloc(4096);
    if (pool && jd_prepare(&decoder, get_bytes, pool, 4096, &im) == JDR_OK &&
        fit(&im, decoder.width, decoder.height,x,y,width,h))
        ok = jd_decomp(&decoder, draw_block, 0) == JDR_OK;
    free(pool);
#elif defined(USE_TURBOJPEG)
    image_t im = {.fb=fb};
    tjhandle jpeg = tjInitDecompress();
    int w, height, sub, cs;
    if (jpeg && !tjDecompressHeader3(jpeg, data, n, &w, &height, &sub, &cs) &&
        fit(&im, w,height,x,y,width,h)) {
        unsigned char *gray = malloc((size_t)w*height);
        if (gray && !tjDecompress2(jpeg, data, n, gray, w, 0, height, TJPF_GRAY, 0)) {
            for (int i = 0; i < height; ++i)
                for (int j = 0; j < w; ++j) pixel(&im, j, i, gray[i*w+j]);
            ok = 1;
        }
        free(gray);
    }
    if (jpeg) tjDestroy(jpeg);
#endif
    if (!ok) gfx_fill_rect(fb,x,y,width,h,GFX_WHITE);
    return ok;
}

int reader_draw_jpeg(gfx_framebuffer_t *fb,const unsigned char *data,size_t n,int y,int h) {
    return jpeg_box(fb,data,n,0,y,GFX_WIDTH,h);
}

/* Cache a screen of monochrome thumbnails. A failed JPEG falls back to the
 * document cover and is not decoded again on every cursor move. */
int reader_thumbnail(gfx_framebuffer_t *fb,int book,int x,int y) {
    enum { W=112,H=144 };
    typedef struct { uint32_t id; int valid; unsigned char bits[H][W/8]; } thumb_t;
    static thumb_t *cache;
    static unsigned next;
    uint32_t id=reader_library_book_id(book);
    const reader_book_t *info=reader_library_book(book);
    if (!info || strcmp(info->file_type,"EPUB")) return 0;
    if (!cache) cache=calloc(APP_BOOK_COUNT,sizeof(*cache));
    if (!cache) return 0;
    for (int i=0;i<APP_BOOK_COUNT;i++) {
        thumb_t *t=cache+i;
        if (t->id!=id) continue;
        if (t->valid) for (int j=0;j<H;j++) for (int k=0;k<W;k++)
            gfx_set_pixel(fb,x+k,y+j,t->bits[j][k/8]&(1u<<(k%8))?GFX_BLACK:GFX_WHITE);
        return t->valid;
    }
    thumb_t *t=cache+(next++%APP_BOOK_COUNT);
    memset(t,0,sizeof(*t));
    t->id=id;
    unsigned char *data=NULL;
    size_t n=0;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    epub_images(reader_library_book_path(book),0,&data,&n);
    storage_io_unlock();
    gfx_fill_rect(fb,x,y,W,H,GFX_WHITE);
    t->valid=jpeg_box(fb,data,n,x,y,W,H);
    free(data);
    if (t->valid) for (int j=0;j<H;j++) for (int k=0;k<W;k++)
        if (gfx_get_pixel(fb,x+k,y+j)==GFX_BLACK) t->bits[j][k/8]|=1u<<(k%8);
    return t->valid;
}

int reader_draw_image(gfx_framebuffer_t *fb, int book, int index, int y, int h) {
    unsigned char *data = NULL;
    size_t size = 0;
    storage_io_lock(STORAGE_IO_FOREGROUND);
    if (book < 0) {
        FILE *f = fopen(CUSTOM_IMAGE, "rb");
        if (f) {
            if (!fseek(f, 0, SEEK_END)) {
                long n = ftell(f);
                if (n > 0 && n <= 2097152 && !fseek(f, 0, SEEK_SET)) {
                    data = malloc((size_t)n);
                    if (data && fread(data, 1, (size_t)n, f) == (size_t)n) size = n;
                }
            }
            fclose(f);
        }
    } else {
        epub_images(reader_library_book_path(book), index, &data, &size);
    }
    storage_io_unlock();
    int ok = reader_draw_jpeg(fb, data, size, y, h);
    free(data);
    return ok;
}

void reader_screensaver(gfx_framebuffer_t *fb, const app_state_t *a) {
    if (!a->screensaver) return;
    gfx_clear(fb, GFX_WHITE);
    if (a->screensaver == 2 && !a->reader_library_loading &&
        reader_draw_image(fb, a->current_book, 0, 0, GFX_HEIGHT)) return;
    if (a->screensaver == 3 && reader_draw_image(fb, -1, 0, 0, GFX_HEIGHT)) return;
    char text[32];
    ui_format_time(text, sizeof(text));
    font_draw_text_aligned_builtin(48, fb, 0, 340, GFX_WIDTH, text, FONT_ALIGN_CENTER, GFX_BLACK);
    font_draw_text_aligned_builtin(20, fb, 0, 442, GFX_WIDTH, "休眠时间", FONT_ALIGN_CENTER, GFX_BLACK);
}
