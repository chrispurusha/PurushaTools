/*
 * DiskSweep - moving and deleting, with nothing taken on trust.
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

// Notes: Docs/code-notes/dsAct.md

#ifndef __DS_ACT_H__
#define __DS_ACT_H__

#include "dsDup.h"

typedef enum {
    eDsToTrash = 0,
    eDsDelete,
    eDsMove,
} tDsAction;

typedef struct {
    _Atomic uint64_t bytesRead;
    _Atomic bool *   stop;
    const char *     history;       // a file each change is written to, NULL none
} tDsActing;

// notes §2: NULL when it may go, otherwise why not
const char * ds_never(const char * path);

// notes §1: true only when another of `copies` is on the disk, is not the same file, and holds the same, read now
bool ds_copy_remains(const char * path, const char *const * copies, int count, tDsActing * acting, char * why, size_t len);

// All of it, as it is on the disk now. False with why when any of it must not go: Time Machine's, another disk, locked, only in iCloud,
// or not to be read - notes §4
bool ds_look(const char * path, tDsSeen * seen, char * why, size_t len);
bool ds_as_seen(const tDsSeen * a, const tDsSeen * b);

// `as` is what was shown and ticked: it goes only while it is still that, NULL for one not known.
// `folder` is where to, for a move. False with why; what it was given is then still there.
bool ds_act(const char * path, tDsAction action, const char * folder, const tDsSeen * as, tDsActing * acting, char * why, size_t len);

#endif // __DS_ACT_H__
