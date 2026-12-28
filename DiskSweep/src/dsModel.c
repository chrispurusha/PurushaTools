/*
 * DiskSweep - what the window shows and does.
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

// Notes: Docs/code-notes/dsModel.md

#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "dsBackups.h"
#include "dsClean.h"
#include "dsFine.h"
#include "dsModel.h"
#include "prefs.h"
#include "synthlibUpdate.h"

#define DATA_VOLUME     "/System/Volumes/Data"
#define LARGEST_MAX     (5000)
#define LARGEST_FROM    (1000000ull)
#define SMALLEST_DEF    (1000000)
#define PROBLEMS        (6)

typedef struct {
    uint32_t node;
    uint32_t group;                 // DS_NONE from the space lists
} tJob;

static tDsPlace         gPlaces[DS_PLACES_MAX];
static int              gPlaceCount;

static tDsTree          gTree;
static tDsDupes         gDupes;
static tDsDupes         gLive;                 // the duplicates found while the rest are read: a view into gDupes
static const tDsDupes * gView   = &gDupes;     // the one on show
static double           gListed;               // when the lists were last made during a search
static tDsBusy          gListedIn;
static void             (*gFinished)(void);
static bool             gReady;
static int              gGeneration;
static _Atomic int      gBusy;
static _Atomic bool     gStop, gDone;
static double           gStarted;
static bool             gGood;

static uint32_t *       gShown;
static uint32_t         gShownCount;
static uint32_t         gFineHidden;           // sets not shown, as but one copy is not fine where it is
static bool             gFilesMode, gOtherNames;
static uint32_t         gFound[2];             // folders, files
static bool             gMineOnly = true, gBySpare;
static uint64_t         gShownTaken, gShownSpare;

static uint32_t         gFolder = DS_NONE;
static uint32_t *       gInside;
static uint32_t         gInsideCount;
static uint32_t *       gLargest;
static uint32_t         gLargestCount;

static tJob *           gJobs;
static uint32_t         gJobCount;
static _Atomic uint32_t gJobsDone;
static tDsAction        gAction;
static char             gMoveTo[DS_PATH_MAX];
static tDsActing        gActing;
static uint32_t         gSucceeded;
static uint64_t         gFreed;
static char             gProblems[2400];
static uint32_t         gProblemCount;

static char             gMessage[300];
static bool             gBad;
static char             gHistory[1200];

static double now(void) {
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + ((double)t.tv_nsec * 1e-9);
}

const char * ds_size(uint64_t bytes) {
    static _Thread_local char texts[8][24];
    static _Thread_local int  next;
    char *                    out = texts[next = (next + 1) % 8];
    double                    b   = (double)bytes;

    if (b >= 1e12) {
        snprintf(out, 24, "%.2f TB", b / 1e12);
    } else if (b >= 1e9) {
        snprintf(out, 24, "%.2f GB", b / 1e9);
    } else if (b >= 1e6) {
        snprintf(out, 24, "%.1f MB", b / 1e6);
    } else if (b >= 1e3) {
        snprintf(out, 24, "%.0f KB", b / 1e3);
    } else {
        snprintf(out, 24, "%.0f bytes", b);
    }
    return out;
}

// ---- The places --------------------------------------------------------------------------------------------------------

static void add_place(const char * path, const char * label, bool disk, bool added, bool on) {
    tDsPlace *    p = &gPlaces[gPlaceCount];
    struct statfs fs;
    char          key[1100];

    if ((gPlaceCount >= DS_PLACES_MAX) || ds_is_backups(path)) {
        return;
    }

    for (int i = 0; i < gPlaceCount; i++) {
        if (strcmp(gPlaces[i].path, path) == 0) {
            return;
        }
    }

    memset(p, 0, sizeof(*p));
    snprintf(p->path, sizeof(p->path), "%s", path);
    snprintf(p->label, sizeof(p->label), "%s", label);
    p->added = added;

    if (disk && (statfs(path, &fs) == 0)) {
        p->size = (uint64_t)fs.f_blocks * fs.f_bsize;
        p->used = p->size - ((uint64_t)fs.f_bavail * fs.f_bsize);
    }
    snprintf(key, sizeof(key), "search:%s", path);
    p->on    = prefs_get_int(key, on ? 1 : 0) != 0;
    gPlaceCount++;
}

static void save_added(void) {
    char key[32];
    int  n = 0;

    for (int i = 0; i < gPlaceCount; i++) {
        if (gPlaces[i].added) {
            snprintf(key, sizeof(key), "folder%d", n++);
            prefs_set_string(key, gPlaces[i].path);
        }
    }

    prefs_set_int("folders", n);
}

static atomic_bool gDisksKnown, gDisksAsked;      // which are Time Machine's: whether macOS said, and whether it has just been asked
static atomic_bool gAsking;

static void find_places(void) {
    struct statfs * mounts = NULL;
    int             count  = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    const char *    only   = getenv("DISKSWEEP_FOLDER");          // tests: one folder, and nothing of the Mac's own
    const char *    home   = getenv("HOME");
    bool            on     = true;

    gPlaceCount = 0;

    if (only != NULL) {
        add_place(only, "Test folder", false, true, true);
        free(mounts);
        return;
    }
    add_place(DATA_VOLUME, "This Mac", true, false, true);

    if (home != NULL) {
        add_place(home, "Home folder", false, false, false);
    }

    for (int i = 0; i < count; i++) {
        const char * on_ = mounts[i].f_mntonname;

        if ((strncmp(on_, "/Volumes/", 9) == 0) && ((mounts[i].f_flags & MNT_DONTBROWSE) == 0) && ((mounts[i].f_flags & MNT_LOCAL) != 0)) {
            add_place(on_, on_ + 9, true, false, false);
        }
    }

    free(mounts);

    for (long i = 0; i < prefs_get_int("folders", 0); i++) {
        char key[32], path[1024];

        snprintf(key, sizeof(key), "folder%ld", i);
        snprintf(path, sizeof(path), "%s", prefs_get_string(key, ""));

        if ((path[0] != '\0') && !ds_is_backups(path) && (access(path, F_OK) == 0)) {
            add_place(path, strrchr(path, '/') + 1, false, true, on);
        }
    }
}

// notes §6: a disk connected or ejected since
static uint64_t disks_now(void) {
    struct statfs * mounts = NULL;
    int             count  = getmntinfo_r_np(&mounts, MNT_NOWAIT);
    uint64_t        sum    = 0;

    for (int i = 0; i < count; i++) {
        uint64_t x = 14695981039346656037ull ^ (uint32_t)mounts[i].f_fsid.val[0];

        for (const char * p = mounts[i].f_mntonname; *p != '\0'; p++) {
            x = (x ^ (uint8_t)*p) * 1099511628211ull;
        }

        sum += x;                               // in any order
    }

    free(mounts);
    return sum;
}

static void * ask_about_disks(void * unused) {
    (void)unused;
    atomic_store(&gDisksKnown, ds_find_backups());
    atomic_store(&gDisksAsked, true);
    return NULL;
}

static void watch_disks(void) {
    static uint64_t seen;
    static double   looked, asked;
    pthread_t       thread;

    if (atomic_exchange(&gDisksAsked, false)) {
        find_places();
        atomic_store(&gAsking, false);
    }

    if (atomic_load(&gAsking) || ((now() - looked) < 1.5)) {
        return;
    }
    looked = now();
    uint64_t        disks = disks_now();

    if ((disks == seen) && (atomic_load(&gDisksKnown) || ((looked - asked) < 15.0))) {
        return;
    }
    asked  = looked;
    atomic_store(&gAsking, true);

    if (pthread_create(&thread, NULL, ask_about_disks, NULL) == 0) {
        pthread_detach(thread);
        seen = disks;
    } else {
        atomic_store(&gAsking, false);
    }
}

bool ds_disks_known(void) {
    return atomic_load(&gDisksKnown);
}

int ds_place_count(void) {
    return gPlaceCount;
}

const tDsPlace * ds_place(int index) {
    return &gPlaces[index];
}

void ds_place_toggle(int index) {
    char key[1100];

    gPlaces[index].on = !gPlaces[index].on;
    snprintf(key, sizeof(key), "search:%s", gPlaces[index].path);
    prefs_set_int(key, gPlaces[index].on ? 1 : 0);
}

void ds_place_add(const char * path) {
    char         real[PATH_MAX];

    ds_find_backups();

    if (ds_is_backups(path) || (realpath(path, real) == NULL) || ds_is_backups(real)) {
        snprintf(gMessage, sizeof(gMessage), "%s", ds_disks_known() ? "Time Machine's disks and folders are never searched." : "macOS has not said which disks are Time Machine's, so no other disk is touched for now.");
        gBad = true;
        return;
    }
    const char * slash = strrchr(path, '/');

    add_place(path, ((slash != NULL) && (slash[1] != '\0')) ? (slash + 1) : path, false, true, true);

    for (int i = 0; i < gPlaceCount; i++) {
        if ((strcmp(gPlaces[i].path, path) == 0) && !gPlaces[i].on) {
            ds_place_toggle(i);
        }
    }

    save_added();
}

void ds_place_remove(int index) {
    memmove(&gPlaces[index], &gPlaces[index + 1], (size_t)(gPlaceCount - index - 1) * sizeof(gPlaces[0]));
    gPlaceCount--;
    save_added();
}

uint64_t ds_smallest(void) {
    return (uint64_t)prefs_get_int("smallest", SMALLEST_DEF);
}

void ds_set_smallest(uint64_t bytes) {
    prefs_set_int("smallest", (long)bytes);
}

bool ds_ignoring(void) {
    return prefs_get_int("ignoreMacFiles", 1) != 0;
}

void ds_set_ignoring(bool on) {
    prefs_set_int("ignoreMacFiles", on ? 1 : 0);
}

// One ticked place may hold another, by its path or by being the disk the other is on
static bool in_another(int index) {
    struct stat mine, other;

    for (int i = 0; i < gPlaceCount; i++) {
        if ((i == index) || !gPlaces[i].on) {
            continue;
        }

        if (  (stat(gPlaces[index].path, &mine) == 0) && (stat(gPlaces[i].path, &other) == 0) && (mine.st_dev == other.st_dev)
           && ((strcmp(gPlaces[i].path, DATA_VOLUME) == 0) || ds_contains(gPlaces[i].path, gPlaces[index].path))) {
            return true;
        }
    }

    return false;
}

// ---- The lists ----------------------------------------------------------------------------------------------------------

uint64_t ds_room(uint32_t node) {
    bool adding = (atomic_load(&gBusy) == eDsScanning) && (gTree.nodes[node].kind == eDsFolder);

    return adding ? atomic_load(&gTree.soFar[node]) : gTree.nodes[node].alloc;
}

typedef struct {
    uint64_t room;                  // as it was when sorting began: it grows meanwhile
    uint32_t node;
} tSized;

static int by_alloc(const void * a, const void * b) {
    uint32_t x = ((const tSized *)a)->node, y = ((const tSized *)b)->node;

    if (((const tSized *)a)->room != ((const tSized *)b)->room) {
        return (((const tSized *)a)->room > ((const tSized *)b)->room) ? -1 : 1;
    }
    return (x < y) ? -1 : (x > y);
}

static void sort_by_room(uint32_t * nodes, uint32_t count) {
    tSized * all = malloc(((size_t)count + 1) * sizeof(*all));

    for (uint32_t i = 0; (all != NULL) && (i < count); i++) {
        all[i] = (tSized){
            ds_room(nodes[i]), nodes[i]
        };
    }

    if (all != NULL) {
        qsort(all, count, sizeof(*all), by_alloc);
    }

    for (uint32_t i = 0; (all != NULL) && (i < count); i++) {
        nodes[i] = all[i].node;
    }

    free(all);
}

typedef struct {
    uint64_t taken, spare;          // without the copies that are fine where they are
    uint32_t group;
} tSizedGroup;

static int by_order(const void * a, const void * b) {
    const tSizedGroup * x = a, * y = b;
    uint64_t            m = gBySpare ? x->spare : x->taken, n = gBySpare ? y->spare : y->taken;

    if (m != n) {
        return (m > n) ? -1 : 1;
    }
    return (x < y) ? -1 : (x > y);
}

static bool is_mine(uint32_t node) {
    return (gTree.nodes[node].flags & DS_SYSTEM) == 0;
}

// notes §7: it is where duplicates are fine
bool ds_node_fine(uint32_t node) {
    char path[DS_PATH_MAX];

    return (ds_fine_count() > 0) && ds_path(&gTree, node, path, sizeof(path)) && ds_fine_here(path);
}

// Never to go as a duplicate: it is there, or such a folder is in it
bool ds_node_stays(uint32_t node) {
    char path[DS_PATH_MAX];

    return (ds_fine_count() > 0) && ds_path(&gTree, node, path, sizeof(path)) && (ds_fine_here(path) || ds_fine_within(path));
}

uint32_t ds_group_fine(uint32_t group) {
    const tDsGroup * g = &gView->groups[group];
    uint32_t         n = 0;

    for (uint32_t k = 0; (ds_fine_count() > 0) && (k < g->count); k++) {
        uint32_t node = gView->members[g->first + k];

        n += !ds_gone(&gTree, node) && ds_node_fine(node);
    }

    return n;
}

void ds_group_room(uint32_t group, uint64_t * taken, uint64_t * spare) {
    const tDsGroup * g    = &gView->groups[group];
    uint32_t         n    = 0;
    uint32_t *       rest = NULL;

    *taken = g->taken;
    *spare = g->spare;

    if ((ds_group_fine(group) == 0) || ((rest = malloc((size_t)g->count * sizeof(*rest))) == NULL)) {
        return;
    }

    for (uint32_t k = 0; k < g->count; k++) {
        if (!ds_node_fine(gView->members[g->first + k])) {
            rest[n++] = gView->members[g->first + k];
        }
    }

    *spare = ds_group_spare(&gTree, rest, n, taken);
    free(rest);
}

static void list_shown(void) {
    tSizedGroup * sized;

    free(gShown);
    gFineHidden = 0;
    gShown      = malloc(((size_t)gView->groupCount + 1) * sizeof(*gShown));
    gShownCount = 0;
    gShownTaken = 0;
    gShownSpare = 0;
    gFound[0]   = gFound[1] = 0;

    for (uint32_t g = 0; (gShown != NULL) && (g < gView->groupCount); g++) {
        const tDsGroup * group = &gView->groups[g];
        bool             mine  = !gMineOnly;

        if (gOtherNames && !group->namesDiffer) {
            continue;
        }

        for (uint32_t k = 0; !mine && (k < group->count); k++) {
            mine = is_mine(gView->members[group->first + k]) && !ds_gone(&gTree, gView->members[group->first + k]);
        }

        uint32_t         alive = ds_group_alive(gView, &gTree, g);

        if (!mine || (alive < 2)) {
            continue;
        }

        if ((alive - ds_group_fine(g)) < 2) {
            gFineHidden += group->folder != gFilesMode;
            continue;
        }
        gFound[group->folder ? 0 : 1]++;

        if (group->folder != gFilesMode) {
            gShown[gShownCount++] = g;
        }
    }

    sized = malloc(((size_t)gShownCount + 1) * sizeof(*sized));

    for (uint32_t i = 0; (sized != NULL) && (i < gShownCount); i++) {
        sized[i].group = gShown[i];
        ds_group_room(gShown[i], &sized[i].taken, &sized[i].spare);
        gShownTaken   += sized[i].taken;
        gShownSpare   += sized[i].spare;
    }

    if ((sized != NULL) && (gShownCount > 1)) {
        qsort(sized, gShownCount, sizeof(*sized), by_order);
    }

    for (uint32_t i = 0; (sized != NULL) && (i < gShownCount); i++) {
        gShown[i] = sized[i].group;
    }

    free(sized);
    gGeneration++;
}

static void list_inside(void) {
    ds_live_lock();
    uint32_t first = (gFolder == DS_NONE) ? 0 : gTree.nodes[gFolder].first;
    uint32_t count = (gFolder == DS_NONE) ? (uint32_t)gTree.rootCount : gTree.nodes[gFolder].count;

    free(gInside);
    gInside      = malloc(((size_t)count + 1) * sizeof(*gInside));
    gInsideCount = 0;

    for (uint32_t i = first; (gInside != NULL) && (i < (first + count)); i++) {
        if ((gTree.nodes[i].flags & DS_GONE) == 0) {
            gInside[gInsideCount++] = i;
        }
    }

    ds_live_unlock();
    sort_by_room(gInside, gInsideCount);
    gGeneration++;
}

static void list_largest(void) {
    bool     adding = atomic_load(&gBusy) == eDsScanning;
    uint32_t n = 0, room = 4096, count;

    free(gLargest);
    gLargest      = malloc(room * sizeof(*gLargest));
    gLargestCount = 0;
    ds_live_lock();
    count         = adding ? gTree.bigCount : atomic_load(&gTree.nodeCount);

    for (uint32_t k = 0; (gLargest != NULL) && (k < count); k++) {
        uint32_t i = adding ? gTree.big[k] : k;

        if ((gTree.nodes[i].kind != eDsFile) || (gTree.nodes[i].alloc < LARGEST_FROM) || (gMineOnly && !is_mine(i)) || ds_gone(&gTree, i)) {
            continue;
        }

        if (n == room) {
            uint32_t * more = realloc(gLargest, (room *= 2) * sizeof(*more));

            if (more == NULL) {
                break;
            }
            gLargest = more;
        }
        gLargest[n++] = i;
    }

    ds_live_unlock();
    sort_by_room(gLargest, n);
    gLargestCount = (n < LARGEST_MAX) ? n : LARGEST_MAX;
}

static void list_all(void) {
    if (gReady || (ds_showing() && (atomic_load(&gTree.nodeCount) > 0))) {
        list_shown();
        list_inside();
        list_largest();
    }
}

// ---- The work, on a thread of its own - notes §1 --------------------------------------------------------------------------

static void * search(void * unused) {
    const char * roots[DS_PLACES_MAX];
    int          count = 0;

    (void)unused;
    ds_find_backups();

    for (int i = 0; i < gPlaceCount; i++) {
        if (gPlaces[i].on && !in_another(i)) {
            roots[count++] = gPlaces[i].path;
        }
    }

    gGood = ds_tree_scan(&gTree, roots, count, &gStop);

    if (gGood) {
        atomic_store(&gBusy, eDsReading);
        gGood = ds_dupes_find(&gDupes, &gTree, ds_smallest(), &gStop);
    }
    atomic_store(&gDone, true);
    return NULL;
}

static void problem(const char * path, const char * why) {
    size_t at = strlen(gProblems);

    if (gProblemCount++ < PROBLEMS) {
        snprintf(&gProblems[at], sizeof(gProblems) - at, "%s\n%s\n\n", path, why);
    }
}

// The copies of a job that nothing is ticked for
static int copies_of(const tJob * job, char ** copies, int max) {
    const tDsGroup * group = &gDupes.groups[job->group];
    char             path[DS_PATH_MAX];
    int              n     = 0;

    for (uint32_t k = 0; (k < group->count) && (n < max); k++) {
        uint32_t node = gDupes.members[group->first + k];

        if ((node != job->node) && !ds_gone(&gTree, node) && ((gTree.nodes[node].flags & DS_MARK_DUPE) == 0) && !ds_node_fine(node) && ds_path(&gTree, node, path, sizeof(path))) {
            copies[n] = strdup(path);
            n        += copies[n] != NULL;
        }
    }

    return n;
}

static void run_job(const tJob * job) {
    char    path[DS_PATH_MAX], why[400] = "";
    char *  copies[16];
    int     n    = 0;
    bool    good;

    if (ds_gone(&gTree, job->node)) {       // it went with a folder it was in
        return;
    }

    if (!ds_path(&gTree, job->node, path, sizeof(path))) {
        problem(ds_name(&gTree, job->node), "its path is too long");
        return;
    }
    good = true;

    if (job->group != DS_NONE) {
        n    = copies_of(job, copies, 16);
        good = ds_copy_remains(path, (const char *const *)copies, n, &gActing, why, sizeof(why));
    }
    tDsSeen seen = ds_seen_in_tree(&gTree, job->node);

    good = good && ds_act(path, gAction, gMoveTo, &seen, &gActing, why, sizeof(why));

    if (good) {
        gFreed += gTree.nodes[job->node].alloc;
        gSucceeded++;
        ds_tree_remove(&gTree, job->node);
    } else {
        problem(path, why);
    }

    for (int i = 0; i < n; i++) {
        free(copies[i]);
    }
}

static void * act(void * unused) {
    (void)unused;
    ds_find_backups();                          // one may have been connected since

    for (uint32_t i = 0; (i < gJobCount) && !atomic_load(&gStop); i++) {
        run_job(&gJobs[i]);
        atomic_store(&gJobsDone, i + 1);
    }

    for (uint32_t g = 0; g < gDupes.groupCount; g++) {
        tDsGroup * group = &gDupes.groups[g];
        bool       lost  = false;

        for (uint32_t k = 0; !lost && (k < group->count); k++) {
            lost = ds_gone(&gTree, gDupes.members[group->first + k]);
        }

        if (lost) {
            group->spare = ds_group_spare(&gTree, &gDupes.members[group->first], group->count, &group->taken);
        }
    }

    atomic_store(&gDone, true);
    return NULL;
}

void ds_work_done(void) {
    atomic_store(&gDone, true);
}

_Atomic bool * ds_stop_flag(void) {
    return &gStop;
}

void ds_say(const char * text, bool bad) {
    snprintf(gMessage, sizeof(gMessage), "%s", text);
    gBad = bad;
}

bool ds_begin(tDsBusy busy, void * (*work)(void *), void (*finished)(void)) {
    pthread_t thread;

    if (atomic_load(&gBusy) != eDsIdle) {
        return false;
    }
    atomic_store(&gStop, false);
    atomic_store(&gDone, false);
    atomic_store(&gBusy, busy);
    gStarted    = now();
    gMessage[0] = '\0';
    gBad        = false;
    gFinished   = finished;
    gListed     = 0.0;
    gListedIn   = eDsIdle;

    if (pthread_create(&thread, NULL, work, NULL) != 0) {
        atomic_store(&gBusy, eDsIdle);
        return false;
    }
    pthread_detach(thread);
    return true;
}

static void search_finished(void);
static void act_finished(void);

void ds_start(void) {
    int on = 0;

    for (int i = 0; i < gPlaceCount; i++) {
        on += gPlaces[i].on;
    }

    if ((atomic_load(&gBusy) != eDsIdle)) {
        return;
    }

    if (on == 0) {
        snprintf(gMessage, sizeof(gMessage), "Tick at least one place to search.");
        gBad = true;
        return;
    }
    gReady      = false;
    gFolder     = DS_NONE;
    gShownCount = gInsideCount = gLargestCount = 0;
    ds_dupes_free(&gDupes);
    memset(&gLive, 0, sizeof(gLive));
    gView       = &gLive;
    gFound[0]   = gFound[1] = 0;
    gGeneration++;

    if (!ds_tree_start(&gTree)) {
        ds_say("There is not enough memory to search.", true);
        return;
    }
    ds_ignore_mac_files(ds_ignoring());         // here, so that what is checked later is checked by the same rule
    ds_begin(eDsScanning, search, search_finished);
}

void ds_stop(void) {
    atomic_store(&gStop, true);
}

static void search_finished(void) {
    double took = now() - gStarted;

    gReady = gGood;
    gView  = &gDupes;

    if (!gGood) {
        bool full = atomic_load(&gTree.full);

        ds_dupes_free(&gDupes);
        ds_tree_free(&gTree);
        snprintf(gMessage, sizeof(gMessage), "%s", full ? "There were too many files to hold." : atomic_load(&gStop) ? "Stopped." : "Nothing could be searched there.");
        gBad        = !atomic_load(&gStop);
        gShownCount = gInsideCount = gLargestCount = 0;
        gFound[0]   = gFound[1] = 0;
        gFolder     = DS_NONE;
        gGeneration++;
        return;
    }

    if ((gTree.rootCount == 1) && (gFolder == DS_NONE)) {
        gFolder = 0;
    }
    list_all();
    snprintf(gMessage, sizeof(gMessage), "Looked at %u files and folders in %d:%02d.%s", atomic_load(&gTree.nodeCount), (int)took / 60, (int)took % 60,
             atomic_load(&gTree.full) ? " There were more than it can hold: search fewer places at once." : "");
    gBad = atomic_load(&gTree.full);
}

static void act_finished(void) {
    static const char *const said[] = {"moved to the Trash", "deleted", "moved"};
    char                     size[32];

    snprintf(size, sizeof(size), "%s", ds_size(gFreed));
    snprintf(gMessage, sizeof(gMessage), "%u %s %s, %s.%s%s", gSucceeded, (gSucceeded == 1) ? "item" : "items", said[gAction], size,
             ((gAction == eDsToTrash) && (gSucceeded > 0)) ? " Empty the Trash to get the room back." : "", atomic_load(&gStop) ? " Stopped before the rest." : "");
    list_all();

    if (gProblemCount > 0) {
        char title[80];

        if (gProblemCount > PROBLEMS) {
            size_t at = strlen(gProblems);

            snprintf(&gProblems[at], sizeof(gProblems) - at, "and %u more", gProblemCount - PROBLEMS);
        }
        snprintf(title, sizeof(title), "%u not done", gProblemCount);
        synthlib_update_native_dialog(title, gProblems, "OK", NULL, NULL, NULL);
    }
}

// notes §1: what a search has found so far, about once a second
static void list_so_far(void) {
    tDsBusy  busy  = ds_busy();
    double   t     = now();
    uint32_t found = atomic_load(&gDupes.liveCount);
    bool     fresh = (busy == eDsReading) ? (found != gLive.groupCount) : true;

    if ((atomic_load(&gTree.nodeCount) == 0) || (((t - gListed) < 0.7) && (gListedIn == busy))) {
        return;
    }

    if ((gTree.rootCount == 1) && (gFolder == DS_NONE)) {
        gFolder = 0;
    }

    if (busy == eDsReading) {
        gLive.members    = gDupes.liveMembers;
        gLive.groups     = gDupes.liveGroups;
        gLive.groupCount = found;
    }

    if ((gListedIn != busy) || (busy == eDsScanning)) {
        list_inside();
        list_largest();
    }

    if (fresh) {
        list_shown();
    }
    gListed   = t;
    gListedIn = busy;
}

void ds_model_tick(void) {
    if (atomic_load(&gBusy) == eDsIdle) {
        watch_disks();
    }

    if (atomic_exchange(&gDone, false)) {
        atomic_store(&gBusy, eDsIdle);
        gFinished();
        return;
    }

    if ((ds_busy() == eDsScanning) || (ds_busy() == eDsReading)) {
        list_so_far();
    }
    ds_clean_tick();
}

static void load_fine(void);

void ds_model_init(void) {
    const char * home     = getenv("HOME");
    const char * settings = getenv("DISKSWEEP_SETTINGS");
    char         folder[1100];

    snprintf(folder, sizeof(folder), "%s/Library/Application Support/%s", (home != NULL) ? home : "", (settings != NULL) ? settings : "DiskSweep");
    mkdir(folder, 0755);
    snprintf(gHistory, sizeof(gHistory), "%s/history.txt", folder);
    ds_clean_init(folder, gHistory);
    gFilesMode  = prefs_get_int("filesMode", 0) != 0;
    gOtherNames = prefs_get_int("otherNames", 0) != 0;
    gMineOnly   = prefs_get_int("mineOnly", 1) != 0;
    gBySpare    = prefs_get_int("bySpare", 0) != 0;
    load_fine();
    atomic_store(&gDisksKnown, ds_find_backups());
    find_places();
}

// ---- What the window asks -------------------------------------------------------------------------------------------------

tDsBusy ds_busy(void) {
    return (tDsBusy)atomic_load(&gBusy);
}

static int percent(uint64_t done, uint64_t of) {
    return (of > 0) ? (int)((100.0 * (double)done) / (double)of) : 0;
}

void ds_progress_text(char * out, size_t len) {
    int took = (int)(now() - gStarted);

    switch (ds_busy()) {
        case eDsScanning:
            snprintf(out, len, "Finding files: %u, %.1f GB   (%d:%02d)", atomic_load(&gTree.nodeCount), (double)atomic_load(&gTree.bytesFound) / 1e9, took / 60, took % 60);
            break;

        case eDsReading:
            snprintf(out, len, "%s: %d%% of %.1f GB   (%d:%02d)", (atomic_load(&gDupes.stage) < 2) ? "Comparing the beginnings of files" : "Comparing whole files",
                     percent(atomic_load(&gDupes.bytesRead), atomic_load(&gDupes.bytesToRead)), (double)atomic_load(&gDupes.bytesToRead) / 1e9, took / 60, took % 60);
            break;

        case eDsActing:
            snprintf(out, len, "%u of %u done, %.1f GB checked   (%d:%02d)", atomic_load(&gJobsDone), gJobCount, (double)atomic_load(&gActing.bytesRead) / 1e9, took / 60, took % 60);
            break;

        case eDsLooking:
        case eDsTidying:
            ds_clean_progress(out, len);
            break;

        default:
            out[0] = '\0';
            break;
    }
}

bool ds_ready(void) {
    return gReady;
}

bool ds_showing(void) {
    return gReady || (ds_busy() == eDsScanning) || (ds_busy() == eDsReading);
}

const char * ds_message(bool * bad) {
    *bad = gBad;
    return gMessage;
}

int ds_generation(void) {
    return gGeneration;
}

const tDsTree * ds_tree(void) {
    return &gTree;
}

const tDsDupes * ds_dupes(void) {
    return gView;
}

// What is ticked is always what can be seen
static void clear_hidden(void) {
    if ((ds_busy() == eDsIdle) && gReady && (ds_marked(true).count > 0)) {
        ds_unmark_all(true);
        ds_say("The list changed, so nothing in Duplicates is ticked now.", false);
    }
}

// ---- Where duplicates are fine - notes §7 ----------------------------------------------------------------------------

static void save_fine(void) {
    char key[32];

    for (int i = 0; i < ds_fine_count(); i++) {
        snprintf(key, sizeof(key), "fine%d", i);
        prefs_set_string(key, ds_fine(i));
    }

    prefs_set_int("fines", ds_fine_count());
    clear_hidden();
    list_all();
}

static void load_fine(void) {
    char key[32];

    for (long i = 0; i < prefs_get_int("fines", 0); i++) {
        snprintf(key, sizeof(key), "fine%ld", i);
        ds_fine_add(prefs_get_string(key, ""));             // whether its disk is connected or not
    }
}

void ds_fine_folder_add(const char * path) {
    char real[PATH_MAX], text[1300], shown[1024];

    if (ds_busy() != eDsIdle) {
        return;
    }

    if (ds_fine_add((realpath(path, real) != NULL) ? real : path)) {
        save_fine();
        snprintf(shown, sizeof(shown), "%s", ds_fine(ds_fine_count() - 1));
        snprintf(text, sizeof(text), "Duplicates are fine in %s now.", shown);
        ds_say(text, false);
    } else {
        ds_say("That folder is on the list already, or cannot be added.", true);
    }
}

void ds_fine_folder_remove(int index) {
    if (ds_busy() == eDsIdle) {
        ds_fine_remove(index);
        save_fine();
    }
}

uint32_t ds_fine_hidden(void) {
    return gFineHidden;
}

bool ds_files_mode(void) {
    return gFilesMode;
}

void ds_set_files_mode(bool on) {
    gFilesMode = on;
    clear_hidden();
    prefs_set_int("filesMode", on ? 1 : 0);
    list_all();
}

bool ds_other_names_only(void) {
    return gOtherNames;
}

void ds_set_other_names_only(bool on) {
    gOtherNames = on;
    clear_hidden();
    prefs_set_int("otherNames", on ? 1 : 0);
    list_all();
}

uint32_t ds_found(bool files) {
    return gFound[files ? 1 : 0];
}

bool ds_mine_only(void) {
    return gMineOnly;
}

void ds_set_mine_only(bool on) {
    gMineOnly = on;
    clear_hidden();
    prefs_set_int("mineOnly", on ? 1 : 0);
    list_all();
}

bool ds_by_spare(void) {
    return gBySpare;
}

void ds_set_by_spare(bool on) {
    gBySpare = on;
    prefs_set_int("bySpare", on ? 1 : 0);
    list_all();
}

uint32_t ds_shown_count(void) {
    return gShownCount;
}

uint32_t ds_shown(uint32_t index) {
    return gShown[index];
}

void ds_shown_totals(uint64_t * taken, uint64_t * spare) {
    *taken = gShownTaken;
    *spare = gShownSpare;
}

uint32_t ds_group_member(uint32_t group, uint32_t index) {
    const tDsGroup * g = &gView->groups[group];

    for (uint32_t k = 0; k < g->count; k++) {
        uint32_t node = gView->members[g->first + k];

        if (!ds_gone(&gTree, node) && (index-- == 0)) {
            return node;
        }
    }

    return DS_NONE;
}

uint32_t ds_group_live(uint32_t group) {
    return ds_group_alive(gView, &gTree, group);
}

uint32_t ds_group_of(uint32_t node) {
    for (uint32_t g = 0; (node != DS_NONE) && (g < gView->groupCount); g++) {
        for (uint32_t k = 0; k < gView->groups[g].count; k++) {
            if (gView->members[gView->groups[g].first + k] == node) {
                return g;
            }
        }
    }

    return DS_NONE;
}

uint32_t ds_inside_count(void) {
    return gInsideCount;
}

uint32_t ds_inside_node(uint32_t index) {
    return gInside[index];
}

uint32_t ds_folder(void) {
    return gFolder;
}

void ds_enter(uint32_t folder) {
    gFolder = folder;
    list_inside();
}

uint32_t ds_largest_count(void) {
    return gLargestCount;
}

uint32_t ds_largest(uint32_t index) {
    return gLargest[index];
}

const char * ds_history_path(void) {
    return gHistory;
}

// ---- The ticks -------------------------------------------------------------------------------------------------------------

static uint32_t unmarked(uint32_t group) {
    uint32_t n = 0, node;

    for (uint32_t k = 0; (node = ds_group_member(group, k)) != DS_NONE; k++) {
        n += ((gTree.nodes[node].flags & DS_MARK_DUPE) == 0) && !ds_node_fine(node);
    }

    return n;
}

void ds_mark_dupe(uint32_t group, uint32_t node) {
    if (ds_node_stays(node)) {
        ds_say(ds_node_fine(node) ? "Duplicates are fine in its folder, so it stays. The list of those is on the Search page."
               : "A folder where duplicates are fine is in it, so it stays.", true);
        return;
    }

    if (((gTree.nodes[node].flags & DS_MARK_DUPE) == 0) && (unmarked(group) < 2)) {
        snprintf(gMessage, sizeof(gMessage), "One copy always stays: untick another first.");
        gBad = true;
        return;
    }
    gMessage[0]              = '\0';
    gTree.nodes[node].flags ^= DS_MARK_DUPE;
}

void ds_mark_space(uint32_t node) {
    gTree.nodes[node].flags ^= DS_MARK_SPACE;
}

static bool keeps_better(tDsKeep keep, uint32_t a, uint32_t b) {
    char x[DS_PATH_MAX], y[DS_PATH_MAX];

    if (ds_node_stays(a) != ds_node_stays(b)) {
        return ds_node_stays(a);
    }

    if (is_mine(a) != is_mine(b)) {                 // what the Mac or an application uses is never the one to go
        return !is_mine(a);
    }

    if ((keep != eDsKeepShortest) && (gTree.nodes[a].modified != gTree.nodes[b].modified)) {
        return (gTree.nodes[a].modified < gTree.nodes[b].modified) == (keep == eDsKeepOldest);
    }
    return ds_path(&gTree, a, x, sizeof(x)) && ds_path(&gTree, b, y, sizeof(y)) && (strlen(x) < strlen(y));
}

static void mark_group(tDsKeep keep, uint32_t group) {
    uint32_t best = DS_NONE, node;                 // of those that are not fine where they are

    for (uint32_t k = 0; (node = ds_group_member(group, k)) != DS_NONE; k++) {
        if (!ds_node_fine(node)) {
            best = ((best == DS_NONE) || keeps_better(keep, node, best)) ? node : best;
        }
    }

    for (uint32_t k = 0; (node = ds_group_member(group, k)) != DS_NONE; k++) {
        gTree.nodes[node].flags &= (uint16_t) ~DS_MARK_DUPE;
        gTree.nodes[node].flags |= ((node != best) && is_mine(node) && !ds_node_stays(node)) ? DS_MARK_DUPE : 0;
    }
}

void ds_mark_extras(tDsKeep keep, uint32_t group) {
    if (group != DS_NONE) {
        mark_group(keep, group);
        return;
    }

    for (uint32_t i = 0; i < gShownCount; i++) {
        mark_group(keep, gShown[i]);
    }
}

static uint16_t mark_flag(bool dupes) {
    return dupes ? DS_MARK_DUPE : DS_MARK_SPACE;
}

void ds_unmark_all(bool dupes) {
    for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {
        gTree.nodes[i].flags &= (uint16_t) ~mark_flag(dupes);
    }
}

// Ticked, still there, and not in a folder that is ticked too
static bool counts(uint32_t node, uint16_t flag) {
    uint32_t parent = gTree.nodes[node].parent;

    if (((gTree.nodes[node].flags & flag) == 0) || ds_gone(&gTree, node)) {
        return false;
    }

    for ( ; parent != DS_NONE; parent = gTree.nodes[parent].parent) {
        if ((gTree.nodes[parent].flags & flag) != 0) {
            return false;
        }
    }

    return true;
}

static bool in_cloud(uint32_t node) {
    char path[DS_PATH_MAX];

    return ds_path(&gTree, node, path, sizeof(path)) && ((strstr(path, "/Library/Mobile Documents/") != NULL) || (strstr(path, "/Library/CloudStorage/") != NULL));
}

// The first few of what is ticked, a line each
void ds_marked_paths(bool dupes, char * out, size_t len) {
    uint32_t shown = 0, more = 0;
    size_t   at = 0;

    out[0] = '\0';

    for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {
        char path[DS_PATH_MAX];

        if (((gTree.nodes[i].flags & mark_flag(dupes)) == 0) || !counts(i, mark_flag(dupes)) || !ds_path(&gTree, i, path, sizeof(path))) {
            continue;
        }

        if ((shown == DS_NAMED) || ((at + strlen(path) + 40) > len)) {
            more++;
            continue;
        }
        at += (size_t)snprintf(&out[at], len - at, "%s\n", path);
        shown++;
    }

    if (more > 0) {
        snprintf(&out[at], len - at, "and %u more\n", more);
    }
}

tDsMarked ds_marked(bool dupes) {
    tDsMarked m = {0};

    for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {
        if (((gTree.nodes[i].flags & mark_flag(dupes)) != 0) && counts(i, mark_flag(dupes))) {
            m.count++;
            m.alloc  += gTree.nodes[i].alloc;
            m.system += !is_mine(i);
            m.cloud  += in_cloud(i);
        }
    }

    return m;
}

// notes §3: a folder ticked as a duplicate is checked whole, so what is ticked within it need not be
void ds_act_on_marked(bool dupes, tDsAction action, const char * folder) {
    uint32_t count = ds_marked(dupes).count;

    if ((ds_busy() != eDsIdle) || !gReady || (count == 0)) {
        return;
    }
    free(gJobs);
    gJobs     = malloc((size_t)count * sizeof(*gJobs));
    gJobCount = 0;

    if (gJobs == NULL) {
        return;
    }

    if (dupes) {
        for (uint32_t g = 0; g < gDupes.groupCount; g++) {
            for (uint32_t k = 0; k < gDupes.groups[g].count; k++) {
                uint32_t node = gDupes.members[gDupes.groups[g].first + k];

                if (counts(node, DS_MARK_DUPE) && (gJobCount < count)) {
                    gJobs[gJobCount++] = (tJob){
                        node, g
                    };
                }
            }
        }
    } else {
        for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {
            if (((gTree.nodes[i].flags & DS_MARK_SPACE) != 0) && counts(i, DS_MARK_SPACE) && (gJobCount < count)) {
                gJobs[gJobCount++] = (tJob){
                    i, DS_NONE
                };
            }
        }
    }
    gAction         = action;
    gSucceeded      = 0;
    gFreed          = 0;
    gProblemCount   = 0;
    gProblems[0]    = '\0';
    gActing.stop    = &gStop;
    gActing.history = gHistory;
    atomic_store(&gActing.bytesRead, 0);
    atomic_store(&gJobsDone, 0);
    snprintf(gMoveTo, sizeof(gMoveTo), "%s", (folder != NULL) ? folder : "");
    ds_begin(eDsActing, act, act_finished);
}
