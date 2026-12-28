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

// Notes: Docs/code-notes/dsTree.md

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/attr.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vnode.h>
#include <unistd.h>

#include "dsTree.h"

#define NODES_MAX      (120u * 1000u * 1000u)               // notes §1
#define NAMES_MAX      (8ull * 1024ull * 1024ull * 1024ull)
#define BULK_BYTES     (256 * 1024)
#define DATA_VOLUME    "/System/Volumes/Data"

typedef struct sWork {
    struct sWork * next;
    uint32_t       node;
    char           path[];
} tWork;

typedef struct {
    tDsTree *       tree;
    pthread_mutex_t lock;
    pthread_cond_t  more;
    tWork *         stack;
    int             working;
    _Atomic bool *  stop;
    dev_t           devices[DS_ROOTS_MAX];
} tScan;

typedef struct {
    tDsNode * nodes;                // names count from the start of `names`
    size_t    count, room;
    char *    names;
    size_t    nameBytes, nameRoom;
} tBatch;

static pthread_mutex_t gLiveLock = PTHREAD_MUTEX_INITIALIZER;

void ds_live_lock(void) {
    pthread_mutex_lock(&gLiveLock);
}

void ds_live_unlock(void) {
    pthread_mutex_unlock(&gLiveLock);
}

// ---- The store ----------------------------------------------------------------------------------------------------

static void * reserve(size_t bytes) {
    void * p = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);

    return (p == MAP_FAILED) ? NULL : p;
}

bool ds_tree_start(tDsTree * tree) {
    ds_tree_free(tree);
    tree->nodes = reserve((size_t)NODES_MAX * sizeof(tDsNode));
    tree->names = reserve(NAMES_MAX);
    tree->soFar = reserve((size_t)NODES_MAX * sizeof(*tree->soFar));

    if ((tree->nodes == NULL) || (tree->soFar == NULL) || (tree->names == NULL)) {
        ds_tree_free(tree);
        return false;
    }
    return true;
}

void ds_tree_free(tDsTree * tree) {
    if (tree->nodes != NULL) {
        munmap(tree->nodes, (size_t)NODES_MAX * sizeof(tDsNode));
    }

    if (tree->names != NULL) {
        munmap(tree->names, NAMES_MAX);
    }

    if (tree->soFar != NULL) {
        munmap((void *)tree->soFar, (size_t)NODES_MAX * sizeof(*tree->soFar));
    }
    free(tree->big);
    memset(tree, 0, sizeof(*tree));
}

const char * ds_name(const tDsTree * tree, uint32_t node) {
    return tree->names + tree->nodes[node].name;
}

bool ds_path(const tDsTree * tree, uint32_t node, char * out, size_t len) {
    char            built[DS_PATH_MAX];
    size_t          at   = sizeof(built) - 1;
    bool            firm = false;
    const tDsNode * n    = &tree->nodes[node];
    const char *    root = tree->roots[n->root];

    built[at] = '\0';

    while (n->parent != DS_NONE) {
        const char * name  = tree->names + n->name;
        size_t       bytes = strlen(name);

        if ((bytes + 1) > at) {
            out[0] = '\0';
            return false;
        }
        at         -= bytes;
        memcpy(&built[at], name, bytes);
        built[--at] = '/';
        firm        = (n->flags & DS_FIRM) != 0;
        n           = &tree->nodes[n->parent];
    }

    if (firm || ((strcmp(root, "/") == 0) && (built[at] != '\0'))) {
        root = "";
    }

    if (snprintf(out, len, "%s%s", root, &built[at]) >= (int)len) {
        out[0] = '\0';
        return false;
    }
    return true;
}

bool ds_seen_skips(const char * name) {
    return (strcmp(name, ".DS_Store") == 0) || (strcmp(name, ".localized") == 0);
}

// macOS writes the "._" files of an exFAT disk again by itself, moments later
int64_t ds_seen_date(const char * name, int64_t modified) {
    return (strncmp(name, "._", 2) == 0) ? 0 : modified;
}

