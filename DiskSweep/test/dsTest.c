/*
 * DiskSweep - checks of the engine, in a folder of its own.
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

// Run by do-test. With a path it scans that instead, read only, and says what it found.

#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/clonefile.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "dsAct.h"
#include "dsBackups.h"
#include "dsFine.h"
#include "dsLeft.h"
#include "dsPlatform.h"

static int          gFailed;
static char         gBase[512];
static _Atomic bool gStop;
static tDsTree      gTree;
static tDsDupes     gDupes;

// after one that should have gone well
#define WHY()          do {if (why[0] != '\0') {printf("FAIL  line %d said: %s\n", __LINE__, why); gFailed++;}} while (0)

#define CHECK(what)    do {bool ok_ = (what); printf("%s  %s\n", ok_ ? "ok  " : "FAIL", # what); gFailed += !ok_;} while (0)

// The tests' Trash is a folder of their own
bool ds_trash(const char * path, char * why, size_t len) {
    char to[1200];

    (void)why;
    (void)len;
    snprintf(to, sizeof(to), "%s-trash/%ld", gBase, random());
    return rename(path, to) == 0;
}

bool ds_app_for_id(const char * id, char * path, size_t len) {
    snprintf(path, len, "/Volumes/Other/Far.app");
    return strcmp(id, "com.faraway.far") == 0;
}

static const char * at(const char * name) {
    static char paths[8][1200];
    static int  next;
    char *      p = paths[next = (next + 1) % 8];

    snprintf(p, 1200, "%s/%s", gBase, name);
    return p;
}

static void folder(const char * name) {
    mkdir(at(name), 0755);
}

// `change` alters one byte in it, at that place
static void file(const char * name, size_t bytes, unsigned seed, long change) {
    FILE * f = fopen(at(name), "wb");

    for (size_t i = 0; i < bytes; i++) {
        fputc((int)(((i * 31u) + (i >> 8) + seed) & 0xFF) ^ ((long)i == change), f);
    }

    fclose(f);
}

static uint32_t find(const char * name) {
    char path[DS_PATH_MAX];

    for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {
        if (ds_path(&gTree, i, path, sizeof(path)) && (strcmp(path, at(name)) == 0)) {
            return i;
        }
    }

    return DS_NONE;
}

static const tDsGroup * group_of(const char * name) {
    uint32_t node = find(name);

    for (uint32_t g = 0; g < gDupes.groupCount; g++) {
        for (uint32_t k = 0; k < gDupes.groups[g].count; k++) {
            if (gDupes.members[gDupes.groups[g].first + k] == node) {
                return &gDupes.groups[g];
            }
        }
    }

    return NULL;
}

static bool scan(const char * path, uint64_t smallest) {
    return ds_tree_start(&gTree) && ds_tree_scan(&gTree, &path, 1, &gStop) && ds_dupes_find(&gDupes, &gTree, smallest, &gStop);
}

static bool there(const char * name) {
    struct stat st;

    return lstat(at(name), &st) == 0;
}

static double now(void) {
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + ((double)t.tv_nsec * 1e-9);
}

static int survey(const char * path, uint64_t smallest) {
    double   t0 = now(), t1;
    char     shown[DS_PATH_MAX];
    uint64_t spare = 0;

    if (!ds_tree_start(&gTree) || !ds_tree_scan(&gTree, &path, 1, &gStop)) {
        return 1;
    }
    t1 = now();
    printf("scan %.1f s: %u items, %.2f GB in them, %.2f GB on disk, %u folders not readable\n", t1 - t0, atomic_load(&gTree.nodeCount),
           (double)gTree.nodes[0].size / 1e9, (double)gTree.nodes[0].alloc / 1e9, atomic_load(&gTree.unreadable));

    if (!ds_dupes_find(&gDupes, &gTree, smallest, &gStop)) {
        return 1;
    }

    for (uint32_t g = 0; g < gDupes.groupCount; g++) {
        spare += gDupes.groups[g].spare;
    }

    printf("duplicates %.1f s: %u groups, %.2f GB spare, %.2f GB read whole\n", now() - t1, gDupes.groupCount, (double)spare / 1e9, (double)atomic_load(&gDupes.bytesRead) / 1e9);

    for (uint32_t g = 0; (g < gDupes.groupCount) && (g < 12); g++) {
        const tDsGroup * group = &gDupes.groups[g];

        printf("%8.1f MB spare  %u x %s%s\n", (double)group->spare / 1e6, group->count, group->folder ? "folder" : "file", group->namesDiffer ? ", names differ" : "");

        for (uint32_t k = 0; (k < group->count) && (k < 3); k++) {
            ds_path(&gTree, gDupes.members[group->first + k], shown, sizeof(shown));
            printf("      %s\n", shown);
        }
    }

    return 0;
}

static void test_finding(void) {
    uint32_t  count = 0;
    tDsPair * pairs;

    folder("a");
    file("a/one.wav", 200000, 1, -1);
    file("a/two.txt", 900, 2, -1);
    folder("a/sub");
    file("a/sub/deep", 70000, 3, -1);
    symlink("two.txt", at("a/link"));
    folder("b");
    file("b/one.wav", 200000, 1, -1);
    file("b/two.txt", 900, 2, -1);
    folder("b/sub");
    file("b/sub/deep", 70000, 3, -1);
    symlink("two.txt", at("b/link"));
    file("b/.DS_Store", 6148, 9, -1);                                                   // must not matter
    folder("c");
    file("c/renamed.wav", 200000, 1, -1);
    file("c/two.txt", 900, 2, -1);
    folder("c/sub");
    file("c/sub/deep", 70000, 3, -1);
    symlink("two.txt", at("c/link"));
    folder("d");
    file("d/one.wav", 200000, 1, -1);
    file("d/two.txt", 900, 2, 5);                                                         // one byte differs
    folder("d/sub");
    file("d/sub/deep", 70000, 3, -1);
    symlink("two.txt", at("d/link"));

    folder("files");
    file("files/x", 500000, 40, -1);
    file("files/other name", 500000, 40, -1);
    file("files/nearly", 500000, 40, 100001);                                           // where only the whole file shows it
    file("files/lone", 123456, 50, -1);
    file("files/clone-a", 300000, 60, -1);
    clonefile(at("files/clone-a"), at("files/clone-b"), 0);
    file("files/hard-a", 310000, 61, -1);
    link(at("files/hard-a"), at("files/hard-b"));
    file("files/locked-a", 320000, 62, -1);
    file("files/locked-b", 320000, 62, -1);
    chmod(at("files/locked-b"), 0);
    file("files/caf\xc3\xa9 a", 330000, 63, -1);
    file("files/caf\xc3\xa9 b", 330000, 63, -1);
    file("files/empty-a", 0, 0, -1);
    file("files/empty-b", 0, 0, -1);
    folder(".Trash");
    file(".Trash/x", 500000, 40, -1);

    folder("Backups.backupdb");
    file("Backups.backupdb/x", 500000, 40, -1);
    folder("backup disk");
    file("backup disk/x", 500000, 40, -1);
    ds_forbid(at("backup disk"));

    CHECK(scan(gBase, 1));
    CHECK((find("Backups.backupdb/x") == DS_NONE) && (gTree.nodes[find("Backups.backupdb")].alloc == 0));    // not even counted
    CHECK((find("backup disk/x") == DS_NONE) && (gTree.nodes[find("backup disk")].alloc == 0));
    const tDsGroup * g       = group_of("a");

    CHECK((g != NULL) && g->folder && (g->count == 3) && g->namesDiffer);
    CHECK((g != NULL) && (group_of("b") == g) && (group_of("c") == g));
    CHECK(group_of("d") == NULL);
    CHECK(group_of("a/two.txt") == NULL);                                               // said by the folders
    g = group_of("a/one.wav");
    CHECK((g != NULL) && (g->count == 4));                                              // d's is not in a copy of the folder
    g = group_of("files/x");
    CHECK((g != NULL) && (g->count == 2) && (group_of("files/other name") == g));
    CHECK((g != NULL) && g->namesDiffer && (g->spare >= 500000));                       // identical, other names
    CHECK(group_of("files/nearly") == NULL);
    CHECK(group_of(".Trash/x") == NULL);
    CHECK(group_of("files/lone") == NULL);
    g = group_of("files/clone-a");
    CHECK((g != NULL) && (g->spare == 0));                                              // deleting one frees nothing
    CHECK(group_of("files/hard-a") == NULL);
    CHECK(group_of("files/locked-a") == NULL);
    CHECK(group_of("files/caf\xc3\xa9 a") != NULL);
    CHECK(group_of("files/empty-a") == NULL);
    bool             ordered = gDupes.groupCount > 3;

    for (uint32_t i = 1; i < gDupes.groupCount; i++) {
        ordered = ordered && (gDupes.groups[i].taken <= gDupes.groups[i - 1].taken);
    }

    uint32_t         live    = 0;

    for (uint32_t i = 0; i < atomic_load(&gDupes.liveCount); i++) {
        const tDsGroup * l = &gDupes.liveGroups[i];

        live += (l->count == 2) && (ds_hash(&gDupes, &gTree, gDupes.liveMembers[l->first]) != NULL) && (find("files/other name") != DS_NONE)
                && ((gDupes.liveMembers[l->first] == find("files/other name")) || (gDupes.liveMembers[l->first + 1] == find("files/other name")));
    }

    CHECK(live == 1);                                                                    // told of while the rest were read
    CHECK((gTree.bigCount == 0) || (gTree.nodes[gTree.big[0]].alloc >= DS_BIG));
    CHECK(atomic_load(&gTree.soFar[find("a")]) >= gTree.nodes[find("a")].alloc);
    CHECK(ordered);                                                                      // the largest first

    pairs = ds_compare(&gDupes, &gTree, find("a"), find("c"), 1000, &count);
    CHECK((count == 5) && (pairs[0].state == eDsPairRenamed));
    free(pairs);
    pairs = ds_compare(&gDupes, &gTree, find("a"), find("d"), 1000, &count);
    int              differs = 0;

    for (uint32_t i = 0; i < count; i++) {
        differs += pairs[i].state == eDsPairDiffers;
    }

    CHECK((count == 5) && (differs == 1));
    free(pairs);

    uint64_t         before = gTree.nodes[0].alloc, taken = gTree.nodes[find("a")].alloc;

    ds_tree_remove(&gTree, find("a"));
    CHECK((gTree.nodes[0].alloc == (before - taken)) && ds_gone(&gTree, find("a/sub/deep")));

    ds_ignore_mac_files(false);
    CHECK(scan(gBase, 1) && (group_of("b") == NULL) && (group_of("a") != NULL) && (group_of("a")->count == 2));    // b's .DS_Store counts now
    ds_ignore_mac_files(true);

    CHECK(scan(gBase, 100000));                                                         // folders above the limit, files in them below
    CHECK((group_of("a") != NULL) && (group_of("a/sub/deep") == NULL));
}

static void test_acting(void) {
    char         why[300], history[600];
    tDsActing    acting = {.stop = &gStop, .history = history};
    const char * copies[4];

    snprintf(history, sizeof(history), "%s-history.txt", gBase);
    copies[0] = at("files/other name");
    copies[1] = at("files/x");
    CHECK(ds_copy_remains(at("files/x"), copies, 2, &acting, why, sizeof(why)));
    CHECK(!ds_copy_remains(at("files/x"), &copies[1], 1, &acting, why, sizeof(why)));    // itself is no copy
    file("files/other name", 500000, 40, 250000);                                        // changed since the scan
    CHECK(!ds_copy_remains(at("files/x"), copies, 2, &acting, why, sizeof(why)));
    copies[0] = at("files/hard-b");
    CHECK(!ds_copy_remains(at("files/hard-a"), copies, 1, &acting, why, sizeof(why)));    // the same file by another name
    symlink(at("a"), at("a-again"));
    copies[0] = at("a-again");
    CHECK(!ds_copy_remains(at("a"), copies, 1, &acting, why, sizeof(why)));
    copies[0] = at("c");
    CHECK(ds_copy_remains(at("a"), copies, 1, &acting, why, sizeof(why)));
    file("a/new since", 10, 1, -1);
    CHECK(!ds_copy_remains(at("a"), copies, 1, &acting, why, sizeof(why)));

    CHECK(ds_never("/") && ds_never("/Users") && ds_never("/Applications") && ds_never("/System/Library") && ds_never(getenv("HOME")));
    CHECK(ds_never("/System/Volumes/Data/Users") && ds_never("/System/Volumes/Data") && ds_never("relative") && ds_never("/no/such/thing"));
    char documents[600];

    snprintf(documents, sizeof(documents), "%s/Documents", getenv("HOME"));
    CHECK(ds_never(documents) && !ds_never(at("files")));

    CHECK(ds_never(at("backup disk/x")) && ds_never(at("Backups.backupdb/x")));
    CHECK(!ds_act(at("files/lone"), eDsMove, at("backup disk"), NULL, &acting, why, sizeof(why)) && there("files/lone"));
    symlink(at("backup disk"), at("way round"));
    CHECK(!ds_act(at("files/lone"), eDsMove, at("way round"), NULL, &acting, why, sizeof(why)) && there("files/lone"));

    folder("to");
    file("to/x", 5, 1, -1);
    CHECK(ds_act(at("files/x"), eDsMove, at("to"), NULL, &acting, why, sizeof(why)) && there("to/x 2") && !there("files/x"));
    WHY();
    CHECK(!ds_act(at("to"), eDsMove, at("to"), NULL, &acting, why, sizeof(why)) && there("to/x"));
    CHECK(ds_act(at("b"), eDsDelete, NULL, NULL, &acting, why, sizeof(why)) && !there("b"));
    WHY();
    CHECK(ds_act(at("c"), eDsToTrash, NULL, NULL, &acting, why, sizeof(why)) && !there("c"));
    WHY();
    CHECK(ds_act(at("a-again"), eDsDelete, NULL, NULL, &acting, why, sizeof(why)) && there("a/one.wav"));    // the link, not what it leads to
    WHY();
    const char * other = getenv("DS_OTHER_DISK");

    if (other != NULL) {
        char moved[1200];

        snprintf(moved, sizeof(moved), "%s/d/sub/deep", other);
        CHECK(ds_act(at("d"), eDsMove, other, NULL, &acting, why, sizeof(why)) && !there("d") && (access(moved, R_OK) == 0));
        WHY();
    }
}

static void aged(const char * name, long days) {
    struct timeval t[2] = {{time(NULL) - (days * 86400), 0}, {time(NULL) - (days * 86400), 0}};

    utimes(at(name), t);
}

static void data(const char * name, long days) {
    char inside[600];

    folder(name);
    snprintf(inside, sizeof(inside), "%s/data", name);
    file(inside, 200000, 7, -1);
    aged(inside, days);
    aged(name, days);
}

static const tDsLeft * left(const tDsLefts * all, const char * name) {
    for (int i = 0; i < all->count; i++) {
        if (strcmp(strrchr(all->items[i].path, '/') + 1, name) == 0) {
            return &all->items[i];
        }
    }

    return NULL;
}

static bool is_kind(const tDsLefts * all, const char * name, tDsLeftKind kind, bool locked) {
    const tDsLeft * l = left(all, name);

    return (l != NULL) && (l->kind == kind) && (l->locked == locked);
}

static void test_leftovers(void) {
    static const char *const folders[] = {
        "sys",             "sys/Applications",           "sys/Applications/Alpha.app",   "sys/Applications/Alpha.app/Contents", "sys/Library",  "sys/Library/Application Support",  "sys/private",
        "sys/private/tmp", "sys/private/tmp/claude-501", "sys/private/tmp/claude-501/s", "home",                                "home/Library", "home/Library/Application Support", "home/Library/Caches", "home/Library/Containers"
    };
    tDsLefts                 all       = {0};
    char                     why[300], keep[600], home[600], sys[600], history[600];
    tDsActing                acting    = {.stop = &gStop, .history = history};
    FILE *                   f;
    tDsLeft                  item;

    for (size_t i = 0; i < (sizeof(folders) / sizeof(folders[0])); i++) {
        folder(folders[i]);
    }

    f = fopen(at("sys/Applications/Alpha.app/Contents/Info.plist"), "w");
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>com.betamaker.Alpha</string>"
            "<key>NSHumanReadableCopyright</key><string>Copyright 2024 Gamma Sound Works</string></dict></plist>");
    fclose(f);
    data("home/Library/Application Support/Alpha", 400);
    data("home/Library/Application Support/com.betamaker.alpha.helper", 400);
    data("home/Library/Application Support/com.betamaker.other", 400);
    data("home/Library/Application Support/Gamma Sound Works", 400);
    data("home/Library/Application Support/com.faraway.far", 400);
    data("home/Library/Application Support/Zebrafish", 400);
    data("home/Library/Application Support/Quokka", 2);
    data("home/Library/Application Support/Walrus", 400);
    data("home/Library/Application Support/com.apple.thing", 400);
    data("home/Library/Containers/org.gone.tool", 400);
    data("home/Library/Application Support/q-z", 400);
    data("home/Library/Application Support/Unsaid Works", 400);
    folder("home/Library/Application Support/Unsaid Works/Alpha");
    aged("home/Library/Application Support/Unsaid Works/Alpha", 400);
    aged("home/Library/Application Support/Unsaid Works", 400);
    data("home/Library/Application Support/Hidden Maker", 400);
    folder("home/Library/Application Support/Hidden Maker/Hidden Maker.app");
    aged("home/Library/Application Support/Hidden Maker/Hidden Maker.app", 400);
    aged("home/Library/Application Support/Hidden Maker", 400);
    data("home/Library/Caches/Alpha", 400);
    data("sys/private/tmp/old", 10);
    data("sys/private/tmp/new", 1);
    data("sys/private/tmp/claude-501/s/111", 10);
    f           = fopen(at("home/Library/Application Support/Walrus/data"), "r");        // held open while it looks
    snprintf(keep, sizeof(keep), "%s", at("home/Library/Application Support/DiskSweep/Held"));
    folder("home/Library/Application Support/DiskSweep");
    snprintf(home, sizeof(home), "%s", at("home"));
    snprintf(sys, sizeof(sys), "%s", at("sys"));
    snprintf(history, sizeof(history), "%s-history.txt", gBase);

    CHECK(ds_left_find(&all, home, sys, keep, NULL, &gStop));
    CHECK(is_kind(&all, "Zebrafish", eDsLeftNoOwner, false) && is_kind(&all, "org.gone.tool", eDsLeftNoOwner, false));
    CHECK((left(&all, "com.betamaker.alpha.helper") == NULL) && (left(&all, "com.faraway.far") == NULL) && (left(&all, "com.apple.thing") == NULL));
    CHECK(is_kind(&all, "Alpha", eDsLeftCache, false));                                  // the cache alone: its data has an owner
    CHECK(is_kind(&all, "com.betamaker.other", eDsLeftMaker, false) && is_kind(&all, "Gamma Sound Works", eDsLeftMaker, false));
    CHECK(is_kind(&all, "Quokka", eDsLeftMaker, false));                                 // changed too lately to be ownerless
    CHECK((left(&all, "Walrus") != NULL) && left(&all, "Walrus")->locked);
    CHECK(is_kind(&all, "old", eDsLeftTemp, false) && is_kind(&all, "111", eDsLeftTemp, false) && is_kind(&all, "new", eDsLeftTemp, true));
    CHECK(left(&all, "DiskSweep") == NULL);
    CHECK(is_kind(&all, "Unsaid Works", eDsLeftMaker, false) && is_kind(&all, "q-z", eDsLeftMaker, false)); // what it holds is installed; too short
    CHECK(is_kind(&all, "Hidden Maker", eDsLeftMaker, false));                                              // a program among the data is a hint, no owner
    fclose(f);

    item        = *left(&all, "Walrus");
    CHECK(!ds_left_hold(&item, keep, &acting, why, sizeof(why)) && there("home/Library/Application Support/Walrus"));
    item        = *left(&all, "Zebrafish");
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && there("home/Library/Application Support/Zebrafish"));    // not held
    CHECK(ds_left_hold(&item, keep, &acting, why, sizeof(why)) && !there("home/Library/Application Support/Zebrafish"));
    CHECK(ds_left_find(&all, home, sys, keep, NULL, &gStop) && is_kind(&all, "Zebrafish", eDsLeftHeld, false) && (left(&all, "Zebrafish")->alloc >= 200000));
    item        = *left(&all, "Zebrafish");
    data("home/Library/Application Support/Zebrafish", 1);
    CHECK(!ds_left_put_back(&item, &acting, why, sizeof(why)));                          // a new one is there
    rename(at("home/Library/Application Support/Zebrafish"), at("moved away"));
    CHECK(ds_left_put_back(&item, &acting, why, sizeof(why)) && there("home/Library/Application Support/Zebrafish/data"));
    CHECK(ds_left_find(&all, home, sys, keep, NULL, &gStop) && is_kind(&all, "Zebrafish", eDsLeftNoOwner, false));
    item        = *left(&all, "Zebrafish");
    CHECK(ds_left_hold(&item, keep, &acting, why, sizeof(why)) && ds_left_find(&all, home, sys, keep, NULL, &gStop));
    item        = *left(&all, "Zebrafish");
    CHECK(ds_left_delete(&item, keep, &acting, why, sizeof(why)) && !there("home/Library/Application Support/Zebrafish"));
    item        = *left(&all, "old");
    file("sys/private/tmp/old/late", 1000, 8, -1);
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && there("sys/private/tmp/old/data"));    // changed since
    item        = *left(&all, "111");
    CHECK(ds_left_delete(&item, keep, &acting, why, sizeof(why)) && !there("sys/private/tmp/claude-501/s/111"));
    item        = *left(&all, "org.gone.tool");
    f           = fopen(at("home/Library/Containers/org.gone.tool/data"), "r");
    item.ticked = true;
    ds_left_recheck(&item, 1);
    CHECK(item.locked && !ds_left_hold(&item, keep, &acting, why, sizeof(why)));         // opened since
    fclose(f);
    ds_left_free(&all);
}

static void list_leftovers(void) {
    static const char *const kinds[] = {"NO OWNER", "MAYBE USED", "CACHE", "TEMPORARY", "HELD"};
    tDsLefts                 all     = {0};
    double                   t0      = now();

    ds_left_find(&all, getenv("HOME"), "", "", NULL, &gStop);
    printf("%.1f s, %d items\n", now() - t0, all.count);

    for (int k = 0; k < eDsLeftKinds; k++) {
        uint64_t sum = 0, locked = 0;
        int      n = 0;

        for (int i = 0; i < all.count; i++) {
            if (all.items[i].kind == (tDsLeftKind)k) {
                sum    += all.items[i].alloc;
                locked += all.items[i].locked ? all.items[i].alloc : 0;
                n++;
            }
        }

        printf("== %s: %d, %.2f GB, of which locked %.2f GB\n", kinds[k], n, (double)sum / 1e9, (double)locked / 1e9);

        for (int i = 0, shown = 0; (i < all.count) && (shown < 14); i++) {
            if (all.items[i].kind == (tDsLeftKind)k) {
                printf("%8.1f MB %s %s\n              %s\n", (double)all.items[i].alloc / 1e6, all.items[i].locked ? "LOCKED" : "      ", all.items[i].path, all.items[i].why);
                shown++;
            }
        }
    }

    ds_left_free(&all);
}

// What must never happen, tried on purpose
static void test_dangers(void) {
    char         why[400], keep[600], long1[600];
    tDsActing    acting = {.stop = &gStop};
    const char * disk   = getenv("DS_OTHER_DISK");
    tDsLeft      item   = {.kind = eDsLeftTemp};
    const char * copies[1];
    char         copy[600];

    folder("danger");
    folder("danger/outside");
    file("danger/outside/precious", 300000, 50, -1);
    folder("danger/goes");
    symlink(at("danger/outside"), at("danger/goes/link"));
    symlink(at("danger/outside/precious"), at("danger/goes/file link"));
    CHECK(ds_act(at("danger/goes"), eDsDelete, NULL, NULL, &acting, why, sizeof(why)) && there("danger/outside/precious"));       // links are not followed
    WHY();

    // a copy that is only a link to the file, or in a linked folder, is no copy
    symlink(at("danger/outside"), at("danger/same"));
    snprintf(copy, sizeof(copy), "%s", at("danger/same/precious"));
    copies[0] = copy;
    CHECK(!ds_copy_remains(at("danger/outside/precious"), copies, 1, &acting, why, sizeof(why)));
    symlink(at("danger/outside/precious"), at("danger/link"));
    snprintf(copy, sizeof(copy), "%s", at("danger/link"));
    CHECK(!ds_copy_remains(at("danger/outside/precious"), copies, 1, &acting, why, sizeof(why)));

    // a mounted disk within
    CHECK((disk != NULL) && (ds_never(disk) != NULL));
    snprintf(long1, sizeof(long1), "%.*s", (int)(strrchr(disk, '/') - disk), disk);
    CHECK(ds_never(long1) != NULL);

    // a move that fails for want of room leaves the original and clears only its own
    file("danger/too large", 30000000, 51, -1);
    CHECK(!ds_act(at("danger/too large"), eDsMove, disk, NULL, &acting, why, sizeof(why)) && there("danger/too large"));
    snprintf(long1, sizeof(long1), "%s/too large", disk);
    CHECK(access(long1, F_OK) != 0);
    file("danger/named", 1000, 52, -1);
    snprintf(long1, sizeof(long1), "%s/named", disk);
    FILE *      f   = fopen(long1, "w");
    fputs("mine", f);
    fclose(f);
    CHECK(ds_act(at("danger/named"), eDsMove, disk, NULL, &acting, why, sizeof(why)) && !there("danger/named"));
    WHY();
    struct stat st;
    CHECK((stat(long1, &st) == 0) && (st.st_size == 4));                                 // what had the name is untouched

    // the holding area
    snprintf(keep, sizeof(keep), "%s", at("danger/Held"));
    folder("danger/line\nbreak");
    snprintf(item.path, sizeof(item.path), "%s", at("danger/line\nbreak"));
    ds_look(item.path, &item.seen, why, sizeof(why));
    CHECK(!ds_left_hold(&item, keep, &acting, why, sizeof(why)) && there("danger/line\nbreak"));
    folder("danger/caf\xc3\xa9 \xe2\x98\x83");
    file("danger/caf\xc3\xa9 \xe2\x98\x83/x", 200000, 53, -1);
    snprintf(item.path, sizeof(item.path), "%s", at("danger/caf\xc3\xa9 \xe2\x98\x83"));
    ds_look(item.path, &item.seen, why, sizeof(why));
    CHECK(ds_left_hold(&item, keep, &acting, why, sizeof(why)) && !there("danger/caf\xc3\xa9 \xe2\x98\x83"));

    tDsLefts    all = {0};

    folder("danger/Held/cut short");                                                     // power went between the note and the move
    f    = fopen(at("danger/Held/cut short/from.txt"), "w");
    fprintf(f, "1 100 %s\n", at("danger/outside"));
    fclose(f);
    folder("danger/none");
    CHECK(ds_left_find(&all, at("danger/none"), "/no such place", keep, NULL, &gStop) && (all.count == 1));                // the whole one, not the cut short
    CHECK((all.count == 1) && ds_left_put_back(&all.items[0], &acting, why, sizeof(why)) && there("danger/caf\xc3\xa9 \xe2\x98\x83/x"));
    CHECK(there("danger/outside/precious"));

    // a record that says to delete something elsewhere
    item = (tDsLeft){
        .kind = eDsLeftHeld
    };
    snprintf(item.path, sizeof(item.path), "%s", at("danger/outside"));
    snprintf(item.held, sizeof(item.held), "%s", at("danger/outside"));
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && there("danger/outside/precious"));
    snprintf(item.held, sizeof(item.held), "%s/../outside", keep);
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && there("danger/outside/precious"));

    // stopped: nothing more is read, so nothing is taken for the same
    atomic_store(&gStop, true);
    file("danger/twin", 300000, 50, -1);
    snprintf(copy, sizeof(copy), "%s", at("danger/twin"));
    CHECK(!ds_copy_remains(at("danger/outside/precious"), copies, 1, &acting, why, sizeof(why)));
    atomic_store(&gStop, false);
    CHECK(ds_copy_remains(at("danger/outside/precious"), copies, 1, &acting, why, sizeof(why)));
    ds_left_free(&all);
}

// Each found by a review of 28 December 2026, and refused since
static void test_review(void) {
    char         why[400], keep[600], other[900];
    tDsActing    acting = {.stop = &gStop};
    const char * disk   = getenv("DS_OTHER_DISK");
    tDsSeen      seen;
    tDsLefts     all    = {0};
    tDsLeft      item   = {.kind = eDsLeftCache};
    struct stat  st;

    folder("review");
    folder("review/big");
    file("review/big/a", 300000, 60, -1);
    file("review/film", 300000, 61, -1);
    CHECK(scan(at("review"), 1));
    CHECK(ds_look(at("review/big"), &seen, why, sizeof(why)));
    tDsSeen      before = ds_seen_in_tree(&gTree, find("review/big"));
    CHECK(ds_as_seen(&seen, &before));                                                                  // the scan and the disk agree
    file("review/big/.DS_Store", 100, 1, -1);
    CHECK(ds_look(at("review/big"), &seen, why, sizeof(why)) && ds_as_seen(&seen, &before));            // Finder looked in: no change
    file("review/big/new work", 10, 1, -1);
    CHECK(!ds_act(at("review/big"), eDsDelete, NULL, &before, &acting, why, sizeof(why)) && there("review/big/new work"));
    before = ds_seen_in_tree(&gTree, find("review/film"));
    unlink(at("review/film"));
    file("review/film", 300000, 62, -1);
    CHECK(!ds_act(at("review/film"), eDsDelete, NULL, &before, &acting, why, sizeof(why)) && there("review/film"));    // exported again

    folder("review/old");
    folder("review/old/deep");
    folder("review/old/deep/Backups.backupdb");
    file("review/old/deep/Backups.backupdb/b", 1000, 63, -1);

    for (int a = eDsToTrash; a <= eDsMove; a++) {
        CHECK(!ds_act(at("review/old"), (tDsAction)a, at("review/big"), NULL, &acting, why, sizeof(why)) && there("review/old/deep/Backups.backupdb/b"));
    }

    folder("review/locked");
    file("review/locked/a", 1000, 64, -1);
    file("review/locked/b", 1000, 65, -1);
    chflags(at("review/locked/b"), UF_IMMUTABLE);
    CHECK(!ds_act(at("review/locked"), eDsDelete, NULL, NULL, &acting, why, sizeof(why)) && there("review/locked/a"));    // all or nothing
    chflags(at("review/locked/b"), 0);

    // a "._" file of one's own is contents; one that macOS made is not
    folder("review/one");
    folder("review/two");
    file("review/one/n", 1000, 66, -1);
    file("review/two/n", 1000, 66, -1);
    file("review/one/._notes", 1000, 67, -1);
    snprintf(other, sizeof(other), "%s", at("review/two"));
    CHECK(!ds_copy_remains(at("review/one"), (const char *const[]){other}, 1, &acting, why, sizeof(why)));
    unlink(at("review/one/._notes"));
    FILE *          f = fopen(at("review/one/._n"), "w");
    fwrite("\x00\x05\x16\x07rest", 1, 8, f);
    fclose(f);
    CHECK(ds_copy_remains(at("review/one"), (const char *const[]){other}, 1, &acting, why, sizeof(why)));

    // a name with no room for it
    char            far[1000];
    snprintf(far, sizeof(far), "%s", at("review/far"));
    mkdir(far, 0755);

    while (strlen(far) < 820) {
        strcat(far, "/0123456789012345678901234567890123456789012345678901234567890123456789");
        mkdir(far, 0755);
    }
    char            name[300];
    snprintf(name, sizeof(name), "review/%0200d.wav", 7);
    file(name, 1000, 68, -1);
    CHECK(!ds_act(at(name), eDsMove, far, NULL, &acting, why, sizeof(why)) && there(name));

    // across to another disk, and nothing of ours left behind there
    CHECK(ds_act(at("review/one"), eDsMove, disk, NULL, &acting, why, sizeof(why)) && !there("review/one"));
    WHY();
    snprintf(other, sizeof(other), "%s/one/n", disk);
    CHECK((stat(other, &st) == 0) && (st.st_size == 1000));
    DIR *           dir   = opendir(disk);
    struct dirent * entry;
    bool            clean = dir != NULL;

    while (clean && ((entry = readdir(dir)) != NULL)) {
        clean = strncmp(entry->d_name, ".DiskSweep", 10) != 0;
    }
    closedir(dir);
    CHECK(clean);

    // open under a name that is not plain letters
    snprintf(keep, sizeof(keep), "%s", at("review/Held"));
    folder("review/Caf\xc3\xa9");
    file("review/Caf\xc3\xa9/x", 200000, 69, -1);
    snprintf(item.path, sizeof(item.path), "%s", at("review/Caf\xc3\xa9"));
    ds_look(item.path, &item.seen, why, sizeof(why));
    f           = fopen(at("review/Caf\xc3\xa9/x"), "r");
    item.ticked = true;
    CHECK(!ds_left_hold(&item, keep, &acting, why, sizeof(why)) && there("review/Caf\xc3\xa9/x"));       // asked for each
    ds_left_recheck(&item, 1);
    CHECK(item.locked);                                                                                  // and for the whole batch
    fclose(f);
    item.locked = false;
    CHECK(ds_left_hold(&item, keep, &acting, why, sizeof(why)) && !there("review/Caf\xc3\xa9"));

    // its folder has gone, and a note that cannot be read
    folder("review/gone");
    folder("review/gone/deeper");
    folder("review/gone/deeper/kept");
    file("review/gone/deeper/kept/x", 200000, 70, -1);
    snprintf(item.path, sizeof(item.path), "%s", at("review/gone/deeper/kept"));
    ds_look(item.path, &item.seen, why, sizeof(why));
    CHECK(ds_left_hold(&item, keep, &acting, why, sizeof(why)));
    rmdir(at("review/gone/deeper"));
    rmdir(at("review/gone"));
    folder("review/Held/power cut");
    folder("review/Held/power cut/lost one");
    fclose(fopen(at("review/Held/power cut/from.txt"), "w"));
    CHECK(ds_left_find(&all, at("review/two"), "/no such place", keep, NULL, &gStop) && (all.count == 3));
    CHECK((left(&all, "lost one") != NULL) && left(&all, "lost one")->locked);                            // shown, never lost sight of
    item        = *left(&all, "lost one");
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && there("review/Held/power cut/lost one"));
    item        = *left(&all, "kept");
    CHECK(ds_left_put_back(&item, &acting, why, sizeof(why)) && there("review/gone/deeper/kept/x"));

    // a delete that stops part of the way keeps its note
    item        = *left(&all, "Caf\xc3\xa9");
    snprintf(other, sizeof(other), "%s/Caf\xc3\xa9/x", item.held);
    chflags(other, UF_IMMUTABLE);
    CHECK(!ds_left_delete(&item, keep, &acting, why, sizeof(why)) && (access(other, F_OK) == 0));
    CHECK(ds_left_find(&all, at("review/two"), "/no such place", keep, NULL, &gStop) && (left(&all, "Caf\xc3\xa9") != NULL));
    chflags(other, 0);
    CHECK(ds_left_delete(&item, keep, &acting, why, sizeof(why)) && (access(item.held, F_OK) != 0));
    ds_left_free(&all);
}

// Time Machine: refused by path, by disk, by what is inside, and whenever macOS does not say
static void test_backups(void) {
    char              why[400], other[900], text[1500], in[900];
    tDsActing         acting   = {.stop = &gStop};
    const char *      disk     = getenv("DS_OTHER_DISK");
    const char *      none     = "/usr/bin/true";
    struct stat       st;

    folder("tm");
    file("tm/mine", 1000, 80, -1);
    folder("tm/share");
    folder("tm/share/Mac.sparsebundle");
    file("tm/share/Mac.sparsebundle/com.apple.TimeMachine.MachineID.plist", 1000, 81, -1);
    file("tm/share/Mac.sparsebundle/band", 1000, 82, -1);
    folder("tm/new");
    folder("tm/new/Mac.backupbundle");
    file("tm/new/Mac.backupbundle/band", 1000, 83, -1);

    const char *const never[]  = {"tm", "tm/share", "tm/share/Mac.sparsebundle", "tm/share/Mac.sparsebundle/band", "tm/new", "tm/new/Mac.backupbundle", "tm/new/Mac.backupbundle/band"};

    for (size_t i = 0; i < (sizeof(never) / sizeof(never[0])); i++) {
        for (int a = eDsToTrash; a <= eDsMove; a++) {
            snprintf(other, sizeof(other), "%s", at("review"));
            CHECK(!ds_act(at(never[i]), (tDsAction)a, other, NULL, &acting, why, sizeof(why)) && there("tm/share/Mac.sparsebundle/band") && there("tm/new/Mac.backupbundle/band"));
        }
    }

    snprintf(other, sizeof(other), "%s", at("tm/share/Mac.sparsebundle"));
    CHECK(!ds_act(at("tm/mine"), eDsMove, other, NULL, &acting, why, sizeof(why)) && there("tm/mine"));

    // no answer, half an answer, or a failure after it: no other disk is touched
    snprintf(in, sizeof(in), "%s/kept", disk);
    fclose(fopen(in, "w"));
    CHECK(ds_never(in) == NULL);

    const char *const broken[] = {"/usr/bin/false", "/usr/bin/true", "echo '|   APFS Volume Disk (Role):   disk3s5 (Data)'; exit 1", "/no/such/program 2>/dev/null"};

    for (size_t i = 0; i < (sizeof(broken) / sizeof(broken[0])); i++) {
        CHECK(!ds_find_backups_by(none, broken[i]));
        CHECK((ds_never(in) != NULL) && ds_is_backups("/Volumes/anything/x") && (ds_never(at("tm/mine")) == NULL));
        CHECK(!ds_act(at("tm/mine"), eDsMove, disk, NULL, &acting, why, sizeof(why)) && there("tm/mine"));
        CHECK(!ds_tree_start(&gTree) || !ds_tree_scan(&gTree, &disk, 1, &gStop) || (gTree.rootCount == 0));
    }

    // this Mac's own answer: known, and then the other disk may be used again
    CHECK(ds_find_backups() && (ds_never(in) == NULL));

    // the other disk said to be a backup disk, then reached by its path, and by a link that does not say so
    struct statfs     fs;
    CHECK(statfs(disk, &fs) == 0);
    snprintf(text, sizeof(text), "echo 'APFS Volume Disk (Role):   disk3s5 (Data)'; echo '|   APFS Volume Disk (Role):   %s (Backup)'", fs.f_mntfromname + 5);
    CHECK(ds_find_backups_by(none, text) && (ds_never(in) != NULL));
    symlink(disk, at("tm/way in"));
    CHECK(!ds_is_backups(at("tm/way in/kept")) && (ds_never(at("tm/way in/kept")) != NULL));               // only the disk gives it away
    snprintf(other, sizeof(other), "%s", at("tm/way in"));

    for (int a = eDsToTrash; a <= eDsMove; a++) {
        CHECK(!ds_act(at("tm/way in/kept"), (tDsAction)a, at("review"), NULL, &acting, why, sizeof(why)) && (stat(in, &st) == 0));
    }

    CHECK(!ds_act(at("tm/mine"), eDsMove, other, NULL, &acting, why, sizeof(why)) && there("tm/mine"));
    const char *      root = other;
    CHECK(!ds_tree_start(&gTree) || !ds_tree_scan(&gTree, &root, 1, &gStop) || (gTree.rootCount == 0));      // nor searched
}

// An external disk is searched, tidied and moved to and from like any other
static void test_external(void) {
    char           why[400], root[900], a[1000], b[1000], c[1000], d[1000];
    const char *   disk   = getenv("DS_OTHER_DISK");
    const char *   place  = root;
    const char *   copies[1];
    tDsActing      acting = {.stop = &gStop};
    struct stat    st;
    static uint8_t data[400000];

    CHECK(!ds_find_backups_by("/usr/bin/true", "/usr/bin/false") && ds_is_backups(disk));                  // called a backup disk by the test before: still
    CHECK(ds_find_backups() && !ds_is_backups(disk) && (ds_never(at("tm/mine")) == NULL));                 // and not once it is known not to be
    struct statfs  fs;
    CHECK(statfs(disk, &fs) == 0);
    printf("ok    the disk is %s\n", fs.f_fstypename);
    snprintf(root, sizeof(root), "%s/external", disk);
    mkdir(root, 0755);
    snprintf(a, sizeof(a), "%s/one.wav", root);
    snprintf(b, sizeof(b), "%s/other name.wav", root);
    snprintf(c, sizeof(c), "%s/folder", root);
    snprintf(d, sizeof(d), "%s/folder/in it", root);
    mkdir(c, 0755);

    for (size_t i = 0; i < sizeof(data); i++) {
        data[i] = (uint8_t)((i * 2654435761u) >> 13);
    }

    for (int i = 0; i < 3; i++) {
        FILE * f = fopen((const char *const[]){a, b, d}
                         [i], "w");
        fwrite(data, 1, sizeof(data), f);
        fclose(f);
    }

    CHECK(ds_tree_start(&gTree) && ds_tree_scan(&gTree, &place, 1, &gStop) && ds_dupes_find(&gDupes, &gTree, 1000, &gStop));
    CHECK((gTree.rootCount == 1) && (gDupes.groupCount == 1) && (gDupes.groups[0].count == 3));

    for (uint32_t i = 0; i < atomic_load(&gTree.nodeCount); i++) {       // a rescan and a fresh look agree on this disk's dates and numbers
        char    path[DS_PATH_MAX];
        tDsSeen seen, was = ds_seen_in_tree(&gTree, i);

        if ((gTree.nodes[i].kind <= eDsFolder) && ds_path(&gTree, i, path, sizeof(path)) && ds_look(path, &seen, why, sizeof(why))) {
            CHECK(ds_as_seen(&seen, &was));

            if (!ds_as_seen(&seen, &was)) {
                printf("FAIL  %s: inode %llu %llu, count %llu %llu, size %llu %llu, newest %lld %lld\n", path, seen.inode, was.inode, seen.count, was.count, seen.size, was.size, seen.newest, was.newest);
            }
        }
    }

    copies[0] = b;
    CHECK(ds_copy_remains(a, copies, 1, &acting, why, sizeof(why)));
    CHECK(ds_act(a, eDsDelete, NULL, NULL, &acting, why, sizeof(why)) && (stat(a, &st) != 0) && (stat(b, &st) == 0));
    WHY();
    folder("from outside");
    CHECK(ds_act(c, eDsMove, at("from outside"), NULL, &acting, why, sizeof(why)) && there("from outside/folder/in it") && (stat(c, &st) != 0));
    WHY();
    CHECK(ds_act(at("from outside/folder"), eDsMove, root, NULL, &acting, why, sizeof(why)) && !there("from outside/folder") && (stat(d, &st) == 0));
    WHY();
    CHECK(ds_act(b, eDsMove, c, NULL, &acting, why, sizeof(why)) && (stat(b, &st) != 0));               // within the disk itself
    WHY();
    snprintf(a, sizeof(a), "%s/folder/other name.wav", root);
    CHECK((stat(a, &st) == 0) && (st.st_size == (off_t)sizeof(data)));
}

static void test_fine(void) {
    CHECK(!ds_fine_here("/Users/a/Stage/kick.wav") && !ds_fine_within("/Users/a"));                      // none on the list
    CHECK(ds_fine_add("/Users/a/Stage/") && !ds_fine_add("/Users/a/Stage") && !ds_fine_add("/System/Volumes/Data/Users/a/Stage"));
    CHECK(!ds_fine_add("") && !ds_fine_add("/") && !ds_fine_add("Stage"));
    CHECK(ds_fine_here("/Users/a/Stage") && ds_fine_here("/Users/a/Stage/x/kick.wav") && ds_fine_here("/System/Volumes/Data/Users/a/Stage/x"));
    CHECK(!ds_fine_here("/Users/a/Stage 2/kick.wav") && !ds_fine_here("/Users/a") && !ds_fine_here("/Volumes/library/Stage/kick.wav"));
    CHECK(ds_fine_within("/Users/a") && ds_fine_within("/System/Volumes/Data/Users") && !ds_fine_within("/Users/a/Stage") && !ds_fine_within("/Users/a/Sta"));
    CHECK(ds_fine_add("/Volumes/x/B") && (ds_fine_count() == 2));
    ds_fine_remove(0);
    CHECK((ds_fine_count() == 1) && !ds_fine_here("/Users/a/Stage") && ds_fine_here("/Volumes/x/B/c"));
    ds_fine_remove(5);
    ds_fine_remove(0);
    CHECK(ds_fine_count() == 0);
}

int main(int argc, char ** argv) {
    ds_find_backups();

    if (argc < 3) {
        return 2;
    }

    if (strcmp(argv[1], "survey") == 0) {
        return survey(argv[2], (argc > 3) ? strtoull(argv[3], NULL, 10) : 1000000);
    }

    if (strcmp(argv[1], "leftovers") == 0) {
        list_leftovers();
        return 0;
    }
    snprintf(gBase, sizeof(gBase), "%s/tree", argv[2]);
    mkdir(gBase, 0755);
    test_finding();
    test_acting();
    test_leftovers();
    test_dangers();
    test_review();
    test_backups();
    test_external();
    test_fine();
    printf("%s\n", (gFailed == 0) ? "All passed" : "FAILED");
    return gFailed != 0;
}
