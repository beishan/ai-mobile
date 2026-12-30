#ifndef READER_TEXT_CODEC_H
#define READER_TEXT_CODEC_H
#include <stdint.h>
#include <stddef.h>
enum { TEXT_AUTO, TEXT_UTF8, TEXT_GB, TEXT_LE, TEXT_BE, TEXT_MODES };
void codec_init(const char *state);
int codec_mode(uint32_t id);
int codec_set(uint32_t id,int mode);
int codec_prepare(const char *path,uint32_t id,const char *dir,char *target,size_t size);
#endif