void ds_seen_add(tDsSeen * seen, uint64_t inode, uint64_t size, int64_t modified, bool file) {
    uint64_t x = (inode + 0x9E3779B97F4A7C15ull) * 0xBF58476D1CE4E5B9ull;

    seen->count++;
    seen->inodes += x ^ (x >> 29);              // in any order

    if (file) {
        seen->size  += size;
        seen->newest = (modified > seen->newest) ? modified : seen->newest;
    }
}

static void see(const tDsTree * tree, uint32_t node, tDsSeen * seen) {
    const tDsNode * n = &tree->nodes[node];

    if (((n->flags & DS_GONE) != 0) || ds_seen_skips(ds_name(tree, node))) {
        return;
    }
    ds_seen_add(seen, n->inode, n->size, ds_seen_date(ds_name(tree, node), n->modified), n->kind == eDsFile);

    for (uint32_t i = 0; (n->kind == eDsFolder) && (i < n->count); i++) {
        see(tree, n->first + i, seen);
    }
}

tDsSeen ds_seen_in_tree(const tDsTree * tree, uint32_t node) {
    tDsSeen seen = {.inode = tree->nodes[node].inode};

    see(tree, node, &seen);
    return seen;
}

bool ds_gone(const tDsTree * tree, uint32_t node) {
    for (uint32_t i = node; i != DS_NONE; i = tree->nodes[i].parent) {
        if ((tree->nodes[i].flags & DS_GONE) != 0) {
            return true;
        }
    }

    return false;
}

bool ds_inside(const tDsTree * tree, uint32_t node, uint32_t folder) {
    for (uint32_t i = node; i != DS_NONE; i = tree->nodes[i].parent) {
        if (i == folder) {
            return true;
        }
    }

    return false;
}

void ds_tree_remove(tDsTree * tree, uint32_t node) {
    tDsNode * n = &tree->nodes[node];

    if (ds_gone(tree, node)) {
        return;
    }
    n->flags |= DS_GONE;

    for (uint32_t i = n->parent; i != DS_NONE; i = tree->nodes[i].parent) {
        tree->nodes[i].size  -= n->size;
        tree->nodes[i].alloc -= n->alloc;
    }
}

bool ds_contains(const char * outer, const char * inner) {
    size_t n = strlen(outer);

    if (strcmp(outer, "/") == 0) {
        return true;
    }
    return (strncmp(outer, inner, n) == 0) && ((inner[n] == '/') || (inner[n] == '\0'));
}

// ---- What a folder is ---------------------------------------------------------------------------------------------

bool ds_is_package(const char * name) {
    static const char *const kinds[] = {
        "app",           "component", "vst",          "vst3",         "clap",      "aaxplugin", "bundle",   "framework", "plugin", "kext",
        "photoslibrary", "logicx",    "band",         "musiclibrary", "tvlibrary", "xcodeproj", "xcassets", "rtfd",      "dSYM",   "xcarchive",
        "imovielibrary", "fcpbundle", "sparsebundle", "lproj",        "prefPane",  "appex",     "xpc",      "driver",    "pvm",    "utm",
        "mlmodelc",      "nib",       "storyboardc",  "docset",       "download",  "aplibrary", "saver",    "qlgenerator"
    };
    const char *             dot     = strrchr(name, '.');

    for (size_t i = 0; (dot != NULL) && (dot != name) && (i < (sizeof(kinds) / sizeof(kinds[0]))); i++) {
        if (strcasecmp(dot + 1, kinds[i]) == 0) {
            return true;
        }
    }

    return false;
}

// Which are Time Machine's. A new answer is put together aside and takes the place of the last one whole - dsBackups notes §6
typedef struct {
    char  paths[DS_ROOTS_MAX][1024];
    dev_t devices[DS_ROOTS_MAX];
    int   pathCount, deviceCount;
    bool  full;
} tForbidden;

