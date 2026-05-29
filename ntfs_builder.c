#include "ntfs_builder.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUILD_MAX_NODES 1024
#define BUILD_RECORD_BASE 5
#define BUILD_CLUSTER_SIZE 512u
#define BUILD_RECORD_SIZE 4096u
#define BUILD_MFT_LCN 4u
#define BUILD_NODE_NAME_MAX 128
#define BUILD_IMAGE_PATH_MAX 512
#define BUILD_HOST_PATH_MAX 1024
#define BUILD_INDEX_VALUE_MAX 32768u

#if defined(_WIN32)
#define BUILD_HOST_SEP '\\'
#else
#define BUILD_HOST_SEP '/'
#endif

typedef struct BuildNode {
    int parent;
    int is_dir;
    unsigned long long size;
    unsigned long long data_lcn;
    unsigned long long data_clusters;
    unsigned char *data;
    char name[BUILD_NODE_NAME_MAX];
    char image_path[BUILD_IMAGE_PATH_MAX];
} BuildNode;

typedef struct BuildTree {
    BuildNode nodes[BUILD_MAX_NODES];
    int count;
} BuildTree;

typedef struct BuildSourceAlias {
    const char *canonical_dir;
    const char *legacy_dir;
} BuildSourceAlias;

static const BuildSourceAlias BUILD_SOURCE_ALIASES[] = {
    {"task1_variant18", "Sposem2zad1"},
    {"task2_variant18", "Sposem2zad2"},
    {"task3_variant2_fs", "Sposem2zad3"},
    {NULL, NULL}
};

static void wr16(unsigned char *p, unsigned int v) {
    p[0] = (unsigned char)(v & 0xffu);
    p[1] = (unsigned char)((v >> 8) & 0xffu);
}

static void wr32(unsigned char *p, unsigned int v) {
    wr16(p, v & 0xffffu);
    wr16(p + 2, (v >> 16) & 0xffffu);
}

static void wr64(unsigned char *p, unsigned long long v) {
    wr32(p, (unsigned int)(v & 0xffffffffull));
    wr32(p + 4, (unsigned int)(v >> 32));
}

static unsigned int align8(unsigned int value) {
    return (value + 7u) & ~7u;
}

static void free_tree(BuildTree *tree) {
    int i;
    for (i = 0; i < tree->count; ++i) {
        free(tree->nodes[i].data);
        tree->nodes[i].data = NULL;
    }
}

static int find_node(const BuildTree *tree, const char *image_path) {
    int i;
    for (i = 0; i < tree->count; ++i) {
        if (strcmp(tree->nodes[i].image_path, image_path) == 0) {
            return i;
        }
    }
    return -1;
}

static int add_dir(BuildTree *tree, const char *image_path, int parent, const char *name) {
    BuildNode *node;
    if (find_node(tree, image_path) >= 0) {
        return 1;
    }
    if (tree->count >= BUILD_MAX_NODES) {
        return 0;
    }
    node = &tree->nodes[tree->count++];
    memset(node, 0, sizeof(*node));
    node->parent = parent;
    node->is_dir = 1;
    snprintf(node->name, sizeof(node->name), "%s", name);
    snprintf(node->image_path, sizeof(node->image_path), "%s", image_path);
    return 1;
}

static int read_file_data(const char *host_path, unsigned char **data,
                          unsigned long long *size) {
    FILE *f = fopen(host_path, "rb");
    long n;
    if (f == NULL) {
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 0;
    }
    *data = (unsigned char *)malloc((size_t)n + 1u);
    if (*data == NULL) {
        fclose(f);
        return 0;
    }
    if (fread(*data, 1u, (size_t)n, f) != (size_t)n) {
        free(*data);
        *data = NULL;
        fclose(f);
        return 0;
    }
    fclose(f);
    *size = (unsigned long long)n;
    return 1;
}

static int path_exists(const char *host_path) {
#if defined(_WIN32)
    DWORD attrs = GetFileAttributesA(host_path);
    return attrs != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return stat(host_path, &st) == 0;
#endif
}

