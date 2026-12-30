#include "platform/file_commit.h"

#include <dirent.h>
#include <errno.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define STAGING ".ai-part"
#define BACKUP ".ai-old"

static int paths(file_commit_t *tx, const char *path) {
    if (!path || strlen(path) + sizeof(STAGING) > sizeof(tx->staging)) return -1;
    tx->path = path;
    tx->file = NULL;
    snprintf(tx->staging, sizeof(tx->staging), "%s%s", path, STAGING);
    snprintf(tx->backup, sizeof(tx->backup), "%s%s", path, BACKUP);
    return 0;
}

static int remove_if_present(const char *name) {
    return unlink(name) == 0 || errno == ENOENT ? 0 : -1;
}

static int recover(file_commit_t *tx) {
    struct stat st;
    if (stat(tx->backup, &st) == 0) {
        if (stat(tx->path, &st) != 0) {
            if (errno != ENOENT || rename(tx->backup, tx->path) != 0) return -1;
        } else if (remove_if_present(tx->backup) != 0) return -1;
    } else if (errno != ENOENT) return -1;
    return remove_if_present(tx->staging);
}

int file_commit_recover(const char *path) {
    file_commit_t tx;
    return paths(&tx, path) == 0 ? recover(&tx) : -1;
}

void file_commit_recover_directory(const char *directory) {
    DIR *dir = opendir(directory);
    if (!dir) return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char path[512];
        const char *suffix = strrchr(entry->d_name, '.');
        if (!suffix || (strcmp(suffix, BACKUP) && strcmp(suffix, STAGING))) continue;
        int len = (int)(suffix - entry->d_name);
        if (len <= 0 || snprintf(path, sizeof(path), "%s/%.*s", directory, len,
                                 entry->d_name) >= (int)sizeof(path)) continue;
        const char *ext = strrchr(path, '.');
        if (ext && (!strcasecmp(ext, ".txt") || !strcasecmp(ext, ".epub") ||
                    !strcasecmp(ext, ".bin"))) (void)file_commit_recover(path);
    }
    closedir(dir);
}

int file_commit_begin(file_commit_t *tx, const char *path) {
    if (paths(tx, path) != 0 || recover(tx) != 0) return -1;
    tx->file = fopen(tx->staging, "wb");
    return tx->file ? 0 : -1;
}

void file_commit_abort(file_commit_t *tx) {
    if (tx->file) fclose(tx->file);
    tx->file = NULL;
    unlink(tx->staging);
}

static int publish(file_commit_t *tx);

int file_commit_publish(const char *path, const char *source) {
    file_commit_t tx;
    if (paths(&tx, path) || recover(&tx) || rename(source, tx.staging)) return -1;
    return publish(&tx);
}

int file_commit_finish(file_commit_t *tx) {
    if (!tx->file) return -1;
    int failed = ferror(tx->file) || fflush(tx->file) || fsync(fileno(tx->file));
    if (fclose(tx->file) != 0) failed = 1;
    tx->file = NULL;
    if (failed) { file_commit_abort(tx); return -1; }
    return publish(tx);
}

static int publish(file_commit_t *tx) {
    /* FAT cannot replace an existing destination with rename(). */
    int moved = rename(tx->path, tx->backup) == 0;
    if (!moved && errno != ENOENT) goto abort;
    if (rename(tx->staging, tx->path) != 0) {
        if (moved) (void)rename(tx->backup, tx->path);
        goto abort;
    }
    if (moved) unlink(tx->backup);
    return 0;
abort:
    file_commit_abort(tx);
    return -1;
}