static tForbidden       gForbidden, gForbiddenNext;
static bool             gForbidOthers;
static pthread_rwlock_t gForbidLock = PTHREAD_RWLOCK_INITIALIZER;

static void add_path(tForbidden * to, const char * path) {
    for (int i = 0; i < to->pathCount; i++) {
        if (strcmp(to->paths[i], path) == 0) {
            return;
        }
    }

    if (to->pathCount < DS_ROOTS_MAX) {
        snprintf(to->paths[to->pathCount++], sizeof(to->paths[0]), "%s", path);
    } else {
        to->full = true;
    }
}

static void add_device(tForbidden * to, dev_t device) {
    for (int i = 0; i < to->deviceCount; i++) {
        if (to->devices[i] == device) {
            return;
        }
    }

    if (to->deviceCount < DS_ROOTS_MAX) {
        to->devices[to->deviceCount++] = device;
    } else {
        to->full = true;
    }
}

void ds_forbid(const char * path) {
    pthread_rwlock_wrlock(&gForbidLock);
    add_path(&gForbidden, path);                // from now on
    add_path(&gForbiddenNext, path);            // and in the answer being put together
    pthread_rwlock_unlock(&gForbidLock);
}

void ds_forbid_device(dev_t device) {
    pthread_rwlock_wrlock(&gForbidLock);
    add_device(&gForbidden, device);
    add_device(&gForbiddenNext, device);
    pthread_rwlock_unlock(&gForbidLock);
}

void ds_forbid_begin(void) {
    pthread_rwlock_wrlock(&gForbidLock);
    memset(&gForbiddenNext, 0, sizeof(gForbiddenNext));
    pthread_rwlock_unlock(&gForbidLock);
}

void ds_forbid_end(bool known) {
    pthread_rwlock_wrlock(&gForbidLock);

    if (known) {                                // not known: what was forbidden stays so as well
        gForbidden = gForbiddenNext;
    }
    gForbidOthers = !known;
    pthread_rwlock_unlock(&gForbidLock);
}

bool ds_is_backups_device(dev_t device) {
    struct stat own, data;
    bool        found  = false;

    pthread_rwlock_rdlock(&gForbidLock);

    for (int i = 0; !found && (i < gForbidden.deviceCount); i++) {
        found = gForbidden.devices[i] == device;
    }

    bool        others = gForbidOthers || gForbidden.full;

    pthread_rwlock_unlock(&gForbidLock);

    return found || (others && !((stat("/", &own) == 0) && (own.st_dev == device)) && !((stat(DATA_VOLUME, &data) == 0) && (data.st_dev == device)));
}

static bool is_backups_name(const char * name, size_t n) {
    static const char *const names[] = {
        "Backups.backupdb", ".MobileBackups", ".MobileBackups.trash", ".timemachine", "com.apple.TimeMachine.localsnapshots"
    };

    static const char        mark[] = "com.apple.TimeMachine.", image[] = ".backupbundle";

    // the disk image of a backup over the network, and what is only in one
    if (  ((n >= (sizeof(mark) - 1)) && (strncasecmp(name, mark, sizeof(mark) - 1) == 0))
       || ((n >= (sizeof(image) - 1)) && (strncasecmp(name + n - (sizeof(image) - 1), image, sizeof(image) - 1) == 0))) {
        return true;
    }

    for (size_t i = 0; i < (sizeof(names) / sizeof(names[0])); i++) {
        if ((strlen(names[i]) == n) && (strncasecmp(name, names[i], n) == 0)) {
            return true;
        }
    }

    return false;
}

bool ds_is_backups_name(const char * name) {
    return is_backups_name(name, strlen(name));
}

