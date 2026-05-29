#include "ntfs_image.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NTFS_ATTR_FILE_NAME 0x30u
#define NTFS_ATTR_DATA 0x80u
#define NTFS_ATTR_INDEX_ROOT 0x90u
#define NTFS_ATTR_END 0xffffffffu
#define NTFS_ROOT_RECORD 5ull

static unsigned int rd16(const unsigned char *p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned int rd32(const unsigned char *p) {
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static unsigned long long rd64(const unsigned char *p) {
    unsigned long long lo = rd32(p);
    unsigned long long hi = rd32(p + 4);
    return lo | (hi << 32);
}

static unsigned int align8(unsigned int value) {
    return (value + 7u) & ~7u;
}

static int ascii_equal_fold(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void utf16le_to_ascii(const unsigned char *src, unsigned int chars, char *dst,
                             size_t dst_size) {
    size_t i;
    size_t limit = dst_size == 0u ? 0u : dst_size - 1u;
    for (i = 0u; i < chars && i < limit; ++i) {
        unsigned int lo = src[i * 2u];
        unsigned int hi = src[i * 2u + 1u];
        dst[i] = hi == 0u && lo >= 32u && lo < 127u ? (char)lo : '?';
    }
    if (dst_size > 0u) {
        dst[i] = '\0';
    }
}

static int ntfs_read_record(NtfsImage *image, unsigned long long record_id,
                            unsigned char *record) {
    unsigned long long mft_offset = image->mft_lcn * image->cluster_size;
    unsigned long long offset = mft_offset + record_id * image->record_size;
    return spo_device_read_exact(&image->device, offset, record, image->record_size) &&
           memcmp(record, "FILE", 4u) == 0;
}

typedef struct AttrView {
    const unsigned char *attr;
    const unsigned char *value;
    unsigned int length;
    unsigned int value_length;
    int nonresident;
} AttrView;

static int find_attr(const unsigned char *record, unsigned int record_size,
                     unsigned int wanted_type, AttrView *view) {
    unsigned int pos = rd16(record + 20);
    while (pos + 16u < record_size) {
        const unsigned char *attr = record + pos;
        unsigned int type = rd32(attr);
        unsigned int length = rd32(attr + 4);
        if (type == NTFS_ATTR_END || length == 0u || pos + length > record_size) {
            return 0;
        }
        if (type == wanted_type) {
            memset(view, 0, sizeof(*view));
            view->attr = attr;
            view->length = length;
            view->nonresident = attr[8] != 0u;
            if (!view->nonresident) {
                unsigned int value_length = rd32(attr + 16);
                unsigned int value_offset = rd16(attr + 20);
                if (value_offset + value_length > length) {
                    return 0;
                }
                view->value = attr + value_offset;
                view->value_length = value_length;
            }
            return 1;
        }
        pos += align8(length);
    }
    return 0;
}

static void parse_file_name_value(const unsigned char *value, unsigned int value_length,
                                  NtfsEntry *entry) {
    unsigned int name_chars;
    if (value_length < 66u) {
        return;
    }
    entry->parent_id = rd64(value) & 0x0000ffffffffffffull;
    entry->size = rd64(value + 48);
    entry->is_dir = (rd32(value + 56) & 0x10000000u) != 0u;
    name_chars = value[64];
    if (66u + name_chars * 2u > value_length) {
        name_chars = (value_length - 66u) / 2u;
    }
    utf16le_to_ascii(value + 66, name_chars, entry->name, sizeof(entry->name));
}

int ntfs_open(NtfsImage *image, const char *path) {
    unsigned char boot[512];
    signed char record_clusters;

    if (image == NULL || path == NULL) {
        return 0;
    }
    memset(image, 0, sizeof(*image));
    if (!spo_device_open(&image->device, path)) {
        return 0;
    }
    if (!spo_device_read_exact(&image->device, 0u, boot, sizeof(boot))) {
        ntfs_close(image);
        return 0;
    }
    if (memcmp(boot + 3, "NTFS    ", 8u) != 0) {
        ntfs_close(image);
        return 0;
    }
    image->bytes_per_sector = rd16(boot + 11);
    image->sectors_per_cluster = boot[13];
    image->cluster_size = image->bytes_per_sector * image->sectors_per_cluster;
    image->mft_lcn = rd64(boot + 48);
    record_clusters = (signed char)boot[64];
    if (image->cluster_size == 0u || image->mft_lcn == 0u) {
        ntfs_close(image);
        return 0;
    }
    if (record_clusters < 0) {
        image->record_size = 1u << (unsigned int)(-record_clusters);
    } else {
        image->record_size = image->cluster_size * (unsigned int)record_clusters;
    }
    if (image->record_size < 512u || image->record_size > 4096u) {
        ntfs_close(image);
        return 0;
    }
    image->root_record = NTFS_ROOT_RECORD;
    return 1;
}

void ntfs_close(NtfsImage *image) {
    if (image != NULL) {
        spo_device_close(&image->device);
    }
}

int ntfs_get_entry(NtfsImage *image, unsigned long long record_id, NtfsEntry *entry) {
    unsigned char *record;
    AttrView file_name;
    unsigned int flags;

    if (image == NULL || entry == NULL) {
        return 0;
    }
    record = (unsigned char *)malloc(image->record_size);
    if (record == NULL) {
        return 0;
    }
    memset(entry, 0, sizeof(*entry));
    entry->record_id = record_id;
    if (!ntfs_read_record(image, record_id, record)) {
        free(record);
        return 0;
    }
    flags = rd16(record + 22);
    entry->is_dir = (flags & 0x0002u) != 0u;
    if (record_id == image->root_record) {
        strcpy(entry->name, "/");
        entry->parent_id = image->root_record;
    }
    if (find_attr(record, image->record_size, NTFS_ATTR_FILE_NAME, &file_name)) {
        parse_file_name_value(file_name.value, file_name.value_length, entry);
    }
    free(record);
    return entry->name[0] != '\0';
}

static int visit_index_root(NtfsImage *image, const unsigned char *value,
                            unsigned int value_length, NtfsEntryVisitor visitor,
                            void *ctx) {
    const unsigned char *index_header;
    const unsigned char *entry_ptr;
    const unsigned char *end;
    unsigned int entries_offset;
    unsigned int entries_size;

    if (value_length < 32u) {
        return 0;
    }
    index_header = value + 16;
    entries_offset = rd32(index_header);
    entries_size = rd32(index_header + 4);
    if (16u + entries_offset + entries_size > value_length) {
        return 0;
    }
    entry_ptr = index_header + entries_offset;
    end = entry_ptr + entries_size;
    while (entry_ptr + 16u <= end) {
        unsigned int entry_length = rd16(entry_ptr + 8);
        unsigned int stream_length = rd16(entry_ptr + 10);
        unsigned int flags = rd32(entry_ptr + 12);
        NtfsEntry entry;

        if (entry_length == 0u || entry_ptr + entry_length > end) {
            return 0;
        }
        if ((flags & 0x00000002u) != 0u) {
            return 1;
        }
        if (stream_length > 0u && 16u + stream_length <= entry_length) {
            memset(&entry, 0, sizeof(entry));
            entry.record_id = rd64(entry_ptr) & 0x0000ffffffffffffull;
            parse_file_name_value(entry_ptr + 16, stream_length, &entry);
            if (!visitor(&entry, ctx)) {
                return 1;
            }
        }
        (void)image;
        entry_ptr += entry_length;
    }
    return 1;
}

int ntfs_visit_dir(NtfsImage *image, unsigned long long dir_id, NtfsEntryVisitor visitor,
                   void *ctx) {
    unsigned char *record;
    AttrView index_root;
    int ok;

    if (image == NULL || visitor == NULL) {
        return 0;
    }
    record = (unsigned char *)malloc(image->record_size);
    if (record == NULL) {
        return 0;
    }
    ok = ntfs_read_record(image, dir_id, record) &&
         find_attr(record, image->record_size, NTFS_ATTR_INDEX_ROOT, &index_root) &&
         visit_index_root(image, index_root.value, index_root.value_length, visitor, ctx);
    free(record);
    return ok;
}

typedef struct FindChildCtx {
    const char *name;
    NtfsEntry *entry;
    int found;
} FindChildCtx;

static int find_child_visitor(const NtfsEntry *entry, void *ctx_ptr) {
    FindChildCtx *ctx = (FindChildCtx *)ctx_ptr;
    if (ascii_equal_fold(entry->name, ctx->name)) {
        *ctx->entry = *entry;
        ctx->found = 1;
        return 0;
    }
    return 1;
}

int ntfs_find_child(NtfsImage *image, unsigned long long dir_id, const char *name,
                    NtfsEntry *entry) {
    FindChildCtx ctx;
    if (name == NULL || entry == NULL || name[0] == '\0') {
        return 0;
    }
    memset(&ctx, 0, sizeof(ctx));
    ctx.name = name;
    ctx.entry = entry;
    return ntfs_visit_dir(image, dir_id, find_child_visitor, &ctx) && ctx.found;
}

static long long read_run_delta(const unsigned char *p, unsigned int size) {
    long long value = 0;
    unsigned int i;
    for (i = 0u; i < size; ++i) {
        value |= ((long long)p[i]) << (8u * i);
    }
    if (size > 0u && size < 8u && (p[size - 1u] & 0x80u) != 0u) {
        unsigned long long mask = ~0ull << (8u * size);
        value = (long long)(((unsigned long long)value) | mask);
    }
    return value;
}

static int copy_nonresident_data(NtfsImage *image, const unsigned char *attr,
                                 SpoStream *out) {
    unsigned int map_offset = rd16(attr + 32);
    unsigned long long real_size = rd64(attr + 48);
    const unsigned char *run = attr + map_offset;
    const unsigned char *attr_end = attr + rd32(attr + 4);
    long long current_lcn = 0;
    unsigned long long remaining = real_size;

    while (run < attr_end && *run != 0u && remaining > 0u) {
        unsigned int len_size = *run & 0x0fu;
        unsigned int off_size = (*run >> 4) & 0x0fu;
        unsigned long long clusters = 0u;
        unsigned long long bytes;
        unsigned char temp[4096];
        unsigned int i;
        unsigned long long copied = 0u;

        run++;
        if (len_size == 0u || off_size == 0u || run + len_size + off_size > attr_end) {
            return 0;
        }
        for (i = 0u; i < len_size; ++i) {
            clusters |= ((unsigned long long)run[i]) << (8u * i);
        }
        run += len_size;
        current_lcn += read_run_delta(run, off_size);
        run += off_size;
        bytes = clusters * image->cluster_size;
        if (bytes > remaining) {
            bytes = remaining;
        }
        while (copied < bytes) {
            size_t part = (size_t)(bytes - copied);
            if (part > sizeof(temp)) {
                part = sizeof(temp);
            }
            if (!spo_device_read_exact(&image->device,
                                       (unsigned long long)current_lcn * image->cluster_size +
                                           copied,
                                       temp, part)) {
                return 0;
            }
            if (spo_stream_write(out, temp, part) != part) {
                return 0;
            }
            copied += part;
        }
        remaining -= bytes;
    }
    return remaining == 0u;
}

int ntfs_read_file(NtfsImage *image, unsigned long long record_id, SpoStream *out) {
    unsigned char *record;
    AttrView data_attr;
    int ok = 0;

    if (image == NULL || out == NULL) {
        return 0;
    }
    record = (unsigned char *)malloc(image->record_size);
    if (record == NULL) {
        return 0;
    }
    if (ntfs_read_record(image, record_id, record) &&
        find_attr(record, image->record_size, NTFS_ATTR_DATA, &data_attr)) {
        if (data_attr.nonresident) {
            ok = copy_nonresident_data(image, data_attr.attr, out);
        } else {
            ok = spo_stream_write(out, data_attr.value, data_attr.value_length) ==
                 data_attr.value_length;
        }
    }
    spo_stream_close(out);
    free(record);
    return ok;
}
