/*
 * DiskSweep - every file and folder found by a scan.
 *
 * Copyright (C) 2026 Chris Turner
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

// Notes: Docs/code-notes/dsTree.md

#ifndef __DS_TREE_H__
#define __DS_TREE_H__

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define DS_NONE         (UINT32_MAX)
#define DS_ROOTS_MAX    (32)
#define DS_PATH_MAX     (4096)
#define DS_WORKERS      (6)
#define DS_BIG          (1000000ull)

typedef enum {
    eDsFile = 0,
    eDsFolder,
    eDsLink,
    eDsOther,
} tDsKind;

enum {
    DS_UNREADABLE  = 1 << 0,        // could not be opened, or changed while it was read
    DS_IN_CLOUD    = 1 << 1,        // its contents are not on this Mac: never read
    DS_NO_DUPES    = 1 << 2,        // the Trash and the system's own stores: sized only
    DS_SYSTEM      = 1 << 3,        // not one of the user's own files - notes §4
    DS_LINKED_TWIN = 1 << 4,        // another name of a file already counted
    DS_RESOURCE    = 1 << 5,        // has a resource fork
    DS_GONE        = 1 << 6,        // moved or deleted since the scan
    DS_MARK_SPACE  = 1 << 7,        // ticked in the space lists
    DS_MARK_DUPE   = 1 << 8,        // ticked in the duplicates
    DS_NEEDED      = 1 << 9,        // the duplicate search wants its contents
    DS_FIRM        = 1 << 10,       // a top folder that is also at / - notes §2
    DS_MOUNT       = 1 << 11,       // another volume starts here: not entered
    DS_BACKUPS     = 1 << 12,       // Time Machine's: never entered - notes §6
};

typedef struct {
    uint64_t size;                  // the bytes in it
    uint64_t alloc;                 // what it takes on the disk
    int64_t  modified;              // nanoseconds since 1970
    uint64_t inode;
    uint64_t name;                  // into the names
    uint32_t parent;                // DS_NONE for a root
    uint32_t first, count;          // a folder's contents, which are always together
    uint32_t hash;                  // into the duplicate search's hashes, 0 none
    uint16_t flags;
    uint8_t  kind;
    uint8_t  root;
} tDsNode;

typedef struct {
    tDsNode *          nodes;
    char *             names;
    _Atomic uint32_t   nodeCount;
    uint64_t           nameBytes;
    char               roots[DS_ROOTS_MAX][1024];
    int                rootCount;
    _Atomic uint32_t   unreadable;  // folders that could not be opened
    _Atomic uint64_t   bytesFound;
    _Atomic bool       full;        // notes §1: ran out of its room
    _Atomic uint64_t * soFar;       // while it scans, what each folder is known to hold - notes §7
    uint32_t *         big;         // and the large files met
    uint32_t           bigCount, bigRoom;
} tDsTree;

bool ds_tree_start(tDsTree * tree);
void ds_tree_free(tDsTree * tree);
bool ds_tree_scan(tDsTree * tree, const char *const * roots, int count, _Atomic bool * stop);     // false: stopped, or nothing to scan

void ds_live_lock(void);                                                                          // while a scan runs: for a folder's contents and `big`
void ds_live_unlock(void);

const char * ds_name(const tDsTree * tree, uint32_t node);
bool ds_path(const tDsTree * tree, uint32_t node, char * out, size_t len);                        // false: too long
bool ds_gone(const tDsTree * tree, uint32_t node);                                                // it, or a folder it was in
bool ds_inside(const tDsTree * tree, uint32_t node, uint32_t folder);
void ds_tree_remove(tDsTree * tree, uint32_t node);                                               // takes it off its folders' sizes
// What a file or folder is, all of it, but for .DS_Store and its like: compared just before it goes - dsAct notes §4
typedef struct {
    uint64_t inode, count, size, inodes;
    int64_t  newest;                // of the files
} tDsSeen;

tDsSeen ds_seen_in_tree(const tDsTree * tree, uint32_t node);
bool ds_seen_skips(const char * name);
int64_t ds_seen_date(const char * name, int64_t modified);
void ds_seen_add(tDsSeen * seen, uint64_t inode, uint64_t size, int64_t modified, bool file);
bool ds_is_backups_name(const char * name);
void ds_forbid_device(dev_t device);
void ds_forbid_begin(void);                               // what is forbidden until the end takes the place of the last answer
void ds_forbid_end(bool known);                           // not known: every disk but this Mac's own is forbidden
bool ds_is_backups_device(dev_t device);
void ds_forbid(const char * path);                        // a Time Machine disk - notes §6
bool ds_is_backups(const char * path);                    // by the path alone: nothing there is touched
bool ds_is_package(const char * name);
bool ds_contains(const char * outer, const char * inner); // the same folder, or one inside it

#endif // __DS_TREE_H__
