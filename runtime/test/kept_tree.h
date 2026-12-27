#ifndef RUNTIME_TEST_KEPT_TREE_H
#define RUNTIME_TEST_KEPT_TREE_H

#include <stdio.h>
#include <string.h>

#include "check.h"
#include "directory_listing.h"
#include "directory_tree.h"
#include "spisor/allocation.h"
#include "spisor/file.h"

/** One folder or file of a kept tree, by its full path; content is NULL for a folder. */
typedef struct kept_entry {
    char path[1024];
    uint8_t *content;
    size_t length;
} kept_entry;

/** A folder as it was when it was kept, so that a test can start from it again. It holds no links. */
typedef struct kept_tree {
    kept_entry *entries;
    size_t count;
} kept_tree;

static inline kept_entry *kept_tree_added(kept_tree *tree) {
    kept_entry *grown = spisor_memory_reallocate(tree->entries, (tree->count + 1) * sizeof *grown);
    CHECK(grown != NULL);
    if (grown == NULL) {
        return NULL;
    }
    tree->entries = grown;
    memset(&grown[tree->count], 0, sizeof *grown);
    return &grown[tree->count++];
}

static inline void keep_folder(kept_tree *tree, const char *path);

static inline void keep_entry(kept_tree *tree, const char *folder, const spisor_directory_entry *found) {
    char path[sizeof(kept_entry){0}.path];
    CHECK(found->is_directory || found->is_file);
    CHECK(snprintf(path, sizeof path, "%s/%s", folder, found->name) < (int)sizeof path);
    if (found->is_directory) {
        keep_folder(tree, path);
        return;
    }
    kept_entry *entry = kept_tree_added(tree);
    if (entry != NULL) {
        memcpy(entry->path, path, sizeof path);
        entry->content =
            spisor_read_file_reporting(path, &entry->length, &(spisor_read_outcome){SPISOR_READ_FAILED});
        CHECK(entry->content != NULL);
    }
}

/** Adds the folder at path and everything in it to tree, a folder before what is in it. */
static inline void keep_folder(kept_tree *tree, const char *path) {
    kept_entry *entry = kept_tree_added(tree);
    if (entry != NULL) {
        CHECK(snprintf(entry->path, sizeof entry->path, "%s", path) < (int)sizeof entry->path);
    }
    spisor_directory_listing listing;
    CHECK(spisor_list_directory(path, &listing) == SPISOR_OK);
    for (size_t index = 0; index < listing.count; index++) {
        keep_entry(tree, path, &listing.entries[index]);
    }
    spisor_free_directory_listing(&listing);
}

/** Puts back every folder that was kept, without anything that has come into it since. */
static inline void restore_kept_tree(const kept_tree *tree) {
    for (size_t index = 0; index < tree->count; index++) {
        const kept_entry *entry = &tree->entries[index];
        if (entry->content != NULL) {
            CHECK(spisor_replace_file(entry->path, entry->content, entry->length) == SPISOR_OK);
        } else {
            CHECK(runtime_remove_tree(entry->path) == SPISOR_OK && spisor_make_directories(entry->path) == SPISOR_OK);
        }
    }
}

static inline void release_kept_tree(kept_tree *tree) {
    for (size_t index = 0; index < tree->count; index++) {
        spisor_memory_release(tree->entries[index].content);
    }
    spisor_memory_release(tree->entries);
    tree->entries = NULL;
    tree->count = 0;
}

#endif
