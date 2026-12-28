/*
 * DiskSweep - what applications and work have left behind.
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

// Notes: Docs/code-notes/dsLeft.md

#ifndef __DS_LEFT_H__
#define __DS_LEFT_H__

#include "dsAct.h"
#include "dsTree.h"

typedef enum {
    eDsLeftNoOwner = 0,             // nothing installed answers to it
    eDsLeftMaker,                   // something of the same maker, or that names it, is installed
    eDsLeftCache,                   // made again when it is needed
    eDsLeftTemp,
    eDsLeftHeld,                    // put aside by us
    eDsLeftKinds,
} tDsLeftKind;

typedef struct {
    char        path[1100];         // for a held one, where it was
    char        held[1100];         // the folder it is kept in, for a held one
    char        why[240];
    uint64_t    alloc;
    int64_t     changed;            // the newest of anything in it
    tDsLeftKind kind;
    bool        locked;             // in use, just changed, or not ours to move: cannot be ticked
    bool        ticked;
    tDsSeen     seen;               // what was looked at, which is all that may go
} tDsLeft;

typedef struct {
    tDsLeft * items;                // by kind, then the largest first
    int       count;
} tDsLefts;

// `system` goes before /Applications and the like: "" but in tests. `keep` is where held things are.
// `found` hears of each at once, from this thread; NULL none.
bool ds_left_find(tDsLefts * lefts, const char * home, const char * system, const char * keep, void (*found)(const tDsLeft * item), _Atomic bool * stop);
void ds_left_free(tDsLefts * lefts);

void ds_left_recheck(tDsLeft * items, int count);           // locks the ticked ones that a program has open now
bool ds_left_hold(const tDsLeft * item, const char * keep, tDsActing * acting, char * why, size_t len);
bool ds_left_put_back(const tDsLeft * item, tDsActing * acting, char * why, size_t len);
// For good: a held one, a cache or a temporary one. Nothing calls this but the answer to a question.
bool ds_left_delete(const tDsLeft * item, const char * keep, tDsActing * acting, char * why, size_t len);

#endif // __DS_LEFT_H__