bool ds_is_backups(const char * path) {
    pthread_rwlock_rdlock(&gForbidLock);
    bool found = (gForbidOthers || gForbidden.full) && (ds_contains("/Volumes", path) || ds_contains(DATA_VOLUME "/Volumes", path));

    for (int i = 0; !found && (i < gForbidden.pathCount); i++) {
        found = ds_contains(gForbidden.paths[i], path);
    }

    pthread_rwlock_unlock(&gForbidLock);

    if (found) {
        return true;
    }

    for (const char * p = path; *p != '\0';) {
        size_t n = strcspn(p, "/");

        if (is_backups_name(p, n)) {
            return true;
        }
        p += n + ((p[n] == '/') ? 1 : 0);
    }

    return false;
}

static bool is_store(const char * name) {
    static const char *const stores[] = {
        ".Trash",                                  ".Trashes", ".Spotlight-V100", ".fseventsd", ".DocumentRevisions-V100", ".TemporaryItems", ".PKInstallSandboxManager",
        ".PKInstallSandboxManager-SystemSoftware", ".HFS+ Private Directory Data\r"
    };

    for (size_t i = 0; i < (sizeof(stores) / sizeof(stores[0])); i++) {
        if (strcmp(name, stores[i]) == 0) {
            return true;
        }
    }

    return false;
}

// notes §4: by the path, for a folder that is not in one already marked
static bool is_system_path(const char * path, const char * name) {
    static const char *const own[] = {"/Users", "/Volumes"};
    const char *             p     = path;

    if ((name[0] == '.') || (strcmp(name, "node_modules") == 0)) {
        return true;
    }

    if (strncmp(p, DATA_VOLUME "/", sizeof(DATA_VOLUME)) == 0) {
        p += sizeof(DATA_VOLUME) - 1;
    }

    if (strcmp(p, DATA_VOLUME) == 0) {
        return false;
    }

    for (size_t i = 0; i < (sizeof(own) / sizeof(own[0])); i++) {
        if (ds_contains(own[i], p)) {
            const char * user = strchr(p + 1, '/');
            const char * rest = (user != NULL) ? strchr(user + 1, '/') : NULL;

            return (i == 0) && (rest != NULL) && (strcmp(rest, "/Library") == 0);
        }
    }

    // a folder chosen elsewhere, such as in /tmp, is the user's; the Mac's own top folders are not
    return ds_contains("/Library", p) || ds_contains("/Applications", p) || ds_contains("/System", p) || ds_contains("/usr", p)
           || ds_contains("/opt", p) || ds_contains("/private/var", p) || ds_contains("/private/etc", p) || ds_contains("/bin", p)
           || ds_contains("/sbin", p) || ds_contains("/cores", p);
}

static bool is_cloud_folder(const char * path) {
    const char * at = strstr(path, "/Library/");

    return (at != NULL) && ((strcmp(at, "/Library/Mobile Documents") == 0) || (strcmp(at, "/Library/CloudStorage") == 0));
}

// ---- Reading a folder ---------------------------------------------------------------------------------------------

static bool batch_add(tBatch * b, const tDsNode * node, const char * name) {
    size_t bytes = strlen(name) + 1;

    if (b->count == b->room) {
        size_t    room = (b->room == 0) ? 1024 : (b->room * 2);
        tDsNode * more = realloc(b->nodes, room * sizeof(*more));

        if (more == NULL) {
            return false;
        }
        b->nodes = more;
        b->room  = room;
    }

    if ((b->nameBytes + bytes) > b->nameRoom) {
        size_t room = (b->nameRoom + bytes) * 2;
        char * more = realloc(b->names, room);

        if (more == NULL) {
            return false;
        }
        b->names    = more;
        b->nameRoom = room;
    }
    b->nodes[b->count]      = *node;
    b->nodes[b->count].name = b->nameBytes;
    memcpy(&b->names[b->nameBytes], name, bytes);
    b->nameBytes           += bytes;
    b->count++;
    return true;
}

#define TAKE(into)    (memcpy(&(into), at, sizeof(into)), at += sizeof(into))

