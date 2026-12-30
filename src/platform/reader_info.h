#ifndef READER_INFO_H
#define READER_INFO_H
#define INFO_ROWS 13
typedef struct { char rows[INFO_ROWS][88]; } reader_info_t;
void reader_info_read(reader_info_t *info, int storage);
void reader_info_power(int percent, int mv);
#endif
