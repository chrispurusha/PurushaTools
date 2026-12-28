/*
 * DiskSweep - files and folders with the same contents.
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

// Notes: Docs/code-notes/dsDup.md

#include <CommonCrypto/CommonDigest.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include "dsDup.h"

#define PIECE          (16 * 1024)
#define SMALL          (3 * PIECE)          // read whole at once
#define READ_BYTES     (1024 * 1024)
#define DEPTH_MAX      (200)
#define CLONE_WORTH    (64 * 1024)          // smaller files are not asked whether they share
#define PAIRS_WORTH    (4000000ull)

typedef struct {
    uint64_t sig;
    uint32_t node;
} tSig;

typedef struct {
    tDsTree *        tree;
    tDsDupes *       d;
    const uint32_t * list;
    uint32_t         count;
    _Atomic uint32_t next;
    bool             whole;
    _Atomic bool *   stop;
    struct sRun *    runs;          // with `whole`: files that may be alike, side by side in `list`
    const uint32_t * runOf;
    uint64_t         smallest;
} tReading;

typedef struct sRun {
    uint32_t         first, count;
    _Atomic uint32_t left;          // not read yet
} tRun;

static bool gIgnoreMacFiles = true;

void ds_ignore_mac_files(bool on) {
    gIgnoreMacFiles = on;
}

// notes §7
bool ds_ignores(const char * name) {
    return gIgnoreMacFiles && ((strcmp(name, ".DS_Store") == 0) || (strcmp(name, ".localized") == 0) || (strcmp(name, "Icon\r") == 0) || (strncmp(name, "._", 2) == 0));
}

// ---- Reading ------------------------------------------------------------------------------------------------------

static bool read_piece(int fd, void * buffer, size_t bytes, off_t at, CC_SHA256_CTX * sha) {
    if (pread(fd, buffer, bytes, at) != (ssize_t)bytes) {
        return false;
    }
    CC_SHA256_Update(sha, buffer, (CC_LONG)bytes);
    return true;
}

static bool add_resource_fork(int fd, CC_SHA256_CTX * sha) {
    ssize_t bytes = fgetxattr(fd, XATTR_RESOURCEFORK_NAME, NULL, 0, 0, 0);
    void *  fork  = (bytes > 0) ? malloc((size_t)bytes) : NULL;
    bool    good  = bytes <= 0;

    if ((fork != NULL) && (fgetxattr(fd, XATTR_RESOURCEFORK_NAME, fork, (size_t)bytes, 0, 0) == bytes)) {
        CC_SHA256_Update(sha, fork, (CC_LONG)bytes);
        good = true;
    }
    free(fork);
    return good;
}

// All of a file, or for a long one only its beginning, middle and end
static bool hash_file(const char * path, uint64_t size, bool whole, void * buffer, uint8_t * out, _Atomic uint64_t * bytesRead, _Atomic bool * stop) {
    CC_SHA256_CTX sha;
    struct stat   before, after;
    bool          good = true;
    int           fd   = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

    if (fd < 0) {
        return false;
    }

    if ((fstat(fd, &before) != 0) || !S_ISREG(before.st_mode) || ((uint64_t)before.st_size != size) || ((before.st_flags & SF_DATALESS) != 0)) {
        close(fd);
        return false;
    }
    CC_SHA256_Init(&sha);

    if (whole || (size <= SMALL)) {
        if (size > READ_BYTES) {
            fcntl(fd, F_NOCACHE, 1);
        }

        for (uint64_t at = 0; good && (at < size);) {
            size_t bytes = (size_t)(((size - at) < READ_BYTES) ? (size - at) : READ_BYTES);

            good = !atomic_load(stop) && read_piece(fd, buffer, bytes, (off_t)at, &sha);
            at  += bytes;
            atomic_fetch_add(bytesRead, bytes);
        }

        good = good && add_resource_fork(fd, &sha);
    } else {
        good = read_piece(fd, buffer, PIECE, 0, &sha) && read_piece(fd, buffer, PIECE, (off_t)((size / 2) & ~4095ull), &sha)
               && read_piece(fd, buffer, PIECE, (off_t)(size - PIECE), &sha);
        atomic_fetch_add(bytesRead, SMALL);
    }
    good = good && (fstat(fd, &after) == 0) && (after.st_size == before.st_size) && (after.st_mtimespec.tv_sec == before.st_mtimespec.tv_sec)
           && (after.st_mtimespec.tv_nsec == before.st_mtimespec.tv_nsec);
    close(fd);
    CC_SHA256_Final(out, &sha);
    return good;
}

static bool hash_link(const char * path, uint8_t * out) {
    char    target[DS_PATH_MAX];
    ssize_t n = readlink(path, target, sizeof(target));

    if (n < 0) {
        return false;
    }
    CC_SHA256(target, (CC_LONG)n, out);
    return true;
}

static void run_read(tReading * r, const tRun * run);

static void * reading_worker(void * arg) {
    tReading * r      = arg;
    void *     buffer = malloc(READ_BYTES);
    char       path[DS_PATH_MAX];

    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);

    while ((buffer != NULL) && !atomic_load(r->stop)) {
        uint32_t  i    = atomic_fetch_add(&r->next, 1);

        if (i >= r->count) {
            break;
        }
        tDsNode * n    = &r->tree->nodes[r->list[i]];
        uint8_t * hash = &r->d->hashes[(size_t)n->hash * DS_HASH_BYTES];
        bool      good = ds_path(r->tree, r->list[i], path, sizeof(path));

        if (good) {
            good = (n->kind == eDsLink) ? hash_link(path, hash) : hash_file(path, n->size, r->whole, buffer, hash, &r->d->bytesRead, r->stop);
        }

        if (!good) {
            n->flags |= DS_UNREADABLE;
        }

        if ((r->runs != NULL) && !atomic_load(r->stop) && (atomic_fetch_sub(&r->runs[r->runOf[i]].left, 1) == 1)) {
            run_read(r, &r->runs[r->runOf[i]]);
        }
    }
    free(buffer);
    return NULL;
}

static bool read_all(tReading * r) {
    pthread_t threads[DS_WORKERS];
    int       started = 0;

    atomic_store(&r->next, 0);

    for (int i = 0; i < DS_WORKERS; i++) {
        started += (pthread_create(&threads[started], NULL, reading_worker, r) == 0);
    }

    for (int i = 0; i < started; i++) {
        pthread_join(threads[i], NULL);
    }

    return (started > 0) && !atomic_load(r->stop);
}

// ---- Which can match at all: sizes only, notes §2 -------------------------------------------------------------------

static uint64_t mix(uint64_t x) {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static int by_sig(const void * a, const void * b) {
    const tSig * x = a, * y = b;

    if (x->sig != y->sig) {
        return (x->sig < y->sig) ? -1 : 1;
    }
    return (x->node < y->node) ? -1 : (x->node > y->node);
}

static bool never_matches(const tDsNode * n) {
    return ((n->flags & (DS_UNREADABLE | DS_IN_CLOUD | DS_NO_DUPES | DS_MOUNT)) != 0) || (n->kind == eDsOther);
}

static bool ignored(const tDsTree * tree, uint32_t node) {
    return (tree->nodes[node].kind == eDsFile) && ds_ignores(ds_name(tree, node));
}

// Marks what has to be read: files as large as another, and all that is in a folder shaped like another
static bool mark_needed(tDsTree * tree, uint64_t smallest) {
    uint32_t   count = atomic_load(&tree->nodeCount), sigCount = 0;
    uint64_t * shape = calloc(count + 1, sizeof(*shape));
    tSig *     sigs  = malloc((count + 1) * sizeof(*sigs));

    if ((shape == NULL) || (sigs == NULL)) {
        free(shape);
        free(sigs);
        return false;
    }

    for (uint32_t i = count; i-- > 0;) {
        const tDsNode * n   = &tree->nodes[i];
        uint64_t        own = never_matches(n) ? mix(i + 0x9E3779B97F4A7C15ull) : (n->kind == eDsFolder) ? mix(shape[i] + n->count + 0xF01D) : mix((n->size << 2) + n->kind);

        if (  !never_matches(n) && (n->size >= smallest) && (n->size > 0) && (n->parent != DS_NONE) && (n->kind != eDsLink) && !ignored(tree, i)
           && ((n->kind == eDsFolder) || ((n->flags & DS_LINKED_TWIN) == 0))) {
            sigs[sigCount++] = (tSig){
                own, i
            };
        }

        if ((n->parent != DS_NONE) && !ignored(tree, i)) {
            shape[n->parent] += mix(own);
        } else if (n->parent != DS_NONE) {
            shape[n->parent] -= 1;                                                                // it is not counted either
        }
    }

    qsort(sigs, sigCount, sizeof(*sigs), by_sig);

    for (uint32_t i = 0; i < count; i++) {
        tree->nodes[i].flags &= (uint16_t) ~DS_NEEDED;
        tree->nodes[i].hash   = 0;
    }

    for (uint32_t i = 0; i < sigCount; i++) {
        if (((i > 0) && (sigs[i].sig == sigs[i - 1].sig)) || (((i + 1) < sigCount) && (sigs[i].sig == sigs[i + 1].sig))) {
            tree->nodes[sigs[i].node].flags |= DS_NEEDED;
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        uint32_t parent = tree->nodes[i].parent;

        if ((parent != DS_NONE) && (tree->nodes[parent].kind == eDsFolder) && ((tree->nodes[parent].flags & DS_NEEDED) != 0)) {
            tree->nodes[i].flags |= DS_NEEDED;
        }
    }

    free(shape);
    free(sigs);
    return true;
}

// ---- The contents --------------------------------------------------------------------------------------------------

static const tDsTree *  gSortTree;          // qsort has no argument of its own; one search runs at a time
static const tDsDupes * gSortDupes;

const uint8_t * ds_hash(const tDsDupes * d, const tDsTree * tree, uint32_t node) {
    const tDsNode * n = &tree->nodes[node];

    return ((n->hash == 0) || (d->hashes == NULL) || ((n->flags & DS_UNREADABLE) != 0)) ? NULL : &d->hashes[(size_t)n->hash * DS_HASH_BYTES];
}

static int by_size_and_hash(const void * a, const void * b) {
    uint32_t        x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    const tDsNode * m = &gSortTree->nodes[x], * n = &gSortTree->nodes[y];

    if (m->kind != n->kind) {
        return (m->kind < n->kind) ? -1 : 1;
    }

    if ((m->kind == eDsFile) && (m->size != n->size)) {         // a folder's may differ by a .DS_Store
        return (m->size > n->size) ? -1 : 1;
    }
    int             c = memcmp(&gSortDupes->hashes[(size_t)m->hash * DS_HASH_BYTES], &gSortDupes->hashes[(size_t)n->hash * DS_HASH_BYTES], DS_HASH_BYTES);

    return (c != 0) ? c : (x < y) ? -1 : (x > y);
}

static bool alike(const tDsTree * tree, const tDsDupes * d, uint32_t a, uint32_t b) {
    const tDsNode * m = &tree->nodes[a], * n = &tree->nodes[b];

    return (m->kind == n->kind) && ((m->size == n->size) || (m->kind == eDsFolder))
           && (memcmp(&d->hashes[(size_t)m->hash * DS_HASH_BYTES], &d->hashes[(size_t)n->hash * DS_HASH_BYTES], DS_HASH_BYTES) == 0);
}

static pthread_mutex_t gLiveLock = PTHREAD_MUTEX_INITIALIZER;

// notes §8: every file of a run is read, so those alike are known now, whatever is still to come
static void run_read(tReading * r, const tRun * run) {
    tDsDupes * d    = r->d;
    uint32_t * list = malloc(run->count * sizeof(*list));
    uint32_t   n    = 0;

    for (uint32_t i = 0; (list != NULL) && (i < run->count); i++) {
        uint32_t        node = r->list[run->first + i];
        const tDsNode * own  = &r->tree->nodes[node];

        if (((own->flags & (DS_UNREADABLE | DS_LINKED_TWIN)) == 0) && (own->size >= r->smallest) && !ignored(r->tree, node)) {
            list[n++] = node;
        }
    }

    if (n > 1) {
        qsort(list, n, sizeof(*list), by_size_and_hash);
    }

    for (uint32_t i = 0; i < n;) {
        uint32_t to    = i + 1;
        tDsGroup group = {.size = r->tree->nodes[list[i]].size};

        while ((to < n) && alike(r->tree, d, list[i], list[to])) {
            group.namesDiffer = group.namesDiffer || (strcmp(ds_name(r->tree, list[i]), ds_name(r->tree, list[to])) != 0);
            to++;
        }

        if ((to - i) > 1) {
            group.count       = to - i;
            group.spare       = ds_group_spare(r->tree, &list[i], group.count, &group.taken);
            pthread_mutex_lock(&gLiveLock);
            uint32_t at = atomic_load(&d->liveCount);

            group.first       = d->liveUsed;
            memcpy(&d->liveMembers[d->liveUsed], &list[i], group.count * sizeof(*list));
            d->liveUsed      += group.count;
            d->liveGroups[at] = group;
            atomic_store(&d->liveCount, at + 1);
            pthread_mutex_unlock(&gLiveLock);
        }
        i = to;
    }

    free(list);
}

// The beginnings first; whole files only where those are the same as another's - notes §3
static bool read_contents(tDsDupes * d, tDsTree * tree, uint64_t smallest, _Atomic bool * stop) {
    uint32_t   count = atomic_load(&tree->nodeCount), n = 0, longOnes = 0, again = 0;
    uint32_t * list;
    uint64_t   bytes = 0;
    tReading   r     = {.tree = tree, .d = d, .stop = stop, .smallest = smallest};
    bool       good;
    uint32_t * runOf;
    uint32_t   runs  = 0;

    for (uint32_t i = 0; i < count; i++) {
        const tDsNode * node = &tree->nodes[i];

        if (((node->flags & DS_NEEDED) != 0) && !never_matches(node)) {
            d->hashCount++;
            n     += node->kind != eDsFolder;
            bytes += (node->kind == eDsFile) ? ((node->size <= SMALL) ? node->size : SMALL) : 0;
        }
    }

    d->hashes    = calloc((size_t)d->hashCount + 1, DS_HASH_BYTES);
    list         = malloc(((size_t)n + 1) * sizeof(*list));

    if ((d->hashes == NULL) || (list == NULL)) {
        free(list);
        return false;
    }
    n            = 0;
    d->hashCount = 0;

    for (uint32_t i = 0; i < count; i++) {
        tDsNode * node = &tree->nodes[i];

        if (((node->flags & DS_NEEDED) != 0) && !never_matches(node)) {
            node->hash = ++d->hashCount;

            if (node->kind != eDsFolder) {
                list[n++] = i;
            }
        }
    }

    atomic_store(&d->bytesToRead, bytes);
    atomic_store(&d->stage, 1);
    r.list       = list;
    r.count      = n;
    good         = read_all(&r);

    for (uint32_t i = 0; i < n; i++) {
        const tDsNode * node = &tree->nodes[list[i]];

        if ((node->kind == eDsFile) && (node->size > SMALL) && ((node->flags & DS_UNREADABLE) == 0)) {
            list[longOnes++] = list[i];
        }
    }

    gSortTree    = tree;
    gSortDupes   = d;
    qsort(list, longOnes, sizeof(*list), by_size_and_hash);
    bytes        = 0;
    r.runs       = malloc(((size_t)longOnes + 1) * sizeof(*r.runs));
    runOf        = malloc(((size_t)longOnes + 1) * sizeof(*runOf));

    if ((r.runs == NULL) || (runOf == NULL)) {
        free(r.runs);
        free(runOf);
        free(list);
        return false;
    }

    for (uint32_t i = 0; i < longOnes;) {
        uint32_t to = i + 1;

        while ((to < longOnes) && alike(tree, d, list[i], list[to])) {
            to++;
        }

        if ((to - i) > 1) {
            r.runs[runs].first = again;
            r.runs[runs].count = to - i;
            atomic_store(&r.runs[runs].left, to - i);
            runs++;
        }

        for (uint32_t k = i; k < to; k++) {
            if ((to - i) > 1) {
                runOf[again]  = runs - 1;
                bytes        += tree->nodes[list[k]].size;
                list[again++] = list[k];
            } else {                                                                             // like nothing else, so it stays unlike everything
                CC_SHA256(&list[k], sizeof(list[k]), &d->hashes[(size_t)tree->nodes[list[k]].hash * DS_HASH_BYTES]);
            }
        }

        i = to;
    }

    atomic_store(&d->bytesRead, 0);
    atomic_store(&d->bytesToRead, bytes);
    atomic_store(&d->stage, 2);
    r.count        = again;
    r.whole        = true;
    r.runOf        = runOf;
    d->liveMembers = malloc(((size_t)again + 1) * sizeof(*d->liveMembers));
    d->liveGroups  = malloc((((size_t)again / 2) + 1) * sizeof(*d->liveGroups));
    good           = good && (d->liveMembers != NULL) && (d->liveGroups != NULL) && read_all(&r);
    free(r.runs);
    free(runOf);
    free(list);
    return good;
}

static int by_bytes(const void * a, const void * b) {
    return memcmp(a, b, DS_HASH_BYTES + 1);
}

// What a folder holds: the hashes of its contents in order of hash, so names play no part
static void finish_folder(uint8_t * entries, size_t count, uint8_t * out) {
    CC_SHA256_CTX sha;

    qsort(entries, count, DS_HASH_BYTES + 1, by_bytes);
    CC_SHA256_Init(&sha);
    CC_SHA256_Update(&sha, "folder", 6);
    CC_SHA256_Update(&sha, entries, (CC_LONG)(count * (DS_HASH_BYTES + 1)));
    CC_SHA256_Final(out, &sha);
}

static bool hash_folders(const tDsDupes * d, tDsTree * tree) {
    uint8_t * entries = NULL;
    size_t    room    = 0;

    for (uint32_t i = atomic_load(&tree->nodeCount); i-- > 0;) {
        tDsNode * n     = &tree->nodes[i];
        size_t    count = 0;
        bool      good  = true;

        if ((n->kind != eDsFolder) || (n->hash == 0)) {
            continue;
        }

        if (n->count > room) {
            room    = (size_t)n->count * 2;
            free(entries);
            entries = malloc(room * (DS_HASH_BYTES + 1));

            if (entries == NULL) {
                return false;
            }
        }

        for (uint32_t c = n->first; good && (c < (n->first + n->count)); c++) {
            const uint8_t * hash = ds_hash(d, tree, c);

            if (ignored(tree, c)) {
                continue;
            }

            if (hash == NULL) {
                good = false;
                break;
            }
            entries[count * (DS_HASH_BYTES + 1)] = tree->nodes[c].kind;
            memcpy(&entries[(count * (DS_HASH_BYTES + 1)) + 1], hash, DS_HASH_BYTES);
            count++;
        }

        if (good) {
            finish_folder(entries, count, &d->hashes[(size_t)n->hash * DS_HASH_BYTES]);
        } else {
            n->hash = 0;
        }
    }

    free(entries);
    return true;
}

// ---- The groups ----------------------------------------------------------------------------------------------------

static bool names_match(const tDsTree * tree, uint32_t a, uint32_t b, int depth);

static int by_name(const void * a, const void * b) {
    return strcmp(ds_name(gSortTree, *(const uint32_t *)a), ds_name(gSortTree, *(const uint32_t *)b));
}

static uint32_t * sorted_contents(const tDsTree * tree, uint32_t folder, uint32_t * count) {
    const tDsNode * n    = &tree->nodes[folder];
    uint32_t *      list = malloc(((size_t)n->count + 1) * sizeof(*list));

    *count    = 0;

    for (uint32_t c = n->first; (list != NULL) && (c < (n->first + n->count)); c++) {
        if (!ignored(tree, c) && ((tree->nodes[c].flags & DS_GONE) == 0)) {
            list[(*count)++] = c;
        }
    }

    gSortTree = tree;

    if (list != NULL) {
        qsort(list, *count, sizeof(*list), by_name);
    }
    return list;
}

static bool names_match(const tDsTree * tree, uint32_t a, uint32_t b, int depth) {
    uint32_t   m, n;
    uint32_t * x    = sorted_contents(tree, a, &m);
    uint32_t * y    = sorted_contents(tree, b, &n);
    bool       same = (x != NULL) && (y != NULL) && (m == n) && (depth < DEPTH_MAX);

    for (uint32_t i = 0; same && (i < m); i++) {
        same = (strcmp(ds_name(tree, x[i]), ds_name(tree, y[i])) == 0) && (tree->nodes[x[i]].kind == tree->nodes[y[i]].kind)
               && (tree->nodes[x[i]].size == tree->nodes[y[i]].size) && ((tree->nodes[x[i]].kind != eDsFolder) || names_match(tree, x[i], y[i], depth + 1));
    }

    free(x);
    free(y);
    return same;
}

// notes §5: which copies share their room on the disk
static uint64_t clone_id(const char * path) {
    struct attrlist want = {.bitmapcount = ATTR_BIT_MAP_COUNT, .forkattr = ATTR_CMNEXT_CLONEID};

    struct {
        uint32_t bytes;
        uint64_t id;
    } __attribute__((packed)) got = {0};

    return ((getattrlist(path, &want, &got, sizeof(got), FSOPT_NOFOLLOW | FSOPT_ATTR_CMN_EXTENDED) == 0) && (got.bytes >= sizeof(got))) ? got.id : 0;
}

typedef struct {
    uint64_t * ids;                 // 0 empty
    size_t     room, used;
} tIdSet;

static bool id_seen(tIdSet * set, uint64_t id) {
    if ((set->used * 2) >= set->room) {
        tIdSet more = {.room = (set->room == 0) ? 64 : (set->room * 2)};

        more.ids = calloc(more.room, sizeof(*more.ids));

        if (more.ids == NULL) {
            return false;
        }

        for (size_t i = 0; i < set->room; i++) {
            if (set->ids[i] != 0) {
                id_seen(&more, set->ids[i]);
            }
        }

        free(set->ids);
        *set     = more;
    }

    for (size_t i = mix(id) & (set->room - 1); ; i = (i + 1) & (set->room - 1)) {
        if (set->ids[i] == id) {
            return true;
        }

        if (set->ids[i] == 0) {
            set->ids[i] = id;
            set->used++;
            return false;
        }
    }
}

// What a copy takes that no copy before it does
static uint64_t own_room(const tDsTree * tree, uint32_t node, tIdSet * seen, int depth) {
    const tDsNode * n     = &tree->nodes[node];
    uint64_t        total = 0;
    char            path[DS_PATH_MAX];

    if (((n->flags & DS_GONE) != 0) || (n->alloc == 0) || (depth > DEPTH_MAX)) {
        return 0;
    }

    if (n->kind == eDsFolder) {
        for (uint32_t c = n->first; c < (n->first + n->count); c++) {
            total += own_room(tree, c, seen, depth + 1);
        }

        return total;
    }

    if ((n->kind == eDsFile) && (n->alloc >= CLONE_WORTH) && ds_path(tree, node, path, sizeof(path))) {
        uint64_t id = clone_id(path);

        if ((id != 0) && id_seen(seen, id ^ ((uint64_t)n->root << 56))) {
            return 0;
        }
    }
    return n->alloc;
}

uint64_t ds_group_spare(const tDsTree * tree, const uint32_t * members, uint32_t count, uint64_t * taken) {
    uint64_t total = 0, largest = 0;
    tIdSet   seen = {0};

    for (uint32_t i = 0; i < count; i++) {
        uint64_t own = ds_gone(tree, members[i]) ? 0 : own_room(tree, members[i], &seen, 0);

        total  += own;
        largest = (own > largest) ? own : largest;
    }

    free(seen.ids);
    *taken = total;
    return total - largest;
}

uint32_t ds_group_alive(const tDsDupes * d, const tDsTree * tree, uint32_t group) {
    uint32_t alive = 0;

    for (uint32_t i = 0; i < d->groups[group].count; i++) {
        alive += !ds_gone(tree, d->members[d->groups[group].first + i]);
    }

    return alive;
}

static int by_taken(const void * a, const void * b) {
    const tDsGroup * x = a, * y = b;

    if (x->taken != y->taken) {
        return (x->taken > y->taken) ? -1 : 1;
    }
    return (x->first < y->first) ? -1 : (x->first > y->first);
}

// Said already by the folders they are in: each copy is in its own copy of one folder - notes §5
static bool implied(const tDsTree * tree, const uint32_t * groupOf, const uint32_t * members, uint32_t count) {
    uint32_t group = groupOf[tree->nodes[members[0]].parent];

    if (group == 0) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        uint32_t parent = tree->nodes[members[i]].parent;

        if ((groupOf[parent] != group) || ((i > 0) && (parent == tree->nodes[members[i - 1]].parent))) {
            return false;
        }
    }

    return true;
}

static bool make_groups(tDsDupes * d, tDsTree * tree, uint64_t smallest) {
    uint32_t   count = atomic_load(&tree->nodeCount), n = 0, kept = 0;
    uint32_t * list    = malloc(((size_t)d->hashCount + 1) * sizeof(*list));
    uint32_t * groupOf = calloc((size_t)count + 1, sizeof(*groupOf));

    if ((list == NULL) || (groupOf == NULL)) {
        free(list);
        free(groupOf);
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        const tDsNode * node = &tree->nodes[i];

        if (  (ds_hash(d, tree, i) != NULL) && (node->size > 0) && (node->size >= smallest) && ((node->flags & DS_LINKED_TWIN) == 0)
           && ((node->kind == eDsFile) || (node->kind == eDsFolder)) && !ignored(tree, i)) {
            list[n++] = i;
        }
    }

    gSortTree  = tree;
    gSortDupes = d;
    qsort(list, n, sizeof(*list), by_size_and_hash);
    d->members = list;
    d->groups  = malloc((((size_t)n / 2) + 1) * sizeof(*d->groups));

    for (uint32_t i = 0; (d->groups != NULL) && (i < n);) {
        uint32_t to = i + 1;

        while ((to < n) && alike(tree, d, list[i], list[to])) {
            to++;
        }

        if ((to - i) > 1) {
            d->groups[d->groupCount++] = (tDsGroup){
                .first = i, .count = to - i, .size = tree->nodes[list[i]].size, .folder = tree->nodes[list[i]].kind == eDsFolder
            };

            for (uint32_t k = i; k < to; k++) {
                groupOf[list[k]] = d->groupCount;
            }
        }
        i = to;
    }

    for (uint32_t g = 0; (d->groups != NULL) && (g < d->groupCount); g++) {
        tDsGroup *       group   = &d->groups[g];
        const uint32_t * members = &list[group->first];

        if (implied(tree, groupOf, members, group->count)) {
            continue;
        }

        for (uint32_t k = 1; !group->namesDiffer && (k < group->count); k++) {
            group->namesDiffer = group->folder ? !names_match(tree, members[0], members[k], 0)
                                 : (strcmp(ds_name(tree, members[0]), ds_name(tree, members[k])) != 0);
        }

        group->spare      = ds_group_spare(tree, members, group->count, &group->taken);
        d->memberCount   += group->count;
        d->groups[kept++] = *group;
    }

    d->groupCount = kept;
    free(groupOf);

    if (d->groups != NULL) {
        qsort(d->groups, d->groupCount, sizeof(*d->groups), by_taken);
    }
    return d->groups != NULL;
}

bool ds_dupes_find(tDsDupes * d, tDsTree * tree, uint64_t smallest, _Atomic bool * stop) {
    ds_dupes_free(d);
    return mark_needed(tree, smallest) && read_contents(d, tree, smallest, stop) && hash_folders(d, tree) && !atomic_load(stop) && make_groups(d, tree, smallest);
}

void ds_dupes_free(tDsDupes * d) {
    free(d->hashes);
    free(d->members);
    free(d->groups);
    free(d->liveMembers);
    free(d->liveGroups);
    memset(d, 0, sizeof(*d));
}

// ---- Side by side ----------------------------------------------------------------------------------------------------

typedef struct {
    const tDsDupes * d;
    const tDsTree *  tree;
    tDsPair *        pairs;
    uint32_t         count, max;
} tCompare;

static bool same_contents(const tCompare * c, uint32_t a, uint32_t b) {
    const uint8_t * x = ds_hash(c->d, c->tree, a), * y = ds_hash(c->d, c->tree, b);

    return (x != NULL) && (y != NULL) && (c->tree->nodes[a].kind == c->tree->nodes[b].kind) && (memcmp(x, y, DS_HASH_BYTES) == 0);
}

static void compare_folder(tCompare * c, uint32_t left, uint32_t right, int depth);

static void add_pair(tCompare * c, uint32_t left, uint32_t right, int depth, tDsPairState state) {
    if ((c->count >= c->max) || (depth > DEPTH_MAX)) {
        return;
    }
    c->pairs[c->count++] = (tDsPair){
        left, right, depth, state
    };

    if (((left == DS_NONE) || (c->tree->nodes[left].kind == eDsFolder)) && ((right == DS_NONE) || (c->tree->nodes[right].kind == eDsFolder))) {
        compare_folder(c, left, right, depth + 1);
    }
}

static void compare_folder(tCompare * c, uint32_t left, uint32_t right, int depth) {
    uint32_t   m = 0, n = 0, i = 0, k = 0;
    uint32_t * x = (left != DS_NONE) ? sorted_contents(c->tree, left, &m) : NULL;
    uint32_t * y = (right != DS_NONE) ? sorted_contents(c->tree, right, &n) : NULL;

    // the ones whose name the other side has not got, paired by what is in them
    for (uint32_t a = 0; (x != NULL) && (y != NULL) && (((uint64_t)m * n) < PAIRS_WORTH) && (a < m); a++) {
        if (bsearch(&x[a], y, n, sizeof(*y), by_name) != NULL) {
            continue;
        }

        for (uint32_t b = 0; b < n; b++) {
            if ((y[b] != DS_NONE) && same_contents(c, x[a], y[b]) && (bsearch(&y[b], x, m, sizeof(*x), by_name) == NULL)) {
                add_pair(c, x[a], y[b], depth, eDsPairRenamed);
                memmove(&y[b], &y[b + 1], (n - b - 1) * sizeof(*y));
                n--;
                memmove(&x[a], &x[a + 1], (m - a - 1) * sizeof(*x));
                m--;
                a--;
                break;
            }
        }
    }

    while (((i < m) || (k < n)) && (c->count < c->max)) {
        int order = (i >= m) ? 1 : (k >= n) ? -1 : by_name(&x[i], &y[k]);

        if (order == 0) {
            add_pair(c, x[i], y[k], depth, same_contents(c, x[i], y[k]) ? eDsPairSame : eDsPairDiffers);
            i++;
            k++;
        } else if (order < 0) {
            add_pair(c, x[i++], DS_NONE, depth, eDsPairLeftOnly);
        } else {
            add_pair(c, DS_NONE, y[k++], depth, eDsPairRightOnly);
        }
    }
    free(x);
    free(y);
}

tDsPair * ds_compare(const tDsDupes * d, const tDsTree * tree, uint32_t left, uint32_t right, uint32_t max, uint32_t * count) {
    tCompare c = {.d = d, .tree = tree, .max = max, .pairs = malloc((size_t)max * sizeof(tDsPair))};

    if (c.pairs != NULL) {
        compare_folder(&c, left, right, 0);
    }
    *count = c.count;
    return c.pairs;
}

// ---- As it is on the disk now ------------------------------------------------------------------------------------------

// notes §7: before anything goes a "._name" counts, unless it is a real AppleDouble with "name" beside it
static bool leaves_out(const char * folder, const char * name) {
    static const uint8_t magic[4] = {0x00, 0x05, 0x16, 0x07};
    uint8_t              start[4] = {0};
    char                 path[DS_PATH_MAX];
    int                  fd;

    if (!ds_ignores(name) || (strncmp(name, "._", 2) != 0)) {
        return ds_ignores(name);
    }

    if ((snprintf(path, sizeof(path), "%s/%s", folder, name + 2) >= (int)sizeof(path)) || (access(path, F_OK) != 0)) {
        return false;
    }
    snprintf(path, sizeof(path), "%s/%s", folder, name);
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);

    if (fd < 0) {
        return false;
    }
    bool                 made     = (read(fd, start, sizeof(start)) == (ssize_t)sizeof(start)) && (memcmp(start, magic, sizeof(magic)) == 0);

    close(fd);
    return made;
}

static bool fresh(const char * path, uint8_t * out, uint8_t * kind, void * buffer, _Atomic uint64_t * bytesRead, _Atomic bool * stop, int depth) {
    struct stat     st;

    if ((lstat(path, &st) != 0) || (depth > DEPTH_MAX) || atomic_load(stop) || ((st.st_flags & SF_DATALESS) != 0)) {
        return false;
    }

    if (S_ISLNK(st.st_mode)) {
        *kind = eDsLink;
        return hash_link(path, out);
    }

    if (S_ISREG(st.st_mode)) {
        *kind = eDsFile;
        return hash_file(path, (uint64_t)st.st_size, true, buffer, out, bytesRead, stop);
    }

    if (!S_ISDIR(st.st_mode)) {
        return false;
    }
    DIR *           dir     = opendir(path);
    uint8_t *       entries = NULL;
    size_t          count = 0, room = 0;
    bool            good    = dir != NULL;
    struct dirent * entry;

    *kind = eDsFolder;

    while (good && ((entry = readdir(dir)) != NULL)) {
        char      sub[DS_PATH_MAX];

        if ((strcmp(entry->d_name, ".") == 0) || (strcmp(entry->d_name, "..") == 0) || ((entry->d_type == DT_REG) && leaves_out(path, entry->d_name))) {
            continue;
        }

        if (count == room) {
            uint8_t * more = realloc(entries, (room = (room + 32) * 2) * (DS_HASH_BYTES + 1));

            if (more == NULL) {
                good = false;
                break;
            }
            entries = more;
        }
        uint8_t * at = &entries[count++ * (DS_HASH_BYTES + 1)];

        good = (snprintf(sub, sizeof(sub), "%s/%s", path, entry->d_name) < (int)sizeof(sub)) && fresh(sub, at + 1, at, buffer, bytesRead, stop, depth + 1);
    }

    if (dir != NULL) {
        closedir(dir);
    }

    if (good) {
        uint8_t none[1];

        finish_folder((entries != NULL) ? entries : none, count, out);
    }
    free(entries);
    return good;
}

bool ds_fresh_hash(const char * path, uint8_t out[DS_HASH_BYTES], _Atomic uint64_t * bytesRead, _Atomic bool * stop) {
    void *  buffer = malloc(READ_BYTES);
    uint8_t kind   = 0;
    bool    good   = (buffer != NULL) && fresh(path, out, &kind, buffer, bytesRead, stop, 0);

    free(buffer);
    return good;
}
