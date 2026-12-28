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

// Which disks are Time Machine's, by what macOS says of them and never by looking at them. False when it did not say, and then no
// other disk is touched at all - Docs/code-notes/dsBackups.md
#ifndef DS_BACKUPS_H
#define DS_BACKUPS_H

#include <stdbool.h>

bool ds_find_backups(void);
bool ds_find_backups_by(const char * destinations, const char * disks);     // the commands to ask, for the tests

#endif
