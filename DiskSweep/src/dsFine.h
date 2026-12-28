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

// The folders where duplicates are fine, such as samples copied off a library to take on stage - Docs/code-notes/dsFine.md
#ifndef DS_FINE_H
#define DS_FINE_H

#include <stdbool.h>

#define DS_FINE_MAX    (64)

int ds_fine_count(void);
const char * ds_fine(int index);
bool ds_fine_add(const char * path);            // false when it is there already, or there is no more room
void ds_fine_remove(int index);

bool ds_fine_here(const char * path);           // it is one of them, or in one
bool ds_fine_within(const char * path);         // one of them is in it, so it must not go as a duplicate either

#endif