static int path_is_dir(const char *host_path) {
#if defined(_WIN32)
    DWORD attrs = GetFileAttributesA(host_path);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u;
#else
    struct stat st;
    return stat(host_path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static int has_dir_prefix(const char *rel, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(rel, prefix, n) == 0 && (rel[n] == '/' || rel[n] == '\0');
}

static int add_file(BuildTree *tree, int parent, const char *name,
                    const char *image_path, const char *host_path) {
    BuildNode *node;
    unsigned char *data = NULL;
    unsigned long long size = 0u;

    if (!read_file_data(host_path, &data, &size)) {
        fprintf(stderr, "failed to read required source file: %s\n", host_path);
        return 0;
    }
    if (tree->count >= BUILD_MAX_NODES) {
        free(data);
        return 0;
    }
    node = &tree->nodes[tree->count++];
    memset(node, 0, sizeof(*node));
    node->parent = parent;
    node->is_dir = 0;
    node->data = data;
    node->size = size;
    snprintf(node->name, sizeof(node->name), "%s", name);
    snprintf(node->image_path, sizeof(node->image_path), "%s", image_path);
    return 1;
}

static int join_with_sep(char *out, size_t out_size, const char *left, const char *right,
                         char sep) {
    size_t left_len = strlen(left);
    size_t right_len = strlen(right);

    if (left_len == 0u) {
        if (right_len + 1u > out_size) {
            if (out_size > 0u) {
                out[0] = '\0';
            }
            return 0;
        }
        memcpy(out, right, right_len + 1u);
        return 1;
    }

    if (left_len + 1u + right_len + 1u > out_size) {
        if (out_size > 0u) {
            out[0] = '\0';
        }
        return 0;
    }

    memcpy(out, left, left_len);
    out[left_len] = sep;
    memcpy(out + left_len + 1u, right, right_len + 1u);
    return 1;
}

static int join_host(char *out, size_t out_size, const char *root, const char *rel) {
    return join_with_sep(out, out_size, root, rel, BUILD_HOST_SEP);
}

static int join_rel(char *out, size_t out_size, const char *root, const char *name) {
    return join_with_sep(out, out_size, root, name, '/');
}

static int join_image(char *out, size_t out_size, const char *root, const char *name) {
    if (strcmp(root, "/") == 0) {
        if (snprintf(out, out_size, "/%s", name) >= (int)out_size) {
            if (out_size > 0u) {
                out[0] = '\0';
            }
            return 0;
        }
        return 1;
    }
    if (snprintf(out, out_size, "%s/%s", root, name) >= (int)out_size) {
        if (out_size > 0u) {
            out[0] = '\0';
        }
        return 0;
    }
    return 1;
}

static int resolve_host_path(char *out, size_t out_size, const char *source_root,
                             const char *rel) {
    char alias_rel[BUILD_HOST_PATH_MAX];
    const BuildSourceAlias *alias = BUILD_SOURCE_ALIASES;

    if (join_host(out, out_size, source_root, rel) && path_exists(out)) {
        return 1;
    }

    while (alias->canonical_dir != NULL) {
        size_t prefix_len = strlen(alias->canonical_dir);
        if (has_dir_prefix(rel, alias->canonical_dir)) {
            snprintf(alias_rel, sizeof(alias_rel), "%s%s",
                     alias->legacy_dir, rel + prefix_len);
            if (join_host(out, out_size, source_root, alias_rel) && path_exists(out)) {
                return 1;
            }
        }
        ++alias;
    }

    join_host(out, out_size, source_root, rel);
    return 0;
}

static int add_file_rel(BuildTree *tree, int parent, const char *rel, const char *name,
                        const char *image_path, const char *source_root) {
    char host[BUILD_HOST_PATH_MAX];
    if (!resolve_host_path(host, sizeof(host), source_root, rel) || path_is_dir(host)) {
        fprintf(stderr, "required source file not found: %s\n", rel);
        return 0;
    }
    return add_file(tree, parent, name, image_path, host);
}

static int add_tree_children(BuildTree *tree, int parent, const char *host_dir,
                             const char *rel_dir, const char *image_dir) {
#if defined(_WIN32)
    WIN32_FIND_DATAA data;
    HANDLE handle;
    char pattern[BUILD_HOST_PATH_MAX];

    if (!join_host(pattern, sizeof(pattern), host_dir, "*")) {
        return 0;
    }
    handle = FindFirstFileA(pattern, &data);
    if (handle == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "failed to open source directory: %s\n", host_dir);
        return 0;
    }
    do {
        int child_index;
        char child_host[BUILD_HOST_PATH_MAX];
        char child_rel[BUILD_IMAGE_PATH_MAX];
        char child_image[BUILD_IMAGE_PATH_MAX];
        const char *name = data.cFileName;

        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if (!join_host(child_host, sizeof(child_host), host_dir, name) ||
            !join_rel(child_rel, sizeof(child_rel), rel_dir, name) ||
            !join_image(child_image, sizeof(child_image), image_dir, name)) {
            FindClose(handle);
            return 0;
        }
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            if (!add_dir(tree, child_image, parent, name)) {
                FindClose(handle);
                return 0;
            }
            child_index = find_node(tree, child_image);
            if (child_index < 0 ||
                !add_tree_children(tree, child_index, child_host, child_rel, child_image)) {
                FindClose(handle);
                return 0;
            }
        } else if (!add_file(tree, parent, name, child_image, child_host)) {
            FindClose(handle);
            return 0;
        }
    } while (FindNextFileA(handle, &data) != 0);
    FindClose(handle);
    return 1;
#else
    DIR *dir = opendir(host_dir);
    struct dirent *item;

    if (dir == NULL) {
        fprintf(stderr, "failed to open source directory: %s\n", host_dir);
        return 0;
    }
    while ((item = readdir(dir)) != NULL) {
        int child_index;
        char child_host[BUILD_HOST_PATH_MAX];
        char child_rel[BUILD_IMAGE_PATH_MAX];
        char child_image[BUILD_IMAGE_PATH_MAX];
        const char *name = item->d_name;

        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if (!join_host(child_host, sizeof(child_host), host_dir, name) ||
            !join_rel(child_rel, sizeof(child_rel), rel_dir, name) ||
            !join_image(child_image, sizeof(child_image), image_dir, name)) {
            closedir(dir);
            return 0;
        }
        if (path_is_dir(child_host)) {
            if (!add_dir(tree, child_image, parent, name)) {
                closedir(dir);
                return 0;
            }
            child_index = find_node(tree, child_image);
            if (child_index < 0 ||
                !add_tree_children(tree, child_index, child_host, child_rel, child_image)) {
                closedir(dir);
                return 0;
            }
        } else if (!add_file(tree, parent, name, child_image, child_host)) {
            closedir(dir);
            return 0;
        }
    }
    closedir(dir);
    return 1;
#endif
}

