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

#include <copyfile.h>
#include <errno.h>
#include <fcntl.h>
#include <fts.h>
#include <limits.h>
#include <removefile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "dsAct.h"
#include "dsPlatform.h"

#define DATA_VOLUME    "/System/Volumes/Data"
#define TRIES_MAX      (1000)

static const char * leaf(const char * path) {
    const char * slash = strrchr(path, '/');

    return (slash != NULL) ? (slash + 1) : path;
}

static int parts(const char * path) {
    int n = 0;

    for (const char * p = path; *p != '\0'; p++) {
        n += (p[0] == '/') && (p[1] != '/') && (p[1] != '\0');
    }

    return n;
}

// removefile() goes into a disk mounted within a folder, so such a folder never goes
static bool holds_disk(const char * path) {
    char            real[PATH_MAX];
    struct statfs * mounts = NULL;
    int             count  = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    bool            holds  = false;

    if (realpath(path, real) == NULL) {
        snprintf(real, sizeof(real), "%s", path);
    }

    for (int i = 0; !holds && (i < count); i++) {
        const char * on = mounts[i].f_mntonname;

        holds = ds_contains(path, on) || ds_contains(real, on) || (ds_contains(DATA_VOLUME, real) && ds_contains(real + sizeof(DATA_VOLUME) - 1, on));
    }

    free(mounts);
    return holds || (count <= 0);               // not known is not safe
}

const char * ds_never(const char * path) {
    static const char *const home[] = {
        "Applications",         "Desktop",                     "Documents",           "Downloads",         "Library",            "Movies", "Music", "Pictures", "Public", ".Trash", "Library/Mobile Documents",
        "Library/CloudStorage", "Library/Application Support", "Library/Preferences", "Library/Keychains", "Library/Containers", "Library/Group Containers"
    };
    struct stat              st;
    const char *             p      = path;

    if ((path[0] != '/') || (strstr(path, "/../") != NULL)) {
        return "its path is not a full one";
    }

    if (ds_is_backups(path)) {
        return "it belongs to Time Machine";
    }

    if (lstat(path, &st) != 0) {
        return "it is no longer there";
    }

    if (ds_is_backups_device(st.st_dev)) {      // by whatever path it was reached
        return "its disk is Time Machine's, or may be";
    }

    if (strcasestr(path, ".sparsebundle/") != NULL) {
        return "it is a part of a disk image";
    }

    if (ds_contains(DATA_VOLUME, p)) {
        p += sizeof(DATA_VOLUME) - 1;
    }

    if ((parts(p) <= 1) || ds_contains("/System", p) || ((st.st_flags & (SF_RESTRICTED | SF_IMMUTABLE | UF_IMMUTABLE)) != 0)) {
        return "macOS needs it, or it is locked";
    }

    if (S_ISDIR(st.st_mode) && holds_disk(path)) {
        return "it is a whole disk, or a disk is mounted in it";
    }

    if (ds_contains("/Users", p)) {
        const char * rest = strchr(p + sizeof("/Users"), '/');

        if (rest == NULL) {
            return "it is a home folder";
        }

        for (size_t i = 0; i < (sizeof(home) / sizeof(home[0])); i++) {
            if (strcmp(rest + 1, home[i]) == 0) {
                return "it is one of a home folder's own folders";
            }
        }
    }
    const char * own = getenv("HOME");

    if ((own != NULL) && ds_contains(p, own)) {
        return "your home folder is in it";
    }
    return NULL;
}

// ---- All of it, now - notes §4 ------------------------------------------------------------------------------------------

static const char * must_stay(const FTSENT * at, dev_t disk) {
    const struct stat * st = at->fts_statp;

    if (ds_is_backups_name(at->fts_name) || ds_is_backups(at->fts_path)) {
        return "Time Machine's backups are in it";
    }

    switch (at->fts_info) {
        case FTS_DNR:
        case FTS_ERR:
        case FTS_NS:
        case FTS_DC:
            return "not all of it could be looked at";

        default:
            break;
    }

    if (st->st_dev != disk) {
        return "another disk is mounted in it";
    }

    if ((st->st_flags & (UF_IMMUTABLE | SF_IMMUTABLE | UF_APPEND | SF_APPEND | SF_RESTRICTED)) != 0) {
        return "something in it is locked";
    }

    if ((st->st_flags & SF_DATALESS) != 0) {
        return "some of it is only in iCloud, and would go from there too";
    }
    return NULL;
}

