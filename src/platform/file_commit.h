#ifndef FILE_COMMIT_H
#define FILE_COMMIT_H

#include <stdio.h>

/* Caller serializes writers. The original stays readable until commit. */
typedef struct {
    const char *path;
    char staging[544];
    char backup[544];
    FILE *file;
} file_commit_t;

int file_commit_begin(file_commit_t *tx, const char *path);
int file_commit_publish(const char *path, const char *source);
int file_commit_finish(file_commit_t *tx);
void file_commit_abort(file_commit_t *tx);
int file_commit_recover(const char *path);
void file_commit_recover_directory(const char *directory);
#endif