static int add_tree_root(BuildTree *tree, const char *canonical_root,
                         const char *source_root) {
    char host_root[BUILD_HOST_PATH_MAX];
    char image_root[BUILD_IMAGE_PATH_MAX];
    int root_index;

    if (!resolve_host_path(host_root, sizeof(host_root), source_root, canonical_root) ||
        !path_is_dir(host_root)) {
        fprintf(stderr, "required source directory not found: %s\n", canonical_root);
        return 0;
    }
    if (snprintf(image_root, sizeof(image_root), "/%s", canonical_root) >=
        (int)sizeof(image_root)) {
        return 0;
    }
    if (!add_dir(tree, image_root, 0, canonical_root)) {
        return 0;
    }
    root_index = find_node(tree, image_root);
    return root_index >= 0 &&
           add_tree_children(tree, root_index, host_root, canonical_root, image_root);
}

static int build_manifest(BuildTree *tree, const char *source_root) {
    int task3;

    memset(tree, 0, sizeof(*tree));
    if (!add_dir(tree, "/", 0, "/")) {
        return 0;
    }
    if (!add_tree_root(tree, "task1_variant18", source_root) ||
        !add_tree_root(tree, "task2_variant18", source_root) ||
        !add_dir(tree, "/task3_variant2_fs", 0, "task3_variant2_fs")) {
        return 0;
    }
    task3 = find_node(tree, "/task3_variant2_fs");
    return task3 >= 0 &&
           add_file_rel(tree, task3, "task3_variant2_fs/README.md", "README.md",
                        "/task3_variant2_fs/README.md", source_root) &&
           add_file_rel(tree, task3, "task3_variant2_fs/spo_task3_v2.c",
                        "spo_task3_v2.c", "/task3_variant2_fs/spo_task3_v2.c",
                        source_root);
}

static void write_utf16_name(unsigned char *out, const char *name) {
    size_t i;
    for (i = 0u; name[i] != '\0'; ++i) {
        out[i * 2u] = (unsigned char)name[i];
        out[i * 2u + 1u] = 0u;
    }
}

static unsigned int make_file_name_value(const BuildTree *tree, int index,
                                         unsigned char *out) {
    const BuildNode *node = &tree->nodes[index];
    const char *name = index == 0 ? "." : node->name;
    unsigned int chars = (unsigned int)strlen(name);
    unsigned int flags = node->is_dir ? 0x10000000u : 0x00000020u;
    memset(out, 0, 512u);
    wr64(out, (unsigned long long)(BUILD_RECORD_BASE + node->parent));
    wr64(out + 40, node->size);
    wr64(out + 48, node->size);
    wr32(out + 56, flags);
    out[64] = (unsigned char)chars;
    out[65] = 1u;
    write_utf16_name(out + 66, name);
    return 66u + chars * 2u;
}