bool ds_look(const char * path, tDsSeen * seen, char * why, size_t len) {
    char *       paths[] = {(char *)path, NULL};
    struct stat  top;
    FTS *        all     = (lstat(path, &top) == 0) ? fts_open(paths, FTS_PHYSICAL | FTS_XDEV | FTS_NOCHDIR, NULL) : NULL;
    FTSENT *     at;
    const char * stays   = (all == NULL) ? "it is no longer there" : NULL;

    *seen = (tDsSeen){
        .inode = (all != NULL) ? top.st_ino : 0
    };

    while ((stays == NULL) && ((errno = 0), (at = fts_read(all)) != NULL)) {
        if (at->fts_info == FTS_DP) {
            continue;
        }
        stays = must_stay(at, top.st_dev);

        if ((stays == NULL) && !ds_seen_skips(at->fts_name)) {
            const struct stat * st = at->fts_statp;

            ds_seen_add(seen, st->st_ino, (uint64_t)st->st_size, ds_seen_date(at->fts_name, ((int64_t)st->st_mtimespec.tv_sec * 1000000000ll) + st->st_mtimespec.tv_nsec), S_ISREG(st->st_mode));
        }
    }

    if ((stays == NULL) && (errno != 0)) {
        stays = "not all of it could be looked at";
    }

    if (all != NULL) {
        fts_close(all);
    }

    if (stays != NULL) {
        snprintf(why, len, "%s", stays);
    }
    return stays == NULL;
}

bool ds_as_seen(const tDsSeen * a, const tDsSeen * b) {
    return (a->inode == b->inode) && (a->count == b->count) && (a->size == b->size) && (a->inodes == b->inodes) && (a->newest == b->newest);
}

static bool still(const char * path, const tDsSeen * as, char * why, size_t len) {
    tDsSeen seen;

    if (!ds_look(path, &seen, why, len)) {
        return false;
    }

    if (!ds_as_seen(&seen, as)) {
        snprintf(why, len, "it has changed since it was looked at: search again");
        return false;
    }
    return true;
}

// ---- What is left ----------------------------------------------------------------------------------------------------

static bool apart(const char * a, const char * b) {
    struct stat x, y;
    char        realA[PATH_MAX], realB[PATH_MAX];

    if ((lstat(a, &x) != 0) || (lstat(b, &y) != 0) || ((x.st_dev == y.st_dev) && (x.st_ino == y.st_ino))) {
        return false;
    }

    if ((realpath(a, realA) == NULL) || (realpath(b, realB) == NULL)) {
        return false;
    }
    return !ds_contains(realA, realB) && !ds_contains(realB, realA);
}

bool ds_copy_remains(const char * path, const char *const * copies, int count, tDsActing * acting, char * why, size_t len) {
    uint8_t mine[DS_HASH_BYTES], other[DS_HASH_BYTES];
    bool    read = false;

    for (int i = 0; i < count; i++) {
        if (!apart(path, copies[i])) {
            continue;
        }

        if (!read && !ds_fresh_hash(path, mine, &acting->bytesRead, acting->stop)) {
            snprintf(why, len, "it could not be read again to check it");
            return false;
        }
        read = true;

        if (ds_fresh_hash(copies[i], other, &acting->bytesRead, acting->stop) && (memcmp(mine, other, sizeof(mine)) == 0)) {
            return true;
        }
    }

    snprintf(why, len, "no other copy with the same contents is left");
    return false;
}

// ---- The changes -----------------------------------------------------------------------------------------------------

static void note(const tDsActing * acting, const char * what, const char * path, const char * to) {
    FILE *    f   = (acting->history != NULL) ? fopen(acting->history, "a") : NULL;
    time_t    now = time(NULL);
    struct tm local;
    char      when[32];

    if (f == NULL) {
        return;
    }
    localtime_r(&now, &local);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &local);
    fprintf(f, "%s  %s  %s%s%s\n", when, what, path, (to[0] != '\0') ? "  ->  " : "", to);
    fclose(f);
}

static bool delete_all(const char * path, char * why, size_t len) {
    removefile_state_t state = removefile_state_alloc();
    bool               good  = removefile(path, state, REMOVEFILE_RECURSIVE) == 0;

    if (!good) {
        snprintf(why, len, "%s", strerror(errno));
    }
    removefile_state_free(state);
    return good;
}

// "name.ext", then "name 2.ext" and on
static bool new_name(const char * folder, const char * name, int attempt, char * out, size_t len) {
    const char * dot = strrchr(name, '.');

    if (attempt == 1) {
        return snprintf(out, len, "%s/%s", folder, name) < (int)len;
    }

    if ((dot == NULL) || (dot == name)) {
        return snprintf(out, len, "%s/%s %d", folder, name, attempt) < (int)len;
    }
    return snprintf(out, len, "%s/%.*s %d%s", folder, (int)(dot - name), name, attempt, dot) < (int)len;
}

// Written to the disk itself, not only handed to it, before the original goes
static bool flush_all(const char * path) {
    char *   paths[] = {(char *)path, NULL};
    FTS *    all     = fts_open(paths, FTS_PHYSICAL | FTS_NOCHDIR, NULL);
    FTSENT * at;
    bool     good    = all != NULL;

    while (good && ((at = fts_read(all)) != NULL)) {
        if ((at->fts_info != FTS_F) && (at->fts_info != FTS_DP)) {
            continue;
        }
        int fd = open(at->fts_path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);

        good = (fd >= 0) && (fsync(fd) == 0);

        if (good && (at->fts_level == 0)) {     // the last: the drive's own memory too, where it can be told to
            fcntl(fd, F_FULLFSYNC);
        }

        if (fd >= 0) {
            close(fd);
        }
    }

    if (all != NULL) {
        fts_close(all);
    }
    return good;
}

