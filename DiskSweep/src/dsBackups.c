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

// Notes: Docs/code-notes/dsBackups.md

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>

#include "dsBackups.h"
#include "dsTree.h"

static void forbid_mount(const struct statfs * mount) {
    ds_forbid(mount->f_mntonname);
    ds_forbid_device((dev_t)mount->f_fsid.val[0]);
}

// The disks Time Machine is set to use now, by where they are
static void current(const char * command, const struct statfs * mounts, int count) {
    FILE * p = popen(command, "r");
    char   line[1200];

    while ((p != NULL) && (fgets(line, sizeof(line), p) != NULL)) {
        char * at = strstr(line, ": /");

        line[strcspn(line, "\n")] = '\0';

        if ((strncmp(line, "Mount Point", 11) != 0) || (at == NULL)) {
            continue;
        }
        ds_forbid(at + 2);

        for (int i = 0; i < count; i++) {
            if (strcmp(mounts[i].f_mntonname, at + 2) == 0) {
                forbid_mount(&mounts[i]);
            }
        }
    }

    if (p != NULL) {
        pclose(p);
    }
}

// Any disk made for backups, whether it is used now or not. False unless the whole answer came
static bool by_role(const char * command, const struct statfs * mounts, int count) {
    FILE * p     = popen(command, "r");
    char   line[1200];
    int    roles = 0;

    while ((p != NULL) && (fgets(line, sizeof(line), p) != NULL)) {
        char   device[64];
        char * at = strstr(line, "APFS Volume Disk (Role):");

        if ((at == NULL) || (sscanf(at + 24, " %63s", device) != 1)) {
            continue;
        }
        roles += strstr(at, "Data)") != NULL;   // this Mac's own is always there

        for (int i = 0; (strstr(at, "Backup") != NULL) && (i < count); i++) {
            if ((strncmp(mounts[i].f_mntfromname, "/dev/", 5) == 0) && (strcmp(mounts[i].f_mntfromname + 5, device) == 0)) {
                forbid_mount(&mounts[i]);
            }
        }
    }
    return (p != NULL) && (pclose(p) == 0) && (roles > 0);
}

bool ds_find_backups_by(const char * destinations, const char * disks) {
    static pthread_mutex_t one    = PTHREAD_MUTEX_INITIALIZER;
    struct statfs *        mounts = NULL;

    pthread_mutex_lock(&one);
    ds_forbid_begin();
    int                    count  = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    bool                   known  = count > 0;

    for (int i = 0; i < count; i++) {           // a backup or a snapshot that is open just now
        if (strstr(mounts[i].f_mntfromname, "com.apple.TimeMachine") != NULL) {
            forbid_mount(&mounts[i]);
        }
    }

    current(destinations, mounts, count);
    known = by_role(disks, mounts, count) && known;
    ds_forbid_end(known);
    free(mounts);
    pthread_mutex_unlock(&one);
    return known;
}

bool ds_find_backups(void) {
    return ds_find_backups_by("/usr/bin/tmutil destinationinfo 2>/dev/null", "/usr/sbin/diskutil apfs list 2>/dev/null");
}