static int put_resident_attr(unsigned char *record, unsigned int record_size,
                             unsigned int pos, unsigned int type,
                             const unsigned char *value, unsigned int value_len,
                             unsigned int attr_id, unsigned int *next_pos) {
    unsigned int value_offset = 24u;
    unsigned int length = align8(value_offset + value_len);
    if (pos + length > record_size) {
        return 0;
    }
    wr32(record + pos, type);
    wr32(record + pos + 4, length);
    record[pos + 8] = 0u;
    wr16(record + pos + 14, attr_id);
    wr32(record + pos + 16, value_len);
    wr16(record + pos + 20, value_offset);
    memcpy(record + pos + value_offset, value, value_len);
    *next_pos = pos + length;
    return 1;
}

static int put_data_attr(unsigned char *record, unsigned int record_size,
                         unsigned int pos, const BuildNode *node, unsigned int attr_id,
                         unsigned int *next_pos) {
    unsigned int map_offset = 64u;
    unsigned int length = align8(map_offset + 8u);
    unsigned int clusters = (unsigned int)node->data_clusters;
    unsigned int lcn = (unsigned int)node->data_lcn;

    if (pos + length > record_size) {
        return 0;
    }
    wr32(record + pos, 0x80u);
    wr32(record + pos + 4, length);
    record[pos + 8] = 1u;
    wr16(record + pos + 14, attr_id);
    wr64(record + pos + 16, 0u);
    wr64(record + pos + 24, clusters == 0u ? 0u : clusters - 1u);
    wr16(record + pos + 32, map_offset);
    wr64(record + pos + 40, (unsigned long long)clusters * BUILD_CLUSTER_SIZE);
    wr64(record + pos + 48, node->size);
    wr64(record + pos + 56, node->size);
    record[pos + map_offset] = 0x41u;
    record[pos + map_offset + 1u] = (unsigned char)clusters;
    record[pos + map_offset + 2u] = (unsigned char)(lcn & 0xffu);
    record[pos + map_offset + 3u] = (unsigned char)((lcn >> 8) & 0xffu);
    record[pos + map_offset + 4u] = (unsigned char)((lcn >> 16) & 0xffu);
    record[pos + map_offset + 5u] = (unsigned char)((lcn >> 24) & 0xffu);
    record[pos + map_offset + 6u] = 0u;
    *next_pos = pos + length;
    return 1;
}

static unsigned int make_index_root_value(const BuildTree *tree, int dir_index,
                                          unsigned char *out, unsigned int out_size) {
    unsigned int entry_pos = 32u;
    int i;
    memset(out, 0, out_size);
    wr32(out, 0x30u);
    wr32(out + 4, 1u);
    wr32(out + 8, 4096u);
    wr32(out + 16, 16u);
    for (i = 1; i < tree->count; ++i) {
        unsigned char fn[512];
        unsigned int fn_len;
        unsigned int entry_len;
        if (tree->nodes[i].parent != dir_index) {
            continue;
        }
        fn_len = make_file_name_value(tree, i, fn);
        entry_len = align8(16u + fn_len);
        if (entry_pos + entry_len + 16u > out_size) {
            break;
        }
        wr64(out + entry_pos, (unsigned long long)(BUILD_RECORD_BASE + i));
        wr16(out + entry_pos + 8, entry_len);
        wr16(out + entry_pos + 10, fn_len);
        memcpy(out + entry_pos + 16, fn, fn_len);
        entry_pos += entry_len;
    }
    wr16(out + entry_pos + 8, 16u);
    wr32(out + entry_pos + 12, 2u);
    entry_pos += 16u;
    wr32(out + 20, entry_pos - 32u);
    wr32(out + 24, entry_pos - 32u);
    return entry_pos;
}

static int write_at(FILE *f, unsigned long long offset, const void *data, size_t size) {
    return fseek(f, (long)offset, SEEK_SET) == 0 && fwrite(data, 1u, size, f) == size;
}

static int write_boot(FILE *f) {
    unsigned char boot[512];
    memset(boot, 0, sizeof(boot));
    boot[0] = 0xeb;
    boot[1] = 0x52;
    boot[2] = 0x90;
    memcpy(boot + 3, "NTFS    ", 8u);
    wr16(boot + 11, 512u);
    boot[13] = 1u;
    wr64(boot + 40, 8192u);
    wr64(boot + 48, BUILD_MFT_LCN);
    boot[64] = 8u;
    boot[510] = 0x55;
    boot[511] = 0xaa;
    return write_at(f, 0u, boot, sizeof(boot));
}

