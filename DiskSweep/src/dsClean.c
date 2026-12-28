/*
 * DiskSweep - the Clean up page: what is left over, and what is ticked of it.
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

// Notes: Docs/code-notes/dsClean.md

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dsBackups.h"
#include "dsClean.h"
#include "dsModel.h"
#include "synthlibUpdate.h"

#define PROBLEMS    (6)

static tDsLefts        gFound;                  // the worker's
static tDsLefts        gItems;                  // the window's
static int             gItemRoom;
static pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;
static tDsLeft *       gComing;                 // found and not yet in the window
static int             gComingCount, gComingRoom;
static bool            gLooked, gGood;
static tDsLeftKind     gKind;
static uint32_t *      gShown;
static uint32_t        gShownCount;
static int             gGeneration;

static tDsLeft *       gJobs;
static int             gJobCount;
static _Atomic int     gJobsDone;
static tDsTidy         gWhat;
static char            gKeep[1200], gHistory[1200];
static uint32_t        gSucceeded, gProblemCount;
static uint64_t        gRoom;
static char            gProblems[2400];
static bool            gQuiet;                  // looking again after a change, whose message stays

void ds_clean_init(const char * folder, const char * history) {
    snprintf(gKeep, sizeof(gKeep), "%s/Held", folder);
    snprintf(gHistory, sizeof(gHistory), "%s", history);
}

static bool add_to(tDsLeft ** items, int * count, int * room, const tDsLeft * item) {
    if (*count == *room) {
        int       more = (*room + 64) * 2;
        tDsLeft * all  = realloc(*items, (size_t)more * sizeof(*all));

        if (all == NULL) {
            return false;
        }
        *items = all;
        *room  = more;
    }
    (*items)[(*count)++] = *item;
    return true;
}

static int by_room(const void * a, const void * b) {
    const tDsLeft * x = &gItems.items[*(const uint32_t *)a], * y = &gItems.items[*(const uint32_t *)b];

    if (x->alloc != y->alloc) {
        return (x->alloc > y->alloc) ? -1 : 1;
    }
    return strcmp(x->path, y->path);
}

static void list_shown(void) {
    gGeneration++;
    free(gShown);
    gShown      = malloc(((size_t)gItems.count + 1) * sizeof(*gShown));
    gShownCount = 0;

    for (int i = 0; (gShown != NULL) && (i < gItems.count); i++) {
        if (gItems.items[i].kind == gKind) {
            gShown[gShownCount++] = (uint32_t)i;
        }
    }

    if (gShownCount > 1) {
        qsort(gShown, gShownCount, sizeof(*gShown), by_room);
    }
}

// ---- Looking ----------------------------------------------------------------------------------------------------------

static void one_found(const tDsLeft * item) {
    pthread_mutex_lock(&gLock);
    add_to(&gComing, &gComingCount, &gComingRoom, item);
    pthread_mutex_unlock(&gLock);
}

static void take_coming(void) {
    int before = gItems.count;

    pthread_mutex_lock(&gLock);

    for (int i = 0; i < gComingCount; i++) {
        add_to(&gItems.items, &gItems.count, &gItemRoom, &gComing[i]);
    }

    gComingCount = 0;
    pthread_mutex_unlock(&gLock);

    if (gItems.count != before) {
        list_shown();
    }
}

static void * look(void * unused) {
    const char * home = getenv("HOME");
    const char * test = getenv("DISKSWEEP_FOLDER");             // tests: a made-up home and system in one folder
    char         own[1100], system[1100];

    (void)unused;
    ds_find_backups();
    snprintf(own, sizeof(own), "%s%s", (test != NULL) ? test : (home != NULL) ? home : "", (test != NULL) ? "/home" : "");
    snprintf(system, sizeof(system), "%s%s", (test != NULL) ? test : "", (test != NULL) ? "/sys" : "");
    gGood = ds_left_find(&gFound, own, system, gKeep, one_found, ds_stop_flag());
    ds_work_done();
    return NULL;
}

static void looked(void) {
    uint32_t count = 0;
    uint64_t alloc = 0;

    take_coming();
    ds_left_free(&gFound);
    gLooked = true;

    for (int i = 0; i < gItems.count; i++) {
        count += !gItems.items[i].locked;
        alloc += gItems.items[i].locked ? 0 : gItems.items[i].alloc;
    }

    if (!gQuiet) {
        char text[200];

        snprintf(text, sizeof(text), "%s%u things that could go, %s.", gGood ? "" : "Stopped before the end. ", count, ds_size(alloc));
        ds_say(text, false);
    }
    gQuiet  = false;
}

static void look_again(void) {
    if (!ds_begin(eDsLooking, look, looked)) {
        return;
    }
    gItems.count = 0;
    list_shown();
}

void ds_clean_look(void) {
    if (ds_busy() == eDsIdle) {
        gQuiet  = false;
        gLooked = true;
        look_again();
    }
}

int ds_clean_generation(void) {
    return gGeneration;
}

void ds_clean_paths(char * out, size_t len) {
    uint32_t shown = 0, more = 0;
    size_t   at = 0;

    out[0] = '\0';

    for (uint32_t i = 0; i < gShownCount; i++) {
        const tDsLeft * item = &gItems.items[gShown[i]];

        if (!item->ticked) {
            continue;
        }

        if ((shown == DS_NAMED) || ((at + strlen(item->path) + 40) > len)) {
            more++;
            continue;
        }
        at += (size_t)snprintf(&out[at], len - at, "%s\n", item->path);
        shown++;
    }

    if (more > 0) {
        snprintf(&out[at], len - at, "and %u more\n", more);
    }
}

bool ds_clean_looked(void) {
    return gLooked;
}

void ds_clean_tick(void) {
    if (ds_busy() == eDsLooking) {
        take_coming();
    }
}

// ---- The list -----------------------------------------------------------------------------------------------------------

tDsLeftKind ds_clean_kind(void) {
    return gKind;
}

void ds_clean_set_kind(tDsLeftKind kind) {
    if (ds_busy() == eDsIdle) {
        ds_clean_tick_all(false);               // what is ticked is always what can be seen
    }
    gKind = kind;
    list_shown();
}

void ds_clean_kind_totals(tDsLeftKind kind, uint32_t * count, uint64_t * alloc) {
    *count = 0;
    *alloc = 0;

    for (int i = 0; i < gItems.count; i++) {
        if (gItems.items[i].kind == kind) {
            (*count)++;
            *alloc += gItems.items[i].alloc;
        }
    }
}

uint32_t ds_clean_count(void) {
    return gShownCount;
}

const tDsLeft * ds_clean_item(uint32_t index) {
    return &gItems.items[gShown[index]];
}

void ds_clean_toggle(uint32_t index) {
    tDsLeft * item = &gItems.items[gShown[index]];

    if (item->locked) {
        ds_say("That one is locked: its line says why.", true);
        return;
    }
    item->ticked = !item->ticked;
}

void ds_clean_tick_all(bool on) {
    for (uint32_t i = 0; i < gShownCount; i++) {
        gItems.items[gShown[i]].ticked = on && !gItems.items[gShown[i]].locked;
    }
}

uint32_t ds_clean_ticked(uint64_t * alloc) {
    uint32_t n = 0;

    *alloc = 0;

    for (uint32_t i = 0; i < gShownCount; i++) {
        if (gItems.items[gShown[i]].ticked) {
            n++;
            *alloc += gItems.items[gShown[i]].alloc;
        }
    }

    return n;
}

// ---- Doing ---------------------------------------------------------------------------------------------------------------

static void * tidy(void * unused) {
    tDsActing acting = {.stop = ds_stop_flag(), .history = gHistory};

    (void)unused;
    ds_find_backups();

    if (gWhat != eDsTidyBack) {
        ds_left_recheck(gJobs, gJobCount);
    }

    for (int i = 0; (i < gJobCount) && !atomic_load(ds_stop_flag()); i++) {
        const tDsLeft * job      = &gJobs[i];
        char            why[400] = "";
        bool            good     = false;

        switch (gWhat) {
            case eDsTidyHold:
                good = ds_left_hold(job, gKeep, &acting, why, sizeof(why));
                break;

            case eDsTidyDelete:
                good = ds_left_delete(job, gKeep, &acting, why, sizeof(why));
                break;

            case eDsTidyBack:
                good = ds_left_put_back(job, &acting, why, sizeof(why));
                break;
        }

        if (good) {
            gSucceeded++;
            gRoom += job->alloc;
        } else if (gProblemCount++ < PROBLEMS) {
            size_t at = strlen(gProblems);

            snprintf(&gProblems[at], sizeof(gProblems) - at, "%s\n%s\n\n", job->path, why);
        }
        atomic_store(&gJobsDone, i + 1);
    }

    ds_work_done();
    return NULL;
}

static void tidied(void) {
    static const char *const said[] = {"put in the holding area", "deleted", "put back"};
    char                     text[300], title[80];

    snprintf(text, sizeof(text), "%u %s %s, %s.%s", gSucceeded, (gSucceeded == 1) ? "item" : "items", said[gWhat], ds_size(gRoom),
             ((gWhat == eDsTidyHold) && (gSucceeded > 0)) ? " They keep their room until you delete them there." : "");

    if (gProblemCount > 0) {
        if (gProblemCount > PROBLEMS) {
            size_t at = strlen(gProblems);

            snprintf(&gProblems[at], sizeof(gProblems) - at, "and %u more", gProblemCount - PROBLEMS);
        }
        snprintf(title, sizeof(title), "%u not done", gProblemCount);
        synthlib_update_native_dialog(title, gProblems, "OK", NULL, NULL, NULL);
    }
    gQuiet = true;
    look_again();
    ds_say(text, false);
}

void ds_clean_do(tDsTidy what) {
    uint64_t alloc;
    uint32_t count = ds_clean_ticked(&alloc);

    if ((ds_busy() != eDsIdle) || (count == 0)) {
        return;
    }
    free(gJobs);
    gJobs         = malloc((size_t)count * sizeof(*gJobs));
    gJobCount     = 0;

    for (uint32_t i = 0; (gJobs != NULL) && (i < gShownCount); i++) {
        if (gItems.items[gShown[i]].ticked) {
            gJobs[gJobCount++] = gItems.items[gShown[i]];
        }
    }

    gWhat         = what;
    gSucceeded    = 0;
    gRoom         = 0;
    gProblemCount = 0;
    gProblems[0]  = '\0';
    atomic_store(&gJobsDone, 0);
    ds_begin(eDsTidying, tidy, tidied);
}

void ds_clean_progress(char * out, size_t len) {
    if (ds_busy() == eDsTidying) {
        snprintf(out, len, "%d of %d done", atomic_load(&gJobsDone), gJobCount);
    } else {
        snprintf(out, len, "Looking for what is left over: %d found", gItems.count);
    }
}
