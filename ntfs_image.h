#ifndef NTFS_IMAGE_H
#define NTFS_IMAGE_H

#include "spo_stream.h"

#include <stddef.h>

#define NTFS_NAME_MAX 128
#define NTFS_PATH_MAX 512

typedef struct NtfsEntry {
    unsigned long long record_id;
    unsigned long long parent_id;
    unsigned long long size;
    int is_dir;
    char name[NTFS_NAME_MAX];
} NtfsEntry;

typedef struct NtfsImage {
    SpoImageDevice device;
    unsigned int bytes_per_sector;
    unsigned int sectors_per_cluster;
    unsigned int cluster_size;
    unsigned int record_size;
    unsigned long long mft_lcn;
    unsigned long long root_record;
} NtfsImage;

typedef int (*NtfsEntryVisitor)(const NtfsEntry *entry, void *ctx);

int ntfs_open(NtfsImage *image, const char *path);
void ntfs_close(NtfsImage *image);
int ntfs_get_entry(NtfsImage *image, unsigned long long record_id, NtfsEntry *entry);
int ntfs_find_child(NtfsImage *image, unsigned long long dir_id, const char *name,
                    NtfsEntry *entry);
int ntfs_visit_dir(NtfsImage *image, unsigned long long dir_id, NtfsEntryVisitor visitor,
                   void *ctx);
int ntfs_read_file(NtfsImage *image, unsigned long long record_id, SpoStream *out);

#endif
