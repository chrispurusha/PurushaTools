/*
 * DiskSweep - what applications and work have left behind.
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

// Notes: Docs/code-notes/dsLeft.md

#include <CoreFoundation/CoreFoundation.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "dsLeft.h"
#include "dsPlatform.h"

#define WORTH           (100000ull)         // smaller ones are not listed
#define DAY             (86400ll * 1000000000ll)
#define RECENT_OWNER    (30 * DAY)
#define RECENT_TEMP     (3 * DAY)
#define BUNDLE_DEPTH    (6)
#define WORD_MIN        (4)

typedef struct {
    char * text;                    // entries between newlines, letters and digits only
    size_t used, room;
} tWords;

typedef struct {
    tWords ids;                     // bundle identifiers as they are, in small letters
    tWords names;                   // names of applications and plug-ins, squeezed
    tWords says;                    // all else a bundle says of itself: makers, copyright, what it registers
    tWords launch;                  // the text of what starts at login or boot
    tWords packages;                // installer records
    tWords open;                    // paths of every open file
    bool   openKnown;               // or nothing may go
} tKnown;

// ---- Words ---------------------------------------------------------------------------------------------------------

static void add_words(tWords * w, const char * s, size_t n) {
    if ((w->used + n + 3) > w->room) {
        size_t room = (w->room + n + 1024) * 2;
        char * more = realloc(w->text, room);

        if (more == NULL) {
            return;
        }
        w->text = more;
        w->room = room;
    }

    if (w->used == 0) {
        w->text[w->used++] = '\n';
    }
    memcpy(&w->text[w->used], s, n);
    w->used           += n;
    w->text[w->used++] = '\n';
    w->text[w->used]   = '\0';
}

static void squeeze(const char * s, char * out, size_t len) {
    size_t n = 0;

    for ( ; (*s != '\0') && ((n + 1) < len); s++) {
        if (isalnum((unsigned char)*s) || ((unsigned char)*s >= 0x80)) {
            out[n++] = (char)tolower((unsigned char)*s);
        }
    }

    out[n] = '\0';
}

static void add_squeezed(tWords * w, const char * s) {
    char text[2000];

    squeeze(s, text, sizeof(text));

    if (text[0] != '\0') {
        add_words(w, text, strlen(text));
    }
}

static bool says(const tWords * w, const char * s) {
    return (w->text != NULL) && (s[0] != '\0') && (strstr(w->text, s) != NULL);
}

static bool says_whole(const tWords * w, const char * s) {
    char line[1200];

    snprintf(line, sizeof(line), "\n%s\n", s);
    return (s[0] != '\0') && says(w, line);
}

// ---- What is installed - notes §1 --------------------------------------------------------------------------------------

static void add_value(CFTypeRef value, tWords * into, int depth) {
    char text[2000];

    if ((value == NULL) || (depth > 6)) {
        return;
    }

    if (CFGetTypeID(value) == CFStringGetTypeID()) {
        if (CFStringGetCString(value, text, sizeof(text), kCFStringEncodingUTF8)) {
            add_squeezed(into, text);
        }
    } else if (CFGetTypeID(value) == CFArrayGetTypeID()) {
        for (CFIndex i = 0; i < CFArrayGetCount(value); i++) {
            add_value(CFArrayGetValueAtIndex(value, i), into, depth + 1);
        }
    } else if (CFGetTypeID(value) == CFDictionaryGetTypeID()) {
        CFIndex       n      = CFDictionaryGetCount(value);
        const void ** values = malloc(((size_t)n + 1) * sizeof(*values));

        if (values != NULL) {
            CFDictionaryGetKeysAndValues(value, NULL, values);

            for (CFIndex i = 0; i < n; i++) {
                add_value(values[i], into, depth + 1);
            }
        }
        free(values);
    }
}

static CFDictionaryRef read_plist(const char * path) {
    FILE *            f     = fopen(path, "rb");
    static uint8_t    buffer[512 * 1024];
    CFPropertyListRef plist = NULL;
    size_t            n     = 0;

    if (f != NULL) {
        n = fread(buffer, 1, sizeof(buffer), f);
        fclose(f);
    }

    if ((n > 0) && (n < sizeof(buffer))) {
        CFDataRef data = CFDataCreate(NULL, buffer, (CFIndex)n);

        plist = CFPropertyListCreateWithData(NULL, data, kCFPropertyListImmutable, NULL, NULL);
        CFRelease(data);
    }

    if ((plist != NULL) && (CFGetTypeID(plist) != CFDictionaryGetTypeID())) {
        CFRelease(plist);
        plist = NULL;
    }
    return plist;
}

// What is among application data is only a hint: a program in there may itself be left over - notes §1
static void add_bundle(tKnown * known, const char * path, const char * name, bool hint) {
    char            plist[DS_PATH_MAX], text[1024];
    CFDictionaryRef info;
    const char *    dot   = strrchr(name, '.');
    tWords *        names = hint ? &known->says : &known->names;

    snprintf(text, sizeof(text), "%.*s", (dot != NULL) ? (int)(dot - name) : (int)strlen(name), name);
    add_squeezed(names, text);
    snprintf(plist, sizeof(plist), "%s/Contents/Info.plist", path);
    info = read_plist(plist);

    if (info == NULL) {
        return;
    }
    CFTypeRef       id    = CFDictionaryGetValue(info, kCFBundleIdentifierKey);

    if ((id != NULL) && (CFGetTypeID(id) == CFStringGetTypeID()) && CFStringGetCString(id, text, sizeof(text), kCFStringEncodingUTF8)) {
        for (char * p = text; *p != '\0'; p++) {
            *p = (char)tolower((unsigned char)*p);
        }

        if (!hint) {
            add_words(&known->ids, text, strlen(text));
        }
        add_squeezed(&known->says, text);
    }
    add_value(CFDictionaryGetValue(info, kCFBundleNameKey), names, 0);
    add_value(CFDictionaryGetValue(info, CFSTR("CFBundleDisplayName")), names, 0);
    add_value(CFDictionaryGetValue(info, kCFBundleExecutableKey), names, 0);
    add_value(CFDictionaryGetValue(info, CFSTR("NSHumanReadableCopyright")), &known->says, 0);
    add_value(CFDictionaryGetValue(info, CFSTR("CFBundleGetInfoString")), &known->says, 0);
    add_value(CFDictionaryGetValue(info, CFSTR("AudioComponents")), &known->says, 0);
    CFRelease(info);
}

static bool is_program(const char * name) {
    static const char *const kinds[] = {
        ".app", ".component", ".vst", ".vst3", ".clap", ".aaxplugin", ".appex", ".prefPane", ".plugin", ".bundle", ".driver", ".kext", ".mdimporter", ".qlgenerator"
    };
    const char *             dot     = strrchr(name, '.');

    for (size_t i = 0; (dot != NULL) && (i < (sizeof(kinds) / sizeof(kinds[0]))); i++) {
        if (strcasecmp(dot, kinds[i]) == 0) {
            return true;
        }
    }

    return false;
}

static void find_bundles(tKnown * known, const char * folder, int depth, bool hint, _Atomic bool * stop) {
    DIR *           dir = ((depth > BUNDLE_DEPTH) || ds_is_backups(folder)) ? NULL : opendir(folder);
    struct dirent * entry;

    while ((dir != NULL) && !atomic_load(stop) && ((entry = readdir(dir)) != NULL)) {
        char path[DS_PATH_MAX];

        if ((entry->d_name[0] == '.') || (snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name) >= (int)sizeof(path))) {
            continue;
        }

        if (is_program(entry->d_name) && ((entry->d_type == DT_DIR) || (entry->d_type == DT_LNK))) {
            add_bundle(known, path, entry->d_name, hint);
        } else if (entry->d_type == DT_DIR) {
            if ((depth == 1) && !hint) {
                add_squeezed(&known->says, entry->d_name);        // a maker's own folder among the applications or plug-ins
            }
            find_bundles(known, path, depth + 1, hint, stop);
        }
    }

    if (dir != NULL) {
        closedir(dir);
    }
}

static void find_launched(tKnown * known, const char * folder) {
    DIR *           dir = opendir(folder);
    struct dirent * entry;

    while ((dir != NULL) && ((entry = readdir(dir)) != NULL)) {
        char            path[DS_PATH_MAX];
        CFDictionaryRef plist;

        snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);

        if ((strstr(entry->d_name, ".plist") != NULL) && ((plist = read_plist(path)) != NULL)) {
            add_squeezed(&known->launch, entry->d_name);
            add_value(plist, &known->launch, 0);
            CFRelease(plist);
        }
    }

    if (dir != NULL) {
        closedir(dir);
    }
}

static void find_packages(tKnown * known, const char * folder) {
    DIR *           dir = opendir(folder);
    struct dirent * entry;

    while ((dir != NULL) && ((entry = readdir(dir)) != NULL)) {
        char * dot = strstr(entry->d_name, ".plist");

        if (dot != NULL) {
            *dot = '\0';
            add_words(&known->packages, entry->d_name, strlen(entry->d_name));
        }
    }

    if (dir != NULL) {
        closedir(dir);
    }
}

static void find_open(tKnown * known) {
    char   line[DS_PATH_MAX];
    FILE * p                             = popen("LC_ALL=en_US.UTF-8 /usr/sbin/lsof -n -P -w -Fn 2>/dev/null", "r");

    while ((p != NULL) && (fgets(line, sizeof(line), p) != NULL)) {
        if ((line[0] == 'n') && (line[1] == '/')) {
            add_words(&known->open, &line[1], strcspn(&line[1], "\n"));
        }
    }

    if (p != NULL) {
        pclose(p);
    }
    char   own[PROC_PIDPATHINFO_MAXSIZE] = "";

    // it has to have met this very program, or it saw nothing worth going by
    known->openKnown = (proc_pidpath(getpid(), own, sizeof(own)) > 0) && says_whole(&known->open, own);
}

static void find_known(tKnown * known, const char * home, const char * system, _Atomic bool * stop) {
    static const char *const places[] = {
        "/Applications",            "/System/Applications", "/System/Library/CoreServices", "/Library/Audio/Plug-Ins", "/Library/Application Support",
        "/Library/PreferencePanes", "/Library/Extensions",  "/Library/SystemExtensions",    "/Library/QuickLook",      "/Library/Internet Plug-Ins", "/Library/Printers"
    };
    static const char *const own[]    = {"/Applications", "/Library/Audio/Plug-Ins", "/Library/PreferencePanes", "/Library/Application Support"};
    char                     path[DS_PATH_MAX];

    for (size_t i = 0; i < (sizeof(places) / sizeof(places[0])); i++) {
        snprintf(path, sizeof(path), "%s%s", system, places[i]);
        find_bundles(known, path, 1, strcmp(places[i], "/Library/Application Support") == 0, stop);
    }

    for (size_t i = 0; i < (sizeof(own) / sizeof(own[0])); i++) {
        snprintf(path, sizeof(path), "%s%s", home, own[i]);
        find_bundles(known, path, 1, strcmp(own[i], "/Library/Application Support") == 0, stop);
    }

    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof(path), "%s/Library/%s", (i == 2) ? home : system, (i == 0) ? "LaunchDaemons" : "LaunchAgents");
        find_launched(known, path);
    }

    snprintf(path, sizeof(path), "%s/private/var/db/receipts", system);
    find_packages(known, path);
    find_open(known);
}

// ---- Whose is it - notes §2 -----------------------------------------------------------------------------------------------

// macOS's own, which have no application to be found by
static bool is_macos(const char * name) {
    static const char *const own[] = {
        "accessibility",        "accounts",            "addressbook",    "amsui",            "animoji",              "appplaceholdersyncd", "appstore",            "biome",               "callhistorydb", "callhistorytransactions",
        "cloudkit",             "clouddocs",           "contactsd",      "controlcenter",    "corefollowup",         "coreparsec",          "crashreporter",       "differentialprivacy", "diskimages",    "dmd",                    "dock",
        "duetexpertcenter",     "facetime",            "familycircle",   "familycircled",    "fileprovider",         "gamekit",             "geoservices",         "homeenergyd",         "icdd",          "icloud",                 "icloudmailagent",
        "identityservicesd",    "iconservices",        "imdpersistence", "knowledge",        "locationaccessstored", "mobilesync",          "networkserviceproxy", "ntp",                 "passkit",       "photos",
        "privatecloudcomputed", "script editor",       "siritts",        "stickersd",        "summaryevents",        "syncservices",        "systemsettings",      "tipsd",               "tips",          "transparencyd",
        "videosubscriptionsd",  "translationd",        "wallpaper",      "metadata",         "caches",               "coreaudio",           "proapps",             "install macos",       "macos",         "diagnosticreports",      "cups",
        "cachedelete",          "familycontrolsagent", "ckpatcher",      "chrome apps",      "temporaryitems",       "askpermissiond",      "parsecd",             "desktop pictures",    "obex",          "btserver",
        "osanalytics",          "sharedimagecache",    "sesstorage",     "remotemanagement", "livefs",               "script",              "stocks",              "weather",             "news",          "homekit",                "maps",            "garageband", "logic"
    };
    char                     text[600];

    snprintf(text, sizeof(text), "%s", name);

    for (char * p = text; *p != '\0'; p++) {
        *p = (char)tolower((unsigned char)*p);
    }

    if ((text[0] == '.') || (strstr(text, "apple") != NULL)) {
        return true;
    }

    for (size_t i = 0; i < (sizeof(own) / sizeof(own[0])); i++) {
        if (strcmp(text, own[i]) == 0) {
            return true;
        }
    }

    return false;
}

// "ABCDE12345.group.com.maker.thing.savedState" to "com.maker.thing"
static void bare_id(const char * name, char * out, size_t len) {
    static const char *const ends[] = {".savedstate", ".plist", ".binarycookies"};
    const char *             dot    = strchr(name, '.');
    size_t                   team   = 0;

    while (isupper((unsigned char)name[team]) || isdigit((unsigned char)name[team])) {
        team++;
    }

    if ((team == 10) && (name[10] == '.')) {
        name = dot + 1;
    }

    if (strncmp(name, "group.", 6) == 0) {
        name += 6;
    }
    snprintf(out, len, "%s", name);

    for (char * p = out; *p != '\0'; p++) {
        *p = (char)tolower((unsigned char)*p);
    }

    for (size_t i = 0; i < (sizeof(ends) / sizeof(ends[0])); i++) {
        size_t n = strlen(out), m = strlen(ends[i]);

        if ((n > m) && (strcmp(&out[n - m], ends[i]) == 0)) {
            out[n - m] = '\0';
        }
    }
}

typedef enum {
    eOwned = 0,
    eMaker,
    eNobody,
} tOwner;

static bool maker_known(const tKnown * known, const char * id, const char * name, char * who, size_t len) {
    char word[200];
    int  dots = 0;

    for (const char * p = id; *p != '\0'; p++) {
        dots += *p == '.';
    }

    if (dots >= 2) {                                        // com.maker of com.maker.thing
        const char * second = strchr(strchr(id, '.') + 1, '.');
        char         start[300];

        snprintf(start, sizeof(start), "\n%.*s.", (int)(second - id), id);

        if (says(&known->ids, start)) {
            snprintf(who, len, "%.*s", (int)(second - id), id);
            return true;
        }
    }
    squeeze(name, word, sizeof(word));

    if ((strlen(word) >= WORD_MIN) && (says(&known->names, word) || says(&known->says, word) || says(&known->launch, word))) {
        snprintf(who, len, "%s", name);
        return true;
    }

    // or any longer word of it, so that doubt leaves it here and not among the ownerless
    for (const char * p = (dots >= 2) ? (strchr(id, '.') + 1) : name; *p != '\0';) {
        size_t n = 0;

        while (isalnum((unsigned char)p[n])) {
            n++;
        }

        if ((n > WORD_MIN) && (n < 60)) {
            char part[64];

            snprintf(part, sizeof(part), "%.*s", (int)n, p);
            squeeze(part, word, sizeof(word));

            if (  (strcmp(word, "audio") != 0) && (strcmp(word, "music") != 0) && (strcmp(word, "sound") != 0) && (strcmp(word, "studio") != 0)
               && (strcmp(word, "helper") != 0) && (strcmp(word, "software") != 0) && (strcmp(word, "update") != 0) && (strcmp(word, "support") != 0)
               && (says(&known->names, word) || says(&known->says, word))) {
                snprintf(who, len, "%s", part);
                return true;
            }
        }
        p += n + ((p[n] != '\0') ? 1 : 0);
    }

    return false;
}

static tOwner owner_of(const tKnown * known, const char * name, char * who, size_t len) {
    char id[600], word[600], start[700], app[DS_PATH_MAX];

    bare_id(name, id, sizeof(id));
    squeeze(name, word, sizeof(word));
    snprintf(start, sizeof(start), "\n%s.", id);

    if (says_whole(&known->names, word) || says_whole(&known->ids, id) || (strchr(id, '.') && says(&known->ids, start))) {
        return eOwned;
    }

    for (char * cut = strrchr(id, '.'); (cut != NULL) && (strchr(id, '.') != cut); cut = strrchr(id, '.')) {    // com.maker.app of com.maker.app.helper
        *cut = '\0';

        if (says_whole(&known->ids, id)) {
            return eOwned;
        }
    }

    bare_id(name, id, sizeof(id));

    if ((strchr(id, '.') != NULL) && ds_app_for_id(id, app, sizeof(app)) && !ds_is_backups(app)) {
        return eOwned;
    }
    return maker_known(known, id, name, who, len) ? eMaker : eNobody;
}

// ---- The list ------------------------------------------------------------------------------------------------------------

typedef struct {
    tDsLefts *     lefts;
    int            room;
    const tKnown * known;
    const char *   keep;
    int64_t        now;
    void (*found)(const tDsLeft * item);
} tMaking;

static bool is_open(const tKnown * known, const char * path) {
    char start[1200];

    if (!known->openKnown) {
        return true;
    }
    snprintf(start, sizeof(start), "\n%s/", path);
    return says(&known->open, start) || says_whole(&known->open, path);
}

static int64_t newest(const tDsTree * tree, uint32_t node, int depth) {
    const tDsNode * n    = &tree->nodes[node];
    int64_t         when = n->modified;

    for (uint32_t i = 0; (n->kind == eDsFolder) && (depth < 200) && (i < n->count); i++) {
        int64_t in = newest(tree, n->first + i, depth + 1);

        when = (in > when) ? in : when;
    }

    return when;
}

static void add_item(tMaking * m, const tDsLeft * item) {
    if (m->lefts->count == m->room) {
        int       room = (m->room + 64) * 2;
        tDsLeft * more = realloc(m->lefts->items, (size_t)room * sizeof(*more));

        if (more == NULL) {
            return;
        }
        m->lefts->items = more;
        m->room         = room;
    }
    m->lefts->items[m->lefts->count++] = *item;

    if (m->found != NULL) {
        m->found(item);
    }
}

static const char * package_of(const tKnown * known, const char * name, char * out, size_t len) {
    char word[200], line[400], bare[400];

    squeeze(name, word, sizeof(word));

    if (strlen(word) < WORD_MIN) {
        return NULL;
    }

    for (const char * p = known->packages.text; (p != NULL) && (*p != '\0'); p++) {
        size_t n = strcspn(p, "\n");

        if (n > 0) {
            snprintf(line, sizeof(line), "%.*s", (int)n, p);
            squeeze(line, bare, sizeof(bare));

            if (strstr(bare, word) != NULL) {
                snprintf(out, len, "%s", line);
                return out;
            }
        }
        p += n;

        if (*p == '\0') {
            break;
        }
    }

    return NULL;
}

// A maker's folder is known by what is in it: a folder there with the name of something installed
static bool holds_known(const tKnown * known, const tDsTree * tree, uint32_t node, int depth, char * who, size_t len) {
    const tDsNode * n = &tree->nodes[node];

    for (uint32_t i = 0; (n->kind == eDsFolder) && (i < n->count); i++) {
        const char * name = ds_name(tree, n->first + i);
        const char * dot  = strrchr(name, '.');
        char         bare[300], word[300];

        snprintf(bare, sizeof(bare), "%.*s", (dot != NULL) ? (int)(dot - name) : (int)strlen(name), name);
        squeeze(bare, word, sizeof(word));

        if ((strlen(word) >= WORD_MIN) && says_whole(&known->names, word)) {
            snprintf(who, len, "%s", bare);
            return true;
        }

        if ((depth < 1) && holds_known(known, tree, n->first + i, depth + 1, who, len)) {
            return true;
        }
    }

    return false;
}

static void consider(tMaking * m, const tDsTree * tree, uint32_t node, tDsLeftKind kind) {
    const tDsNode * n    = &tree->nodes[node];
    const char *    name = ds_name(tree, node);
    tDsLeft         item = {.alloc = n->alloc, .kind = kind};
    char            who[300] = "", package[400];
    int64_t         age;
    struct stat     st;
    bool            temp = kind == eDsLeftTemp;

    if ((n->alloc < WORTH) || ((n->flags & (DS_BACKUPS | DS_MOUNT)) != 0) || (n->kind > eDsFolder) || !ds_path(tree, node, item.path, sizeof(item.path))) {
        return;
    }

    if ((m->keep[0] != '\0') && (ds_contains(item.path, m->keep) || ds_contains(m->keep, item.path))) {
        return;                                             // ours
    }

    if (!temp && is_macos(name)) {
        return;
    }
    item.changed = newest(tree, node, 0);
    item.seen    = ds_seen_in_tree(tree, node);
    age          = m->now - item.changed;

    if (kind == eDsLeftNoOwner) {
        tOwner owner = owner_of(m->known, name, who, sizeof(who));

        if (owner == eOwned) {
            return;
        }
        char   word[200];

        squeeze(name, word, sizeof(word));

        if ((owner == eNobody) && holds_known(m->known, tree, node, 0, who, sizeof(who))) {
            item.kind = eDsLeftMaker;
            snprintf(item.why, sizeof(item.why), "It holds data for \"%.100s\", which is installed.", who);
        } else if ((owner == eNobody) && (strlen(word) < WORD_MIN)) {
            item.kind = eDsLeftMaker;
            snprintf(item.why, sizeof(item.why), "No owner was found, but its name is too short to be sure.");
        } else if (owner == eMaker) {
            item.kind = eDsLeftMaker;
            snprintf(item.why, sizeof(item.why), "Something installed mentions \"%s\", so it may still be used.", who);
        } else if (age < RECENT_OWNER) {
            item.kind = eDsLeftMaker;
            snprintf(item.why, sizeof(item.why), "No owner was found, but it changed in the last 30 days, so something uses it.");
        } else {
            bool installed = package_of(m->known, name, package, sizeof(package)) != NULL;

            snprintf(item.why, sizeof(item.why), "No application or plug-in here has this name or ID.%s%.120s", installed ? " Put here by the installer " : "", installed ? package : "");
        }
    } else if (kind == eDsLeftCache) {
        snprintf(item.why, sizeof(item.why), "Made again when it is needed.");
    } else {
        snprintf(item.why, sizeof(item.why), "Temporary, untouched for %lld days.", (long long)(age / DAY));
    }

    if (is_open(m->known, item.path)) {
        item.locked = true;
        snprintf(item.why, sizeof(item.why), "In use: a running program has it open.");
    } else if (temp && (age < RECENT_TEMP)) {
        item.locked = true;
        snprintf(item.why, sizeof(item.why), "Changed in the last 3 days, so it may be in use.");
    } else if ((lstat(item.path, &st) != 0) || ((st.st_uid != getuid()) && (access(item.path, W_OK) != 0)) || (ds_never(item.path) != NULL)) {
        item.locked = true;
        snprintf(&item.why[strlen(item.why)], sizeof(item.why) - strlen(item.why), " Needs an administrator: use Show in Finder.");
    }
    add_item(m, &item);
}

// The work folders Claude Code's sessions leave are one level further in, each with its own age
static void consider_temp(tMaking * m, const tDsTree * tree, uint32_t node, int depth) {
    const tDsNode * n    = &tree->nodes[node];
    const char *    name = ds_name(tree, node);

    if ((n->kind == eDsFolder) && (((depth == 0) && (strncmp(name, "claude-", 7) == 0)) || ((depth == 1) && (strcmp(name, "s") == 0)))) {
        for (uint32_t i = 0; i < n->count; i++) {
            consider_temp(m, tree, n->first + i, depth + 1);
        }

        return;
    }
    consider(m, tree, node, eDsLeftTemp);
}

// Held, but where it came from cannot be read: shown, and left to the user
static void add_lost(tMaking * m, tDsLeft * item) {
    DIR *           dir = opendir(item->held);
    struct dirent * entry;

    while ((dir != NULL) && ((entry = readdir(dir)) != NULL)) {
        if ((strcmp(entry->d_name, ".") != 0) && (strcmp(entry->d_name, "..") != 0) && (strcmp(entry->d_name, "from.txt") != 0)) {
            snprintf(item->path, sizeof(item->path), "%s/%s", item->held, entry->d_name);
            snprintf(item->why, sizeof(item->why), "Held, but the note of where it was cannot be read: use Show in Finder.");
            item->locked = true;
            add_item(m, item);
            break;
        }
    }

    if (dir != NULL) {
        closedir(dir);
    }
}

static void find_held(tMaking * m) {
    DIR *           dir = opendir(m->keep);
    struct dirent * entry;

    while ((dir != NULL) && ((entry = readdir(dir)) != NULL)) {
        tDsLeft item = {.kind = eDsLeftHeld};
        char    note[1200];
        FILE *  f;
        long    when = 0;

        if ((entry->d_name[0] == '.') || (entry->d_type != DT_DIR)) {
            continue;
        }
        snprintf(item.held, sizeof(item.held), "%s/%s", m->keep, entry->d_name);
        snprintf(note, sizeof(note), "%s/from.txt", item.held);
        f = fopen(note, "r");

        if (f == NULL) {
            add_lost(m, &item);
            continue;
        }

        if ((fscanf(f, "%ld %llu ", &when, (unsigned long long *)&item.alloc) == 2) && (fgets(item.path, sizeof(item.path), f) != NULL)) {
            char        in[2400];
            struct stat st;

            item.path[strcspn(item.path, "\n")] = '\0';
            snprintf(in, sizeof(in), "%s/%s", item.held, (strrchr(item.path, '/') != NULL) ? (strrchr(item.path, '/') + 1) : item.path);

            if ((item.path[0] != '/') || (lstat(in, &st) != 0)) {          // stopped before it was moved, or after it went back
                fclose(f);
                continue;
            }
            item.changed                        = (int64_t)when * 1000000000ll;
            snprintf(item.why, sizeof(item.why), "Held since then. If nothing has missed it, it can be deleted.");
            add_item(m, &item);
        } else {
            add_lost(m, &item);
        }
        fclose(f);
    }

    if (dir != NULL) {
        closedir(dir);
    }
}

static int by_kind(const void * a, const void * b) {
    const tDsLeft * x = a, * y = b;

    if (x->kind != y->kind) {
        return (x->kind < y->kind) ? -1 : 1;
    }

    if (x->alloc != y->alloc) {
        return (x->alloc > y->alloc) ? -1 : 1;
    }
    return strcmp(x->path, y->path);
}

void ds_left_free(tDsLefts * lefts) {
    free(lefts->items);
    memset(lefts, 0, sizeof(*lefts));
}

bool ds_left_find(tDsLefts * lefts, const char * home, const char * system, const char * keep, void (*found)(const tDsLeft * item), _Atomic bool * stop) {
    static const struct {
        bool         own;
        const char * folder;
        tDsLeftKind  kind;
    }            places[] = {
        {true, "/Library/Application Support",               eDsLeftNoOwner}, {true,  "/Library/Containers",          eDsLeftNoOwner}, {true,  "/Library/Group Containers",            eDsLeftNoOwner},
        {true, "/Library/Saved Application State",           eDsLeftNoOwner}, {true,  "/Library/HTTPStorages",        eDsLeftNoOwner}, {true,  "/Library/WebKit",                      eDsLeftNoOwner},
        {true, "/Library/Logs",                              eDsLeftNoOwner}, {false, "/Library/Application Support", eDsLeftNoOwner}, {false, "/Library/Logs",                        eDsLeftNoOwner},
        {true, "/Library/Caches",                            eDsLeftCache  }, {false, "/Library/Caches",              eDsLeftCache  }, {true,  "/Library/Developer/Xcode/DerivedData", eDsLeftCache  },
        {true, "/Library/Developer/Xcode/iOS DeviceSupport", eDsLeftCache  }, {false, "/private/tmp",                 eDsLeftTemp   }, {false, "",                                     eDsLeftTemp   }
    };
    enum {PLACES = sizeof(places) / sizeof(places[0])};
    char         paths[PLACES][1024];
    const char * roots[PLACES];
    tDsTree      tree     = {0};
    tKnown       known    = {0};
    tMaking      m        = {.lefts = lefts, .known = &known, .keep = keep, .now = (int64_t)time(NULL) * 1000000000ll, .found = found};
    bool         good     = true;

    ds_left_free(lefts);

    for (int i = 0; i < PLACES; i++) {
        if (places[i].folder[0] != '\0') {
            snprintf(paths[i], sizeof(paths[i]), "%s%s", places[i].own ? home : system, places[i].folder);
        } else {                                                    // this user's own temporary folder
            char   temp[1000] = "";

            if (system[0] == '\0') {
                confstr(_CS_DARWIN_USER_TEMP_DIR, temp, sizeof(temp));
            }
            size_t n          = strlen(temp);

            while ((n > 1) && (temp[n - 1] == '/')) {
                temp[--n] = '\0';
            }
            snprintf(paths[i], sizeof(paths[i]), "%s%s", (strncmp(temp, "/var/", 5) == 0) ? "/private" : "", temp);
        }
        roots[i] = paths[i];
    }

    find_held(&m);
    find_known(&known, home, system, stop);

    for (int i = 0; good && (i < PLACES); i++) {                    // one place at a time, so that each shows as it is done
        good = ds_tree_start(&tree) && !atomic_load(stop);

        if (!good || (access(paths[i], R_OK) != 0) || !ds_tree_scan(&tree, &roots[i], 1, stop)) {
            continue;
        }

        for (uint32_t k = 0; k < tree.nodes[0].count; k++) {
            if (places[i].kind == eDsLeftTemp) {
                consider_temp(&m, &tree, tree.nodes[0].first + k, 0);
            } else {
                consider(&m, &tree, tree.nodes[0].first + k, places[i].kind);
            }
        }
    }

    good = good && !atomic_load(stop);

    if (lefts->count > 1) {
        qsort(lefts->items, (size_t)lefts->count, sizeof(*lefts->items), by_kind);
    }
    ds_tree_free(&tree);
    free(known.ids.text);
    free(known.names.text);
    free(known.says.text);
    free(known.launch.text);
    free(known.packages.text);
    free(known.open.text);
    return good;
}

// ---- Putting aside - notes §3 ------------------------------------------------------------------------------------------------

void ds_left_recheck(tDsLeft * items, int count) {
    tKnown known = {0};

    find_open(&known);

    for (int i = 0; i < count; i++) {
        items[i].locked = items[i].locked || (items[i].ticked && (items[i].kind != eDsLeftHeld) && is_open(&known, items[i].path));
    }

    free(known.open.text);
}

static bool within(const char * folder, const char * path) {
    return (path[0] == '/') && ds_contains(folder, path);
}

// The same question of one thing, asked of the system itself and quick enough for every one - notes §4
static bool open_now(const char * path) {
    int     room  = (proc_listallpids(NULL, 0) + 64) * (int)sizeof(pid_t);
    pid_t * pids  = malloc((size_t)room);
    int     count = (pids != NULL) ? proc_listallpids(pids, room) : 0;
    bool    open  = count <= 0;                 // not known is not safe

    for (int i = 0; !open && (i < count); i++) {
        struct proc_vnodepathinfo folders;
        char                      program[PROC_PIDPATHINFO_MAXSIZE] = "";

        if (proc_pidpath(pids[i], program, sizeof(program)) > 0) {
            open = within(path, program);
        }

        if (!open && (proc_pidinfo(pids[i], PROC_PIDVNODEPATHINFO, 0, &folders, sizeof(folders)) == (int)sizeof(folders))) {
            open = within(path, folders.pvi_cdir.vip_path);
        }
        int                       bytes                             = open ? 0 : proc_pidinfo(pids[i], PROC_PIDLISTFDS, 0, NULL, 0);
        struct proc_fdinfo *      files                             = (bytes > 0) ? malloc((size_t)bytes) : NULL;

        bytes = (files != NULL) ? proc_pidinfo(pids[i], PROC_PIDLISTFDS, 0, files, bytes) : 0;

        for (int k = 0; !open && (k < (bytes / (int)sizeof(*files))); k++) {
            struct vnode_fdinfowithpath file;

            if (  (files[k].proc_fdtype == PROX_FDTYPE_VNODE)
               && (proc_pidfdinfo(pids[i], files[k].proc_fd, PROC_PIDFDVNODEPATHINFO, &file, sizeof(file)) == (int)sizeof(file))) {
                open = within(path, file.pvip.vip_path);
            }
        }

        free(files);
    }

    free(pids);
    return open;
}

static const char * leaf(const char * path) {
    const char * slash = strrchr(path, '/');

    return (slash != NULL) ? (slash + 1) : path;
}

static void write_history(const tDsActing * acting, const char * what, const char * path) {
    FILE *    f   = (acting->history != NULL) ? fopen(acting->history, "a") : NULL;
    time_t    now = time(NULL);
    struct tm local;
    char      when[32];

    if (f != NULL) {
        localtime_r(&now, &local);
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &local);
        fprintf(f, "%s  %s  %s\n", when, what, path);
        fclose(f);
    }
}

static bool hold(const tDsLeft * item, const char * keep, tDsActing * acting, char * heldIn, size_t room, char * why, size_t len) {
    const char * never = ds_never(item->path);
    char         folder[1200], note[1300], to[2400];
    FILE *       f;
    bool         good  = false;

    if (item->locked || (item->kind == eDsLeftHeld) || (never != NULL)) {
        snprintf(why, len, "%s", (never != NULL) ? never : "it is in use");
        return false;
    }

    if ((strpbrk(item->path, "\n\r") != NULL) || (strlen(item->path) > 1000)) {
        snprintf(why, len, "its name could not be written down to put it back");
        return false;
    }
    tDsSeen      seen;

    if (!ds_look(item->path, &seen, why, len)) {
        return false;
    }

    if (!ds_as_seen(&seen, &item->seen)) {
        snprintf(why, len, "it has changed since it was looked at");
        return false;
    }

    if (open_now(item->path)) {
        snprintf(why, len, "a running program has it open");
        return false;
    }
    mkdir(keep, 0700);
    snprintf(folder, sizeof(folder), "%s/XXXXXXXX", keep);

    if (mkdtemp(folder) == NULL) {
        snprintf(why, len, "the holding folder could not be made: %s", strerror(errno));
        return false;
    }
    snprintf(note, sizeof(note), "%s/from.txt", folder);
    snprintf(to, sizeof(to), "%s/%s", folder, leaf(item->path));
    f    = fopen(note, "w");
    good = (f != NULL) && (fprintf(f, "%ld %llu %s\n", (long)time(NULL), (unsigned long long)item->alloc, item->path) > 0);
    good = good && (fflush(f) == 0) && ((fcntl(fileno(f), F_FULLFSYNC) == 0) || (fsync(fileno(f)) == 0));
    good = (f != NULL) && (fclose(f) == 0) && good;                 // written before it moves, so it can always go back

    int in = good ? open(folder, O_RDONLY | O_CLOEXEC) : -1;

    if (in >= 0) {                              // the note's place in its folder, too
        fsync(in);
        close(in);
    }

    if (!good) {
        snprintf(why, len, "where it was could not be written down");
    } else if (renamex_np(item->path, to, RENAME_EXCL) != 0) {
        good = false;
        snprintf(why, len, "%s", (errno == EXDEV) ? "it is on another disk" : ((errno == EACCES) || (errno == EPERM)) ? "macOS does not let this application move it" : strerror(errno));
    }

    if (!good) {
        unlink(note);
        rmdir(folder);
        return false;
    }

    if (open_now(to) && (renamex_np(to, item->path, RENAME_EXCL) == 0)) {       // opened in that very moment
        unlink(note);
        rmdir(folder);
        snprintf(why, len, "a running program has it open");
        return false;
    }
    snprintf(heldIn, room, "%s", folder);
    write_history(acting, "Held  ", item->path);
    return true;
}

bool ds_left_hold(const tDsLeft * item, const char * keep, tDsActing * acting, char * why, size_t len) {
    char folder[1200];

    return hold(item, keep, acting, folder, sizeof(folder), why, len);
}

// The folders it was in may have gone since
static void make_parents(const char * path) {
    char made[1200];

    snprintf(made, sizeof(made), "%s", path);

    for (char * p = strchr(made + 1, '/'); p != NULL; p = strchr(p + 1, '/')) {
        *p = '\0';
        mkdir(made, 0755);
        *p = '/';
    }
}

bool ds_left_put_back(const tDsLeft * item, tDsActing * acting, char * why, size_t len) {
    char from[2400], note[1300];

    snprintf(from, sizeof(from), "%s/%s", item->held, leaf(item->path));
    snprintf(note, sizeof(note), "%s/from.txt", item->held);

    if (item->locked || ds_is_backups(item->path)) {
        snprintf(why, len, "it is not known where it was");
        return false;
    }
    make_parents(item->path);

    if (renamex_np(from, item->path, RENAME_EXCL) != 0) {
        snprintf(why, len, "%s", (errno == EEXIST) ? "there is a new one in its place" : strerror(errno));
        return false;
    }
    unlink(note);
    rmdir(item->held);
    write_history(acting, "Back  ", item->path);
    return true;
}

// notes §3: held first, so that what is deleted is what was checked and nothing new under its name
bool ds_left_delete(const tDsLeft * item, const char * keep, tDsActing * acting, char * why, size_t len) {
    char folder[1200];

    snprintf(folder, sizeof(folder), "%s", item->held);

    if ((item->kind == eDsLeftNoOwner) || (item->kind == eDsLeftMaker)) {
        snprintf(why, len, "it has to be held first");
        return false;
    }

    if ((item->kind != eDsLeftHeld) && !hold(item, keep, acting, folder, sizeof(folder), why, len)) {
        return false;
    }

    if (!ds_contains(keep, folder) || (strcmp(keep, folder) == 0)) {
        snprintf(why, len, "it is not in the holding area");
        return false;
    }
    char inside[2400], note[1300];

    snprintf(inside, sizeof(inside), "%s/%s", folder, leaf(item->path));
    snprintf(note, sizeof(note), "%s/from.txt", folder);

    // the note goes last: whatever is left of it can still be found
    if (item->locked || !ds_act(inside, eDsDelete, NULL, (item->kind == eDsLeftHeld) ? NULL : &item->seen, acting, why, len)) {
        size_t at = strlen(why);

        snprintf(&why[at], len - at, "%s", (item->kind == eDsLeftHeld) ? "" : " - it is now in the holding area");
        return false;
    }
    unlink(note);
    rmdir(folder);
    write_history(acting, "Gone  ", item->path);
    return true;
}