// Onto another disk: copied, read back and compared, and only then deleted here - notes §3
static bool copy_across(const char * path, const char * to, const tDsSeen * as, tDsActing * acting, char * why, size_t len) {
    uint8_t     before[DS_HASH_BYTES], after[DS_HASH_BYTES];
    struct stat there;

    if (!ds_fresh_hash(path, before, &acting->bytesRead, acting->stop)) {
        snprintf(why, len, "it could not all be read, so it was not moved");
        return false;
    }
    // into a new folder of our own there, so that clearing up after a failure can only ever clear what we made
    char        own[PATH_MAX], copy[PATH_MAX];

    if (  (snprintf(own, sizeof(own), "%.*s/.DiskSweep-XXXXXXXX", (int)(leaf(to) - to - 1), to) >= (int)sizeof(own)) || (mkdtemp(own) == NULL)
       || (snprintf(copy, sizeof(copy), "%s/%s", own, leaf(to)) >= (int)sizeof(copy))) {
        snprintf(why, len, "it could not be copied there: %s", strerror(errno));
        return false;
    }

    if (copyfile(path, copy, NULL, COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_NOFOLLOW_SRC) != 0) {
        snprintf(why, len, "copying failed: %s", strerror(errno));
        removefile(own, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }

    if (!flush_all(copy)) {
        snprintf(why, len, "the copy could not be written out: %s", strerror(errno));
        removefile(own, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }

    if (!ds_fresh_hash(copy, after, &acting->bytesRead, acting->stop) || (memcmp(before, after, sizeof(before)) != 0)) {
        snprintf(why, len, "the copy did not read back the same, so the original stays");
        removefile(own, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }

    if ((lstat(to, &there) == 0) || (rename(copy, to) != 0)) {
        snprintf(why, len, "something else took its name there, so the original stays");
        removefile(own, NULL, REMOVEFILE_RECURSIVE);
        return false;
    }
    rmdir(own);

    if (!still(path, as, why, len)) {
        snprintf(why, len, "it was copied, but the original changed meanwhile, so both are kept");
        note(acting, "Copied", path, to);
        return false;
    }

    if (!delete_all(path, why, len)) {
        snprintf(why, len, "it was copied, but the original could not all be deleted");
        note(acting, "Copied", path, to);
        return false;
    }
    return true;
}

static bool move_to(const char * path, const char * folder, const tDsSeen * as, tDsActing * acting, char * to, size_t toLen, char * why, size_t len) {
    char        from[PATH_MAX], into[PATH_MAX];
    struct stat st;

    if (ds_is_backups(folder)) {
        snprintf(why, len, "nothing is moved to a Time Machine disk");
        return false;
    }

    if ((realpath(path, from) == NULL) || (realpath(folder, into) == NULL) || (stat(into, &st) != 0) || !S_ISDIR(st.st_mode)) {
        snprintf(why, len, "the folder to move it to is not there");
        return false;
    }

    if (ds_is_backups(into) || ds_is_backups_device(st.st_dev) || (strcasestr(into, ".sparsebundle") != NULL)) {                  // the folder chosen may have been a link there
        snprintf(why, len, "nothing is moved to a Time Machine disk");
        return false;
    }

    if (ds_contains(from, into)) {
        snprintf(why, len, "it cannot be moved into itself");
        return false;
    }

    for (int i = 1; i < TRIES_MAX; i++) {
        if (!new_name(folder, leaf(path), i, to, toLen)) {
            snprintf(why, len, "its path would be too long there");
            return false;
        }

        if (lstat(to, &st) == 0) {
            continue;
        }

        if (renamex_np(path, to, RENAME_EXCL) == 0) {
            return true;
        }

        if (errno == EEXIST) {
            continue;
        }

        if ((errno == EXDEV) || (errno == ENOTSUP)) {
            return copy_across(path, to, as, acting, why, len);
        }
        snprintf(why, len, "%s", strerror(errno));
        return false;
    }

    snprintf(why, len, "too many there have its name");
    return false;
}

bool ds_act(const char * path, tDsAction action, const char * folder, const tDsSeen * as, tDsActing * acting, char * why, size_t len) {
    static const char *const said[]       = {"Trash ", "Delete", "Move  "};
    const char *             never        = ds_never(path);
    char                     to[PATH_MAX] = "";
    bool                     good         = false;

    why[0] = '\0';

    if (never != NULL) {
        snprintf(why, len, "%s", never);
        return false;
    }
    tDsSeen                  now;

    if ((as != NULL) ? !still(path, as, why, len) : !ds_look(path, &now, why, len)) {       // the last thing before it goes
        return false;
    }
    as     = (as != NULL) ? as : &now;

    switch (action) {
        case eDsToTrash:
            good = ds_trash(path, why, len);
            break;

        case eDsDelete:
            good = delete_all(path, why, len);
            break;

        case eDsMove:
            good = move_to(path, folder, as, acting, to, sizeof(to), why, len);
            break;
    }

    if (good) {
        note(acting, said[action], path, to);
    }
    return good;
}
