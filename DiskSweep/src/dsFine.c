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

// Notes: Docs/code-notes/dsFine.md

#include <stdio.h>
#include <string.h>

#include "dsFine.h"
#include "dsTree.h"

#define DATA_VOLUME    "/System/Volumes/Data"

static char gFine[DS_FINE_MAX][DS_PATH_MAX];
static int  gFineCount;

// The Mac's own disk has two names for everything
static const char * plain(const char * path) {
    size_t n = sizeof(DATA_VOLUME) - 1;

    return ((strncmp(path, DATA_VOLUME, n) == 0) && (path[n] == '/')) ? (path + n) : path;
}

int ds_fine_count(void) {
    return gFineCount;
}

const char * ds_fine(int index) {
    return gFine[index];
}

bool ds_fine_add(const char * path) {
    const char * p = plain(path);
    size_t       n = strlen(p);

    while ((n > 1) && (p[n - 1] == '/')) {
        n--;
    }

    if ((p[0] != '/') || (n < 2) || (n >= sizeof(gFine[0])) || (gFineCount == DS_FINE_MAX)) {
        return false;
    }

    for (int i = 0; i < gFineCount; i++) {
        if ((strlen(gFine[i]) == n) && (strncmp(gFine[i], p, n) == 0)) {
            return false;
        }
    }

    snprintf(gFine[gFineCount++], sizeof(gFine[0]), "%.*s", (int)n, p);
    return true;
}

void ds_fine_remove(int index) {
    if ((index >= 0) && (index < gFineCount)) {
        memmove(gFine[index], gFine[index + 1], (size_t)(gFineCount - index - 1) * sizeof(gFine[0]));
        gFineCount--;
    }
}

bool ds_fine_here(const char * path) {
    for (int i = 0; i < gFineCount; i++) {
        if (ds_contains(gFine[i], plain(path))) {
            return true;
        }
    }

    return false;
}

bool ds_fine_within(const char * path) {
    for (int i = 0; i < gFineCount; i++) {
        if ((strcmp(gFine[i], plain(path)) != 0) && ds_contains(plain(path), gFine[i])) {
            return true;
        }
    }

    return false;
}