// notes §3
static void read_entry(const char * entry, tBatch * batch) {
    const char *    at    = entry + sizeof(uint32_t);
    attribute_set_t has;
    tDsNode         node  = {.kind = eDsOther};
    const char *    name  = NULL;
    uint32_t        error = 0;

    TAKE(has);

    if ((has.commonattr & ATTR_CMN_ERROR) != 0) {
        TAKE(error);
    }

    if ((has.commonattr & ATTR_CMN_NAME) != 0) {
        attrreference_t ref;

        memcpy(&ref, at, sizeof(ref));
        name = at + ref.attr_dataoffset;
        at  += sizeof(ref);
    }

    if (name == NULL) {
        return;
    }

    if ((has.commonattr & ATTR_CMN_OBJTYPE) != 0) {
        fsobj_type_t type;

        TAKE(type);
        node.kind = (type == VREG) ? eDsFile : (type == VDIR) ? eDsFolder : (type == VLNK) ? eDsLink : eDsOther;
    }

    if ((has.commonattr & ATTR_CMN_MODTIME) != 0) {
        struct timespec when;

        TAKE(when);
        node.modified = ((int64_t)when.tv_sec * 1000000000ll) + when.tv_nsec;
    }

    if ((has.commonattr & ATTR_CMN_FLAGS) != 0) {
        uint32_t flags;

        TAKE(flags);
        node.flags |= ((flags & SF_DATALESS) != 0) ? DS_IN_CLOUD : 0;
    }

    if ((has.commonattr & ATTR_CMN_FILEID) != 0) {
        TAKE(node.inode);
    }

    if ((has.dirattr & ATTR_DIR_MOUNTSTATUS) != 0) {
        uint32_t mount;

        TAKE(mount);
        node.flags |= ((mount & (DIR_MNTSTATUS_MNTPOINT | DIR_MNTSTATUS_TRIGGER)) != 0) ? DS_MOUNT : 0;
    }

    if ((has.fileattr & ATTR_FILE_LINKCOUNT) != 0) {
        uint32_t links;

        TAKE(links);
        node.flags |= ((links > 1) && (node.kind == eDsFile)) ? DS_LINKED_TWIN : 0;    // settled in settle_links()
    }
    uint64_t total = 0;

    if ((has.fileattr & ATTR_FILE_TOTALSIZE) != 0) {
        TAKE(total);
    }

    if ((has.fileattr & ATTR_FILE_ALLOCSIZE) != 0) {
        TAKE(node.alloc);
    }

    if ((has.fileattr & ATTR_FILE_DATALENGTH) != 0) {
        TAKE(node.size);
        node.flags |= (total > node.size) ? DS_RESOURCE : 0;
    }
    node.flags |= (error != 0) ? DS_UNREADABLE : 0;
    batch_add(batch, &node, name);
}

static bool read_folder(int fd, char * buffer, tBatch * batch) {
    struct attrlist want = {
        .bitmapcount = ATTR_BIT_MAP_COUNT,
        .commonattr  = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_ERROR | ATTR_CMN_NAME | ATTR_CMN_OBJTYPE | ATTR_CMN_MODTIME | ATTR_CMN_FLAGS | ATTR_CMN_FILEID,
        .dirattr     = ATTR_DIR_MOUNTSTATUS,
        .fileattr    = ATTR_FILE_LINKCOUNT | ATTR_FILE_TOTALSIZE | ATTR_FILE_ALLOCSIZE | ATTR_FILE_DATALENGTH,
    };

    for ( ; ;) {
        int          got   = getattrlistbulk(fd, &want, buffer, BULK_BYTES, 0);
        const char * entry = buffer;

        if (got <= 0) {
            return got == 0;
        }

        for (int i = 0; i < got; i++) {
            uint32_t bytes;

            memcpy(&bytes, entry, sizeof(bytes));
            read_entry(entry, batch);
            entry += bytes;
        }
    }
}