static void prepare_data_layout(BuildTree *tree) {
    unsigned int mft_records = (unsigned int)(BUILD_RECORD_BASE + tree->count);
    unsigned int mft_clusters =
        (mft_records * BUILD_RECORD_SIZE + BUILD_CLUSTER_SIZE - 1u) / BUILD_CLUSTER_SIZE;
    unsigned long long next_lcn = BUILD_MFT_LCN + mft_clusters;
    int i;
    for (i = 0; i < tree->count; ++i) {
        BuildNode *node = &tree->nodes[i];
        if (!node->is_dir) {
            node->data_lcn = next_lcn;
            node->data_clusters = (node->size + BUILD_CLUSTER_SIZE - 1u) / BUILD_CLUSTER_SIZE;
            if (node->data_clusters == 0u) {
                node->data_clusters = 1u;
            }
            next_lcn += node->data_clusters;
        }
    }
}

static int write_record(FILE *f, const BuildTree *tree, int index) {
    const BuildNode *node = &tree->nodes[index];
    unsigned char record[BUILD_RECORD_SIZE];
    unsigned char value[BUILD_INDEX_VALUE_MAX];
    unsigned int pos = 56u;
    unsigned int value_len;

    memset(record, 0, sizeof(record));
    memcpy(record, "FILE", 4u);
    wr16(record + 16, 1u);
    wr16(record + 18, 1u);
    wr16(record + 20, pos);
    wr16(record + 22, node->is_dir ? 3u : 1u);
    wr32(record + 28, BUILD_RECORD_SIZE);
    wr64(record + 32, 0u);
    wr16(record + 40, 1u);
    wr32(record + 44, (unsigned int)(BUILD_RECORD_BASE + index));
    value_len = make_file_name_value(tree, index, value);
    if (!put_resident_attr(record, BUILD_RECORD_SIZE, pos, 0x30u, value, value_len, 1u,
                           &pos)) {
        return 0;
    }
    if (node->is_dir) {
        value_len = make_index_root_value(tree, index, value, sizeof(value));
        if (!put_resident_attr(record, BUILD_RECORD_SIZE, pos, 0x90u, value, value_len,
                               2u, &pos)) {
            return 0;
        }
    } else {
        if (!put_data_attr(record, BUILD_RECORD_SIZE, pos, node, 2u, &pos)) {
            return 0;
        }
    }
    if (pos + 4u > BUILD_RECORD_SIZE) {
        return 0;
    }
    wr32(record + pos, 0xffffffffu);
    wr32(record + 24, pos + 4u);
    return write_at(f, (BUILD_MFT_LCN * BUILD_CLUSTER_SIZE) +
                           (unsigned long long)(BUILD_RECORD_BASE + index) * BUILD_RECORD_SIZE,
                    record, sizeof(record));
}

static int write_file_data(FILE *f, const BuildTree *tree) {
    unsigned char zero[BUILD_CLUSTER_SIZE];
    int i;
    memset(zero, 0, sizeof(zero));
    for (i = 0; i < tree->count; ++i) {
        const BuildNode *node = &tree->nodes[i];
        unsigned long long offset;
        unsigned long long padded;
        if (node->is_dir) {
            continue;
        }
        offset = node->data_lcn * BUILD_CLUSTER_SIZE;
        padded = node->data_clusters * BUILD_CLUSTER_SIZE;
        if (!write_at(f, offset, node->data, (size_t)node->size)) {
            return 0;
        }
        if (padded > node->size &&
            !write_at(f, offset + node->size, zero, (size_t)(padded - node->size))) {
            return 0;
        }
    }
    return 1;
}

int ntfs_build_sample_image(const char *image_path, const char *source_root) {
    BuildTree tree;
    FILE *f;
    int i;
    int ok = 0;

    if (image_path == NULL || source_root == NULL) {
        return 0;
    }
    if (!build_manifest(&tree, source_root)) {
        return 0;
    }
    prepare_data_layout(&tree);
    f = fopen(image_path, "wb");
    if (f == NULL) {
        free_tree(&tree);
        return 0;
    }
    if (!write_boot(f)) {
        goto done;
    }
    for (i = 0; i < tree.count; ++i) {
        if (!write_record(f, &tree, i)) {
            goto done;
        }
    }
    if (!write_file_data(f, &tree)) {
        goto done;
    }
    ok = 1;

done:
    fclose(f);
    free_tree(&tree);
    return ok;
}
