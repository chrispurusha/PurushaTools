/*
 * DiskSweep - files and folders with the same contents.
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

// Notes: Docs/code-notes/dsDup.md

#ifndef __DS_DUP_H__
#define __DS_DUP_H__

#include "dsTree.h"

#define DS_HASH_BYTES    (32)

typedef struct {
    uint32_t first, count;          // into members
    uint64_t size;                  // of one copy
    uint64_t taken;                 // what all the copies take on the disk; the groups are in this order
    uint64_t spare;                 // what the copies beyond one take on the disk - notes §5
    bool     folder;
    bool     namesDiffer;           // the same contents under other names: the files', or those in the folders
} tDsGroup;

typedef struct {
    uint8_t *        hashes;        // DS_HASH_BYTES each, the first unused
    uint32_t         hashCount;
    uint32_t *       members;
    uint32_t         memberCount;
    tDsGroup *       groups;
    uint32_t         groupCount;
    _Atomic uint64_t bytesToRead, bytesRead;
    _Atomic int      stage;         // 1 the beginnings, 2 whole files
    uint32_t *       liveMembers;   // files found alike while the rest are read - notes §8
    tDsGroup *       liveGroups;
    uint32_t         liveUsed;
    _Atomic uint32_t liveCount;
} tDsDupes;

typedef enum {
    eDsPairSame = 0,
    eDsPairRenamed,
    eDsPairDiffers,
    eDsPairLeftOnly,
    eDsPairRightOnly,
} tDsPairState;

typedef struct {
    uint32_t     left, right;       // DS_NONE where that side has none
    int          depth;
    tDsPairState state;
} tDsPair;

void ds_ignore_mac_files(bool on);        // .DS_Store and its like: on unless told otherwise - notes §7
bool ds_ignores(const char * name);

bool ds_dupes_find(tDsDupes * d, tDsTree * tree, uint64_t smallest, _Atomic bool * stop);                  // false: stopped
void ds_dupes_free(tDsDupes * d);
const uint8_t * ds_hash(const tDsDupes * d, const tDsTree * tree, uint32_t node);                          // NULL none

uint64_t ds_group_spare(const tDsTree * tree, const uint32_t * members, uint32_t count, uint64_t * taken); // of those still there
uint32_t ds_group_alive(const tDsDupes * d, const tDsTree * tree, uint32_t group);

// Two folders side by side, everything in them - notes §6. The caller frees it.
tDsPair * ds_compare(const tDsDupes * d, const tDsTree * tree, uint32_t left, uint32_t right, uint32_t max, uint32_t * count);

// Read from the disk now, not from the scan: what is there, whatever its names - notes §4. False if any of it cannot be read.
bool ds_fresh_hash(const char * path, uint8_t out[DS_HASH_BYTES], _Atomic uint64_t * bytesRead, _Atomic bool * stop);

#endif // __DS_DUP_H__