// notes §7: only once they are whole, so that the window never meets half a node
static void publish(tDsTree * tree, uint32_t folder, uint32_t first, uint32_t count, uint64_t bytes) {
    ds_live_lock();
    tree->nodes[folder].first = first;
    tree->nodes[folder].count = count;

    for (uint32_t i = first; i < (first + count); i++) {
        if ((tree->nodes[i].kind != eDsFile) || (tree->nodes[i].alloc < DS_BIG)) {
            continue;
        }

        if (tree->bigCount == tree->bigRoom) {
            uint32_t   room = (tree->bigRoom + 512) * 2;
            uint32_t * more = realloc(tree->big, room * sizeof(*more));

            if (more == NULL) {
                break;
            }
            tree->big     = more;
            tree->bigRoom = room;
        }
        tree->big[tree->bigCount++] = i;
    }

    ds_live_unlock();

    for (uint32_t i = folder; i != DS_NONE; i = tree->nodes[i].parent) {
        atomic_fetch_add(&tree->soFar[i], bytes);
    }
}

// The contents into the tree, together, and the folders among them onto the stack
static void add_batch(tScan * scan, const tWork * work, tBatch * batch) {
    tDsTree * tree   = scan->tree;
    tWork *   found  = NULL;
    uint64_t  bytes  = 0;
    uint16_t  passed = tree->nodes[work->node].flags & (DS_NO_DUPES | DS_SYSTEM);
    bool      inside = ds_is_package(ds_name(tree, work->node)) && (tree->nodes[work->node].parent != DS_NONE);
    bool      freed  = is_cloud_folder(work->path);
    uint32_t  first;

    if (freed) {
        passed &= (uint16_t) ~DS_SYSTEM;
    } else if (inside) {
        passed |= DS_SYSTEM;
    }
    pthread_mutex_lock(&scan->lock);
    first            = atomic_load(&tree->nodeCount);

    if (((first + batch->count) > NODES_MAX) || ((tree->nameBytes + batch->nameBytes) > NAMES_MAX)) {
        atomic_store(&tree->full, true);
        pthread_mutex_unlock(&scan->lock);
        return;
    }
    uint64_t  names  = tree->nameBytes;

    tree->nameBytes += batch->nameBytes;
    atomic_store(&tree->nodeCount, first + (uint32_t)batch->count);
    pthread_mutex_unlock(&scan->lock);

    memcpy(&tree->names[names], batch->names, batch->nameBytes);

    for (size_t i = 0; i < batch->count; i++) {
        tDsNode *    n    = &tree->nodes[first + i];
        const char * name = &batch->names[batch->nodes[i].name];

        *n        = batch->nodes[i];
        n->name  += names;
        n->parent = work->node;
        n->root   = tree->nodes[work->node].root;
        n->flags |= passed;
        bytes    += n->alloc;

        if (n->kind != eDsFolder) {
            continue;
        }
        size_t       len  = strlen(work->path) + strlen(name) + 2;
        tWork *      sub  = malloc(sizeof(*sub) + len);

        if (sub == NULL) {
            n->flags |= DS_UNREADABLE;
            continue;
        }
        snprintf(sub->path, len, "%s%s%s", work->path, (strcmp(work->path, "/") == 0) ? "" : "/", name);
        n->flags |= is_store(name) ? (DS_NO_DUPES | DS_SYSTEM) : 0;
        n->flags |= ((n->flags & DS_SYSTEM) == 0) && is_system_path(sub->path, name) ? DS_SYSTEM : 0;

        n->flags |= ds_is_backups(sub->path) ? (DS_BACKUPS | DS_NO_DUPES | DS_SYSTEM) : 0;

        if (((n->flags & (DS_MOUNT | DS_IN_CLOUD | DS_BACKUPS)) != 0)) {
            free(sub);
            continue;
        }
        sub->node = first + (uint32_t)i;
        sub->next = found;
        found     = sub;
    }

    publish(tree, work->node, first, (uint32_t)batch->count, bytes);
    atomic_fetch_add(&tree->bytesFound, bytes);

    if (found != NULL) {
        tWork * last = found;

        while (last->next != NULL) {
            last = last->next;
        }
        pthread_mutex_lock(&scan->lock);
        last->next  = scan->stack;
        scan->stack = found;
        pthread_cond_broadcast(&scan->more);
        pthread_mutex_unlock(&scan->lock);
    }
}

