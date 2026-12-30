#ifndef READER_ARCHIVE_H
#define READER_ARCHIVE_H
#define ARCHIVE_LIMIT (64U*1024*1024)
/* Only portable reader state is allowed. Caller serializes I/O. */
int archive_create(const char *root,const char *output);
int archive_validate(const char *input);
int archive_restore(const char *root,const char *input,const char *undo);
int archive_recover(const char *root,const char *undo);
#endif