static void scan_folder(tScan * scan, const tWork * work, char * buffer, tBatch * batch) {
    tDsNode *   node = &scan->tree->nodes[work->node];
    struct stat st;
    int         fd   = open(work->path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | ((node->parent == DS_NONE) ? 0 : O_NOFOLLOW));

    batch->count     = 0;
    batch->nameBytes = 0;

    if (fd < 0) {
        node->flags |= DS_UNREADABLE;
        atomic_fetch_add(&scan->tree->unreadable, 1);
        return;
    }

    if ((fstat(fd, &st) != 0) || (st.st_dev != scan->devices[node->root])) {
        node->flags |= DS_MOUNT;
    } else {
        if (!read_folder(fd, buffer, batch)) {
            node->flags |= DS_UNREADABLE;
            atomic_fetch_add(&scan->tree->unreadable, 1);
        }

        if (batch->count > 0) {
            add_batch(scan, work, batch);
        }
    }
    close(fd);
}

static void * scan_worker(void * arg) {
    tScan * scan   = arg;
    char *  buffer = malloc(BULK_BYTES);
    tBatch  batch  = {0};

    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
    pthread_mutex_lock(&scan->lock);

    while (buffer != NULL) {
        while ((scan->stack == NULL) && (scan->working > 0) && !atomic_load(scan->stop)) {
            pthread_cond_wait(&scan->more, &scan->lock);
        }

        if ((scan->stack == NULL) || atomic_load(scan->stop)) {
            break;
        }
        tWork * work = scan->stack;

        scan->stack = work->next;
        scan->working++;
        pthread_mutex_unlock(&scan->lock);
        scan_folder(scan, work, buffer, &batch);
        free(work);
        pthread_mutex_lock(&scan->lock);
        scan->working--;
    }
    pthread_cond_broadcast(&scan->more);
    pthread_mutex_unlock(&scan->lock);
    free(buffer);
    free(batch.nodes);
    free(batch.names);
    return NULL;
}

// ---- After it -----------------------------------------------------------------------------------------------------

typedef struct {
    uint64_t inode;
    uint32_t node;
    uint32_t root;
} tLinked;

static int by_inode(const void * a, const void * b) {
    const tLinked * x = a, * y = b;

    if (x->root != y->root) {
        return (x->root < y->root) ? -1 : 1;
    }

    if (x->inode != y->inode) {
        return (x->inode < y->inode) ? -1 : 1;
    }
    return (x->node < y->node) ? -1 : (x->node > y->node);
}

// Of the names one file has, the first is the file and the others take no room
static void settle_links(tDsTree * tree, const tScan * scan) {
    uint32_t  count = atomic_load(&tree->nodeCount), n = 0;
    tLinked * all = NULL;

    for (uint32_t i = 0; i < count; i++) {
        n += (tree->nodes[i].flags & DS_LINKED_TWIN) != 0;
    }

    if ((n == 0) || ((all = malloc(n * sizeof(*all))) == NULL)) {
        return;
    }
    n = 0;

    for (uint32_t i = 0; i < count; i++) {
        if ((tree->nodes[i].flags & DS_LINKED_TWIN) != 0) {
            uint32_t root = 0;

            while (scan->devices[root] != scan->devices[tree->nodes[i].root]) {
                root++;
            }
            all[n++] = (tLinked){
                tree->nodes[i].inode, i, root
            };
        }
    }

    qsort(all, n, sizeof(*all), by_inode);

    for (uint32_t i = 0; i < n; i++) {
        if ((i == 0) || (all[i].inode != all[i - 1].inode) || (all[i].root != all[i - 1].root)) {
            tree->nodes[all[i].node].flags &= (uint16_t) ~DS_LINKED_TWIN;
        } else {
            tree->nodes[all[i].node].alloc = 0;
        }
    }

    free(all);
}

// Contents always come after the folder they are in, so once backwards adds everything up
static void add_up(tDsTree * tree) {
    for (uint32_t i = atomic_load(&tree->nodeCount); i-- > 0;) {
        const tDsNode * n = &tree->nodes[i];

        if (n->parent != DS_NONE) {
            tree->nodes[n->parent].size  += n->size;
            tree->nodes[n->parent].alloc += n->alloc;
        }
    }
}

static void find_firm(tDsTree * tree) {
    for (int r = 0; r < tree->rootCount; r++) {
        if (strcmp(tree->roots[r], DATA_VOLUME) != 0) {
            continue;
        }

        for (uint32_t i = 0; i < tree->nodes[r].count; i++) {
            tDsNode *   n = &tree->nodes[tree->nodes[r].first + i];
            char        path[DS_PATH_MAX];
            struct stat st;

            snprintf(path, sizeof(path), "/%s", tree->names + n->name);

            if ((lstat(path, &st) == 0) && (st.st_ino == n->inode)) {
                n->flags |= DS_FIRM;
            }
        }
    }
}

bool ds_tree_scan(tDsTree * tree, const char *const * roots, int count, _Atomic bool * stop) {
    tScan     scan    = {.tree = tree, .lock = PTHREAD_MUTEX_INITIALIZER, .more = PTHREAD_COND_INITIALIZER, .stop = stop};
    pthread_t threads[DS_WORKERS];
    int       started = 0;

    setiopolicy_np(IOPOL_TYPE_VFS_MATERIALIZE_DATALESS_FILES, IOPOL_SCOPE_PROCESS, IOPOL_MATERIALIZE_DATALESS_FILES_OFF);    // notes §5

    for (int i = 0; (i < count) && (tree->rootCount < DS_ROOTS_MAX); i++) {
        struct stat st;

        if (ds_is_backups(roots[i]) || (stat(roots[i], &st) != 0) || ds_is_backups_device(st.st_dev) || !S_ISDIR(st.st_mode) || (strlen(roots[i]) >= sizeof(tree->roots[0]))) {
            continue;
        }
        int         r    = tree->rootCount++;
        size_t      len  = strlen(roots[i]) + 1;
        tWork *     work = malloc(sizeof(*work) + len);

        if (work == NULL) {
            return false;
        }
        snprintf(tree->roots[r], sizeof(tree->roots[r]), "%s", roots[i]);
        memcpy(work->path, roots[i], len);
        memcpy(&tree->names[tree->nameBytes], roots[i], len);
        tree->nodes[r]   = (tDsNode){
            .kind = eDsFolder, .root = (uint8_t)r, .parent = DS_NONE, .name = tree->nameBytes, .inode = st.st_ino
        };
        tree->nameBytes += len;
        work->node       = (uint32_t)r;
        work->next       = scan.stack;
        scan.stack       = work;
        scan.devices[r]  = st.st_dev;
    }

    atomic_store(&tree->nodeCount, (uint32_t)tree->rootCount);

    for (int i = 0; i < DS_WORKERS; i++) {
        started += (pthread_create(&threads[started], NULL, scan_worker, &scan) == 0);
    }

    for (int i = 0; i < started; i++) {
        pthread_join(threads[i], NULL);
    }

    while (scan.stack != NULL) {
        tWork * next = scan.stack->next;

        free(scan.stack);
        scan.stack = next;
    }

    if (atomic_load(stop) || (started == 0) || (tree->rootCount == 0)) {
        return false;
    }
    settle_links(tree, &scan);
    add_up(tree);
    find_firm(tree);
    return true;
}
