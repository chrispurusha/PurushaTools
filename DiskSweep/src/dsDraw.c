/*
 * DiskSweep - the window.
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

// Notes: Docs/code-notes/dsDraw.md

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dsClean.h"
#include "dsDraw.h"
#include "dsFine.h"
#include "dsModel.h"
#include "dsPlatform.h"

#include "synthlibDefs.h"
#include "synthlibSimpleWindow.h"
#include "synthlibUpdate.h"
#include "utilsGraphics.h"

#define ZOOM         (1.12)             // points to a unit of the drawing
#define MARGIN       (16.0)
#define BODY_TOP     (76.0)
#define FOOT_H       (30.0)
#define GROUP_H      (34.0)
#define COPY_H       (22.0)
#define PLACE_H      (40.0)
#define ROW_H        (24.0)
#define PAIR_H       (18.0)
#define PANE_HEAD    (62.0)
#define GUTTER       (34.0)
#define PAIRS_MAX    (20000)
#define TICK         (13.0)
#define TEXT         (12.5)
#define SMALL        (11.0)
#define WHEEL        (1.0)

typedef enum {
    eTabSearch = 0,
    eTabDupes,
    eTabLargest,
    eTabClean,
    eTabCount,
} tTab;

typedef enum {
    eHitTab = 0,
    eHitStart,
    eHitStop,
    eHitPlace,
    eHitPlaceOff,
    eHitAddPlace,
    eHitAddFine,
    eHitFineOff,
    eHitSmallest,
    eHitIgnore,
    eHitAccess,
    eHitFolders,
    eHitFiles,
    eHitNames,
    eHitMine,
    eHitSort,
    eHitTickExtras,
    eHitTickGroup,
    eHitUntick,
    eHitRemove,
    eHitMove,
    eHitGroup,
    eHitTickCopy,
    eHitCopy,
    eHitLeft,
    eHitRight,
    eHitPaneNext,
    eHitPaneFinder,
    eHitPaneOpen,
    eHitPaneTick,
    eHitPaneFine,
    eHitUp,
    eHitTickNode,
    eHitNode,
    eHitFinder,
    eHitKind,
    eHitLook,
    eHitTickLeft,
    eHitTickAllLeft,
    eHitUntickLeft,
    eHitHold,
    eHitPurge,
    eHitBack,
    eHitLeftFinder,
} tHitKind;

static const tRgb        kPane           = {0.17, 0.17, 0.19};
static const tRgb        kPicked         = {0.27, 0.33, 0.42};
static const tRgb        kHover          = {0.29, 0.29, 0.32};
static const tRgb        kBar            = {0.30, 0.42, 0.56};
static const tRgb        kBlue           = {0.62, 0.76, 0.95};
static const tRgb        kRed            = {0.95, 0.55, 0.50};

#define FINE_CHOICES    (8)

static const uint64_t    kSmallest[]     = {100000, 1000000, 10000000, 100000000};
static const char *const kSmallestText[] = {"100 KB", "1 MB", "10 MB", "100 MB"};
static const char *const kKeepText[]     = {"Keep the oldest copy", "Keep the newest copy", "Keep the one with the shortest path"};

static tSimpleWindow     gWindow;       // list 0 the rows, list 1 the comparison
static bool              gFontReady;
static tCoord            gMouse;
static double            gW = DS_WINDOW_W / ZOOM, gH = DS_WINDOW_H / ZOOM;
static tTab              gTab;

static uint32_t          gGroup          = DS_NONE;          // the one opened
static uint32_t          gPane[2]        = {DS_NONE, DS_NONE};
static tDsPair *         gPairs;
static uint32_t          gPairCount;
static int               gSeen           = -1;               // the results the two above belong to
static tDsMarked         gMarked;
static bool              gRecount        = true;
static uint32_t          gAsked          = DS_NONE; // what a menu is about

// notes §3: the lists a click or a menu was about; when they have changed since, it is let go
typedef struct {
    int     results, left;
    tDsBusy busy;
} tMoment;

static tMoment           gDrawn, gAskedAt;

static tMoment moment(void) {
    return (tMoment){
        ds_generation(), ds_clean_generation(), ds_busy()
    };
}

static bool is_now(tMoment then) {
    tMoment now = moment();

    return (then.results == now.results) && (then.left == now.left) && (then.busy == now.busy);
}

// ---- Words ---------------------------------------------------------------------------------------------------------

static void date_text(int64_t when, char * out, size_t len) {
    time_t    seconds = (time_t)(when / 1000000000ll);
    struct tm local;

    localtime_r(&seconds, &local);
    strftime(out, len, "%d %b %Y  %H:%M", &local);
}

static void name_text(uint32_t node, char * out, size_t len) {
    if (ds_tree()->nodes[node].parent == DS_NONE) {
        for (int i = 0; i < ds_place_count(); i++) {
            if (strcmp(ds_place(i)->path, ds_name(ds_tree(), node)) == 0) {
                ds_plain_text(ds_place(i)->label, out, len);
                return;
            }
        }
    }
    ds_plain_text(ds_name(ds_tree(), node), out, len);
}

// The end of a path says more than its beginning, so that is what goes
static void path_text(double x, double y, double height, double room, tRgb colour, const char * path) {
    char         shown[DS_PATH_MAX + 4];
    const char * from = path;

    snprintf(shown, sizeof(shown), "%s", path);

    while ((*from != '\0') && (get_text_width(shown, height, eNoCache) > room)) {
        size_t skip = strlen(from) / 12;

        from += (skip > 0) ? skip : 1;
        snprintf(shown, sizeof(shown), "...%s", from);
    }
    simple_text(x, y, height, room + 20.0, colour, shown);
}

// Where a node is, without its own name
static void place_text(uint32_t node, char * out, size_t len) {
    char   path[DS_PATH_MAX];
    char * slash;

    out[0] = '\0';

    if (ds_path(ds_tree(), node, path, sizeof(path))) {
        slash = strrchr(path, '/');

        if ((slash != NULL) && (slash != path)) {
            *slash = '\0';
        }
        ds_plain_text(path, out, len);
    }
}

static void right_text(double right, double y, double height, tRgb colour, const char * s) {
    simple_text(right - get_text_width(s, height, eNoCache), y, height, 1000.0, colour, s);
}

// ---- Parts ---------------------------------------------------------------------------------------------------------

static void rect(double x, double y, double w, double h, tRgb colour) {
    set_rgb_colour(colour);
    render_rectangle(mainArea, (tRectangle){{x, y}, {w, h}});
}

static void hit_area(double x, double y, double w, double h, int kind, int row) {
    if (gWindow.hitCount < SIMPLE_HITS_MAX) {
        gWindow.hits[gWindow.hitCount++] = (tSimpleHit){
            {{
                 x, y
             }, {
                 w, h
             }
            }, kind, row, gWindow.drawing
        };
    }
}

static bool under_pointer(double x, double y, double w, double h) {
    return (gMouse.x >= x) && (gMouse.x < (x + w)) && (gMouse.y >= y) && (gMouse.y < (y + h));
}

static bool idle(void) {
    return ds_busy() == eDsIdle;
}

static void tick_box(double x, double y, bool on, int kind, int row) {
    if (!idle() && (kind != eHitPlace)) {           // nothing is ticked until all is known
        return;
    }
    rect(x, y, TICK, TICK, on ? gSimpleAmber : gSimpleSoft);
    rect(x + 1.0, y + 1.0, TICK - 2.0, TICK - 2.0, on ? gSimpleButtonAmber : (tRgb){0.12, 0.12, 0.14});

    if (on) {
        set_rgb_colour(gSimpleWhite);
        render_line(mainArea, (tCoord){x + 3.0, y + 6.5}, (tCoord){x + 5.5, y + 9.5}, 1.8);
        render_line(mainArea, (tCoord){x + 5.5, y + 9.5}, (tCoord){x + 10.0, y + 3.5}, 1.8);
    }
    hit_area(x - 5.0, y - 4.0, TICK + 10.0, TICK + 8.0, kind, row);
}

static void folder_sign(double x, double y, bool folder) {
    if (folder) {
        rect(x, y + 1.0, 6.0, 3.0, gSimpleAmber);
        rect(x, y + 3.0, 14.0, 9.0, gSimpleAmber);
    } else {
        rect(x + 2.0, y, 10.0, 12.0, gSimpleSoft);
        rect(x + 4.0, y + 3.0, 6.0, 1.0, kPane);
        rect(x + 4.0, y + 5.5, 6.0, 1.0, kPane);
        rect(x + 4.0, y + 8.0, 6.0, 1.0, kPane);
    }
}

static double button(double x, double y, int kind, int row, tRgb colour, const char * label) {
    double w = get_text_width(label, 12.0, eNoCache) + 22.0;

    simple_button(&gWindow, kind, row, x, y, w, colour, label);
    return x + w + 8.0;
}

// Folders or files, as one switch in two halves, with how many of each when that is known
static double mode_switch(double x, double y, bool counted) {
    static const char *const names[2] = {"Folders", "Files"};
    char                     label[48];

    for (int i = 0; i < 2; i++) {
        bool   on = ds_files_mode() == (i == 1);

        snprintf(label, sizeof(label), counted ? "%s  %u" : "%s", names[i], ds_found(i == 1));
        double w  = get_text_width(label, 12.0, eNoCache) + 34.0;

        simple_button(&gWindow, (i == 0) ? eHitFolders : eHitFiles, 0, x, y, w, on ? gSimpleButtonGreen : gSimpleButtonGrey, label);
        x += w + 1.0;
    }

    return x + 14.0;
}

static void set_list(int list, double x, double w, double top, double bottom) {
    gWindow.lists[list].x      = x;
    gWindow.lists[list].w      = w;
    gWindow.lists[list].top    = top;
    gWindow.lists[list].bottom = bottom;
}

static void empty_text(const char * line) {
    simple_text((gW - get_text_width(line, 15.0, eNoCache)) * 0.5, gH * 0.45, 15.0, gW, gSimpleSoft, line);
}

// ---- The comparison ------------------------------------------------------------------------------------------------

static bool is_folder(uint32_t node) {
    return (node != DS_NONE) && (ds_tree()->nodes[node].kind == eDsFolder);
}

static void compare_panes(void) {
    free(gPairs);
    gPairs                  = NULL;
    gPairCount              = 0;
    gWindow.lists[1].scroll = 0.0;

    if (is_folder(gPane[0]) && is_folder(gPane[1])) {
        gPairs = ds_compare(ds_dupes(), ds_tree(), gPane[0], gPane[1], PAIRS_MAX, &gPairCount);
    }
}

static void open_group(uint32_t group) {
    gGroup   = group;
    gPane[0] = (group != DS_NONE) ? ds_group_member(group, 0) : DS_NONE;
    gPane[1] = (group != DS_NONE) ? ds_group_member(group, 1) : DS_NONE;
    compare_panes();
}

static uint32_t place_in_group(uint32_t node) {
    uint32_t other;

    for (uint32_t k = 0; (other = ds_group_member(gGroup, k)) != DS_NONE; k++) {
        if (other == node) {
            return k;
        }
    }

    return 0;
}

static void next_in_pane(int side) {
    uint32_t live = ds_group_live(gGroup), k = place_in_group(gPane[side]);

    do {
        k = (k + 1) % live;
    } while ((live > 2) && (ds_group_member(gGroup, k) == gPane[1 - side]));

    gPane[side] = ds_group_member(gGroup, k);
    compare_panes();
}

static void draw_pane_head(int side, double x, double w, double y) {
    uint32_t        node = gPane[side];
    const tDsNode * n    = &ds_tree()->nodes[node];
    bool            on   = (n->flags & DS_MARK_DUPE) != 0;
    char            text[DS_PATH_MAX], label[64];
    double          at   = x + 8.0;

    render_bar_shaded(mainArea, (tRectangle){{x, y}, {w, PANE_HEAD - 4.0}}, on ? (tRgb){0.36, 0.25, 0.22}
                                                                                                          : gSimpleRow);
    name_text(node, text, sizeof(text));
    simple_text(x + 8.0, y + 5.0, 14.0, w - 16.0, gSimpleWhite, text);
    place_text(node, text, sizeof(text));
    path_text(x + 8.0, y + 22.0, SMALL, w - 16.0, gSimpleSoft, text);

    if (ds_group_live(gGroup) > 2) {
        snprintf(label, sizeof(label), "Copy %u of %u >", place_in_group(node) + 1, ds_group_live(gGroup));
        at = button(at, y + 38.0, eHitPaneNext, side, gSimpleButtonGrey, label);
    }

    if (!ds_node_stays(node)) {
        at = button(at, y + 38.0, eHitPaneTick, side, on ? gSimpleButtonAmber : gSimpleButtonGrey, on ? "Ticked to go" : "Tick this one");
    }
    at = button(at, y + 38.0, eHitPaneFinder, side, gSimpleButtonGrey, "Show in Finder");
    at = button(at, y + 38.0, eHitPaneOpen, side, gSimpleButtonGrey, "Open");

    if (ds_node_fine(node)) {
        simple_text(at + 4.0, y + 41.0, SMALL, x + w - at - 8.0, gSimpleGreen, "fine here");
    } else if (idle()) {
        button(at, y + 38.0, eHitPaneFine, side, gSimpleButtonGrey, "Fine here...");
    }
}

static void draw_pair_side(uint32_t node, double x, double w, double y, int depth, tRgb colour) {
    char            name[1024];
    double          at = x + 6.0 + ((double)((depth < 12) ? depth : 12) * 14.0);

    if (node == DS_NONE) {
        return;
    }
    const tDsNode * n  = &ds_tree()->nodes[node];

    folder_sign(at, y + 3.0, n->kind == eDsFolder);
    name_text(node, name, sizeof(name));
    simple_text(at + 19.0, y + 3.0, SMALL, w - (at - x) - 100.0, colour, name);
    right_text(x + w - 8.0, y + 3.0, SMALL, colour, ds_size(n->size));
}

static void draw_folder_pairs(double left, double right, double w, double bottom, double top) {
    double first, y;

    set_list(1, left, (right + w) - left, top, bottom);
    first = simple_list_begin(&gWindow, 1);
    y     = first;

    for (uint32_t i = 0; i < gPairCount; i++, y += PAIR_H) {
        const tDsPair * p      = &gPairs[i];
        tRgb            colour = gSimpleWhite;
        const char *    sign   = "=";

        if (!simple_list_shows(&gWindow, y, PAIR_H)) {
            continue;
        }

        switch (p->state) {
            case eDsPairSame:
                break;

            case eDsPairRenamed:
                colour = gSimpleAmber;
                break;

            case eDsPairDiffers:
                colour = kRed;
                sign   = "!=";
                break;

            case eDsPairLeftOnly:
                colour = kBlue;
                sign   = "<";
                break;

            case eDsPairRightOnly:
                colour = kBlue;
                sign   = ">";
                break;
        }

        if ((i % 2) == 1) {
            rect(left, y, w, PAIR_H, (tRgb){0.20, 0.20, 0.22});
            rect(right, y, w, PAIR_H, (tRgb){0.20, 0.20, 0.22});
        }
        draw_pair_side(p->left, left, w, y, p->depth, colour);
        draw_pair_side(p->right, right, w, y, p->depth, colour);
        simple_text(left + w + ((GUTTER - get_text_width(sign, 13.0, eNoCache)) * 0.5), y + 2.0, 13.0, GUTTER, colour, sign);
    }

    simple_list_end(&gWindow, y - first);
}

static void draw_fact(const char * what, const char *const values[2], double left, double right, double w, double y, bool paths) {
    bool   same   = strcmp(values[0], values[1]) == 0;
    double x[2]   = {left, right};
    tRgb   colour = same ? gSimpleWhite : gSimpleAmber;

    for (int side = 0; side < 2; side++) {
        simple_text(x[side] + 10.0, y, TEXT, 90.0, gSimpleSoft, what);

        if (paths) {
            path_text(x[side] + 100.0, y, TEXT, w - 112.0, colour, values[side]);
        } else {
            simple_text(x[side] + 100.0, y, TEXT, w - 112.0, colour, values[side]);
        }
    }

    simple_text(left + w + ((GUTTER - get_text_width(same ? "=" : "!=", 13.0, eNoCache)) * 0.5), y, 13.0, GUTTER, colour, same ? "=" : "!=");
}

static void draw_file_facts(double left, double right, double w, double y) {
    static char  text[5][2][DS_PATH_MAX];
    const char * names[5] = {"Name", "Folder", "Size", "On the disk", "Changed"};

    for (int side = 0; side < 2; side++) {
        const tDsNode * n = &ds_tree()->nodes[gPane[side]];

        name_text(gPane[side], text[0][side], DS_PATH_MAX);
        place_text(gPane[side], text[1][side], DS_PATH_MAX);
        snprintf(text[2][side], DS_PATH_MAX, "%s  (%llu bytes)", ds_size(n->size), (unsigned long long)n->size);
        snprintf(text[3][side], DS_PATH_MAX, "%s", ds_size(n->alloc));
        date_text(n->modified, text[4][side], DS_PATH_MAX);
    }

    for (int i = 0; i < 5; i++) {
        draw_fact(names[i], (const char *const[]){text[i][0], text[i][1]}, left, right, w, y + (i * 20.0), i == 1);
    }

    draw_fact("Contents", (const char *const[]){"Identical, every byte", "Identical, every byte"}, left, right, w, y + 100.0, false);
}

static void draw_comparison(double top, double bottom) {
    double w = floor((gW - (2.0 * MARGIN) - 16.0 - GUTTER) * 0.5);
    double left = MARGIN, right = MARGIN + w + GUTTER;

    if ((gGroup == DS_NONE) || (gPane[0] == DS_NONE) || (gPane[1] == DS_NONE)) {
        rect(MARGIN, top, gW - (2.0 * MARGIN), bottom - top, kPane);
        simple_text(MARGIN + 14.0, top + 14.0, 13.0, gW - 60.0, gSimpleSoft, "Click a row above to see two of its copies side by side.");
        return;
    }
    draw_pane_head(0, left, w, top);
    draw_pane_head(1, right, w, top);
    rect(left, top + PANE_HEAD, w, bottom - top - PANE_HEAD, kPane);
    rect(right, top + PANE_HEAD, w, bottom - top - PANE_HEAD, kPane);

    if (is_folder(gPane[0])) {
        draw_folder_pairs(left, right, w, bottom, top + PANE_HEAD);
    } else {
        draw_file_facts(left, right, w, top + PANE_HEAD + 12.0);
    }
}

// ---- The duplicates ------------------------------------------------------------------------------------------------

static void draw_ticked_buttons(double x, double y) {
    char label[96];

    if (!idle()) {
        return;
    }

    if (gRecount) {
        gMarked  = ds_marked(gTab == eTabDupes);
        gRecount = false;
    }

    if (gMarked.count == 0) {
        return;
    }
    x = button(x, y, eHitUntick, 0, gSimpleButtonGrey, "Untick all");
    snprintf(label, sizeof(label), "Move %u to a folder...", gMarked.count);
    x = button(x, y, eHitMove, 0, gSimpleButtonAmber, label);
    snprintf(label, sizeof(label), "Remove %u, %s...", gMarked.count, ds_size(gMarked.alloc));
    button(x, y, eHitRemove, 0, gSimpleButtonRed, label);
}

static void draw_copy(uint32_t group, uint32_t node, double y, double w) {
    const tDsNode * n    = &ds_tree()->nodes[node];
    char            path[DS_PATH_MAX], text[DS_PATH_MAX], date[40];
    double          x    = MARGIN;
    bool            on   = (n->flags & DS_MARK_DUPE) != 0;
    double          room = w - 480.0;

    (void)group;
    rect(x + 22.0, y, w - 22.0, COPY_H - 1.0, under_pointer(x, y, w, COPY_H) ? kHover : (tRgb){0.19, 0.19, 0.21});
    bool            fine = ds_node_fine(node), stays = fine || ds_node_stays(node);

    if (!stays) {
        tick_box(x + 34.0, y + 4.0, on, eHitTickCopy, (int)node);
    }
    text[0] = '\0';

    if (ds_path(ds_tree(), node, path, sizeof(path))) {
        ds_plain_text(path, text, sizeof(text));
    }
    path_text(x + 58.0, y + 4.0, TEXT, room, on ? gSimpleAmber : stays ? gSimpleSoft : gSimpleWhite, text);

    if (stays) {
        right_text(x + w - 262.0, y + 5.0, SMALL, gSimpleGreen, fine ? "duplicates are fine here" : "has a folder where duplicates are fine");
    } else if ((n->flags & DS_SYSTEM) != 0) {
        right_text(x + w - 262.0, y + 5.0, SMALL, kRed, "in a Library, app or hidden folder");
    }
    date_text(n->modified, date, sizeof(date));
    right_text(x + w - 144.0, y + 5.0, SMALL, gSimpleSoft, date);
    simple_button(&gWindow, eHitLeft, (int)node, x + w - 134.0, y + 2.0, 60.0, (gPane[0] == node) ? gSimpleButtonGreen : gSimpleButtonGrey, "Left");
    simple_button(&gWindow, eHitRight, (int)node, x + w - 68.0, y + 2.0, 60.0, (gPane[1] == node) ? gSimpleButtonGreen : gSimpleButtonGrey, "Right");
    hit_area(x + 50.0, y, w - 190.0, COPY_H, eHitCopy, (int)node);
}

static void draw_group(uint32_t group, double y, double w) {
    const tDsGroup * g        = &ds_dupes()->groups[group];
    uint32_t         first = ds_group_member(group, 0), live = ds_group_live(group), ticked = 0, node;
    char             name[1024], line[200];
    double           x        = MARGIN;
    double           right    = x + w - 12.0;
    tRgb             face     = (group == gGroup) ? kPicked : under_pointer(x, y, w, GROUP_H) ? kHover : gSimpleRow;

    if (first == DS_NONE) {                         // all of it went just now
        return;
    }

    for (uint32_t k = 0; (node = ds_group_member(group, k)) != DS_NONE; k++) {
        ticked += (ds_tree()->nodes[node].flags & DS_MARK_DUPE) != 0;
    }

    render_bar_shaded(mainArea, (tRectangle){{x, y}, {w, GROUP_H - 3.0}}, face);
    folder_sign(x + 10.0, y + 9.0, g->folder);
    name_text(first, name, sizeof(name));
    simple_text(x + 34.0, y + 3.0, 13.5, w * 0.33, gSimpleWhite, name);
    uint32_t         fine     = ds_group_fine(group);
    uint64_t         taken, spare;
    char             also[60] = "";

    if (fine > 0) {
        snprintf(also, sizeof(also), ", and %u where that is fine", fine);
    }
    ds_group_room(group, &taken, &spare);
    snprintf(line, sizeof(line), "%u identical %s, %s each%s%s", live - fine, g->folder ? "folders" : "files", ds_size(g->size), also,
             !g->namesDiffer ? "" : g->folder ? "   -   names inside differ" : "   -   different names");
    simple_text(x + 34.0, y + 18.0, SMALL, w * 0.5, g->namesDiffer ? gSimpleAmber : gSimpleSoft, line);

    snprintf(line, sizeof(line), "%s in all", ds_size(taken));
    right_text(right, y + 3.0, 13.5, gSimpleWhite, line);

    if (spare == 0) {
        snprintf(line, sizeof(line), "the copies share the same space");
    } else {
        snprintf(line, sizeof(line), "%s to gain", ds_size(spare));
    }
    right_text(right, y + 18.0, SMALL, (spare == 0) ? gSimpleSoft : gSimpleGreen, line);

    if (group != gGroup) {                      // opened, its copies say where they are
        char where[DS_PATH_MAX];

        place_text(first, where, sizeof(where));
        path_text(x + (w * 0.36), y + 10.0, SMALL, (w * 0.64) - 330.0, gSimpleSoft, where);
    }

    if ((group == gGroup) && idle()) {
        simple_button(&gWindow, eHitTickGroup, (int)group, right - 330.0, y + 7.0, 120.0, gSimpleButtonGrey, "Tick the extras...");
    } else if (ticked > 0) {
        snprintf(line, sizeof(line), "%u ticked", ticked);
        right_text(right - 200.0, y + 9.0, TEXT, gSimpleAmber, line);
    }
    hit_area(x, y, w, GROUP_H - 3.0, eHitGroup, (int)group);
}

static void draw_dupes(void) {
    double   w      = gW - (2.0 * MARGIN) - 16.0;
    double   bottom = gH - FOOT_H;
    double   split  = BODY_TOP + floor((bottom - BODY_TOP) * 0.55);
    double   x = MARGIN, first, y;
    char     line[160];
    uint64_t taken, spare;
    uint32_t node;

    x = mode_switch(x, 46.0, true);
    x = button(x, 46.0, eHitNames, 0, gSimpleButtonGrey, ds_other_names_only() ? "Different names only" : "Any names");
    x = button(x, 46.0, eHitMine, 0, gSimpleButtonGrey, ds_mine_only() ? "My files only" : "System and app files too");
    x = button(x, 46.0, eHitSort, 0, gSimpleButtonGrey, ds_by_spare() ? "Most to gain first" : "Largest on disk first");

    if ((ds_shown_count() > 0) && idle()) {
        x = button(x, 46.0, eHitTickExtras, 0, gSimpleButtonGrey, "Tick all extras...");
    }
    draw_ticked_buttons(x + 12.0, 46.0);

    if ((ds_shown_count() == 0) && !ds_ready()) {
        char found[120];

        snprintf(found, sizeof(found), "Folders are known alike once all their files are read. %u sets of files so far: see Files.", ds_found(true));
        empty_text((ds_busy() == eDsScanning) ? "Files are compared once all are found. Largest shows what there is so far."
                   : ds_files_mode() ? "Comparing: the first will be here soon." : found);
        return;
    }

    if (ds_shown_count() == 0) {
        empty_text((ds_dupes()->groupCount == 0) ? "No duplicates that large were found."
                   : (ds_found(!ds_files_mode()) > 0) ? (ds_files_mode() ? "No files here, but there are duplicate folders: see Folders above."
                                                         : "No folders here, but there are duplicate files: see Files above.")
                   : (ds_fine_hidden() > 0) ? "The only duplicates are where you said they are fine: see the Search page." : "What was found is hidden by the buttons above.");
        return;
    }
    set_list(0, MARGIN, w, BODY_TOP, split - 8.0);
    first = simple_list_begin(&gWindow, 0);
    y     = first;

    for (uint32_t i = 0; i < ds_shown_count(); i++) {
        uint32_t group = ds_shown(i);

        if (simple_list_shows(&gWindow, y, GROUP_H)) {
            draw_group(group, y, w);
        }
        y += GROUP_H;

        for (uint32_t k = 0; (group == gGroup) && ((node = ds_group_member(group, k)) != DS_NONE); k++) {
            if (simple_list_shows(&gWindow, y, COPY_H)) {
                draw_copy(group, node, y, w);
            }
            y += COPY_H;
        }
    }

    simple_list_end(&gWindow, y - first);
    draw_comparison(split, bottom - 4.0);

    ds_shown_totals(&taken, &spare);
    char hidden[60] = "";

    if (ds_fine_hidden() > 0) {
        snprintf(hidden, sizeof(hidden), "   (%u more are fine)", ds_fine_hidden());
    }
    snprintf(line, sizeof(line), "%u %s of duplicates %s %s%s%s", ds_shown_count(), (ds_shown_count() == 1) ? "set" : "sets", (ds_shown_count() == 1) ? "takes" : "take", ds_size(taken), ds_ready() ? "" : " so far", hidden);
    right_text(gW - MARGIN - 8.0, gH - 22.0, TEXT, gSimpleSoft, line);
}

// ---- What takes the most space ---------------------------------------------------------------------------------------

static void draw_node_row(uint32_t node, double y, double w, uint64_t whole, bool inFolder) {
    const tDsNode * n    = &ds_tree()->nodes[node];
    double          x = MARGIN, share = (whole > 0) ? ((double)ds_room(node) / (double)whole) : 0.0;
    double          right = x + w - 10.0, nameRoom = inFolder ? (w - 470.0) : (w * 0.36);
    char            text[DS_PATH_MAX], extra[60];
    bool            on   = (n->flags & DS_MARK_SPACE) != 0;
    bool            root = n->parent == DS_NONE;

    rect(x, y, w, ROW_H - 2.0, under_pointer(x, y, w, ROW_H - 2.0) ? kHover : gSimpleRow);

    if (!root) {
        tick_box(x + 8.0, y + 4.0, on, eHitTickNode, (int)node);
    }
    folder_sign(x + 30.0, y + 5.0, n->kind == eDsFolder);
    name_text(node, text, sizeof(text));
    simple_text(x + 52.0, y + 4.0, TEXT + 0.5, nameRoom, on ? gSimpleAmber : gSimpleWhite, text);
    simple_button(&gWindow, eHitFinder, (int)node, right - 100.0, y + 3.0, 100.0, gSimpleButtonGrey, "Show in Finder");
    right_text(right - 114.0, y + 4.0, TEXT + 0.5, gSimpleWhite, ds_size(ds_room(node)));

    if (inFolder) {
        rect(right - 390.0, y + 6.0, 150.0, 10.0, (tRgb){0.14, 0.14, 0.16});
        rect(right - 390.0, y + 6.0, 150.0 * fmin(share, 1.0), 10.0, kBar);
        snprintf(extra, sizeof(extra), "%.0f%%", share * 100.0);
        right_text(right - 200.0, y + 5.0, SMALL, gSimpleSoft, extra);
    } else {
        place_text(node, text, sizeof(text));
        path_text(x + 62.0 + nameRoom, y + 5.0, SMALL, w - nameRoom - 290.0, gSimpleSoft, text);
    }

    if ((n->flags & (DS_UNREADABLE | DS_MOUNT | DS_IN_CLOUD | DS_BACKUPS)) != 0) {
        right_text(right - 400.0, y + 5.0, SMALL, kRed, ((n->flags & DS_BACKUPS) != 0) ? "Time Machine" : ((n->flags & DS_MOUNT) != 0) ? "another disk" : ((n->flags & DS_IN_CLOUD) != 0) ? "in iCloud" : "not readable");
    }
    hit_area(x + 26.0, y, w - 130.0, ROW_H - 2.0, eHitNode, (int)node);
}

static void draw_rows(uint32_t count, uint32_t (*row)(uint32_t), uint64_t whole, bool inFolder) {
    double w = gW - (2.0 * MARGIN) - 16.0, first, y;

    set_list(0, MARGIN, w, BODY_TOP, gH - FOOT_H - 4.0);
    first = simple_list_begin(&gWindow, 0);
    y     = first;

    for (uint32_t i = 0; i < count; i++, y += ROW_H) {
        if (simple_list_shows(&gWindow, y, ROW_H)) {
            draw_node_row(row(i), y, w, whole, inFolder);
        }
    }

    simple_list_end(&gWindow, y - first);
}

static void draw_folders(void) {
    uint32_t folder = ds_folder();
    uint64_t whole  = 0;
    char     path[DS_PATH_MAX], text[DS_PATH_MAX];
    double   x      = mode_switch(MARGIN, 46.0, false);

    if ((folder != DS_NONE) && ((ds_tree()->nodes[folder].parent != DS_NONE) || (ds_tree()->rootCount > 1))) {
        x = button(x, 46.0, eHitUp, 0, gSimpleButtonGreen, "< Up");
    }

    if (folder == DS_NONE) {
        snprintf(text, sizeof(text), "All places searched");

        for (int i = 0; i < ds_tree()->rootCount; i++) {
            whole += ds_room((uint32_t)i);
        }
    } else {
        whole = ds_room(folder);

        if (ds_tree()->nodes[folder].parent == DS_NONE) {
            name_text(folder, text, sizeof(text));
        } else {
            ds_path(ds_tree(), folder, path, sizeof(path));
            ds_plain_text(path, text, sizeof(text));
        }
    }
    path_text(x + 4.0, 47.0, 13.5, (gW * 0.55) - x, gSimpleWhite, text);
    draw_ticked_buttons(gW * 0.6, 46.0);
    draw_rows(ds_inside_count(), ds_inside_node, whole, true);
    snprintf(text, sizeof(text), "%u in this folder, %s on the disk%s", ds_inside_count(), ds_size(whole), (ds_busy() == eDsScanning) ? " so far" : "");
    right_text(gW - MARGIN - 8.0, gH - 22.0, TEXT, gSimpleSoft, text);
}

static void draw_files(void) {
    double x = button(mode_switch(MARGIN, 46.0, false), 46.0, eHitMine, 0, gSimpleButtonGrey, ds_mine_only() ? "My files only" : "System and app files too");

    draw_ticked_buttons(x + 12.0, 46.0);

    if (ds_largest_count() == 0) {
        empty_text(ds_ready() ? "There are no large files here." : "The first large files will be here soon.");
        return;
    }
    draw_rows(ds_largest_count(), ds_largest, 0, false);
}

// ---- What to search --------------------------------------------------------------------------------------------------

static void draw_places(void) {
    double w = gW - (2.0 * MARGIN) - 16.0, first, y;

    set_list(0, MARGIN, w, BODY_TOP + 26.0, gH - FOOT_H - 110.0);
    simple_text(MARGIN, BODY_TOP, 15.0, w, gSimpleWhite, "Where should it look?");
    first = simple_list_begin(&gWindow, 0);
    y     = first;

    for (int i = 0; i < ds_place_count(); i++, y += PLACE_H) {
        const tDsPlace * p = ds_place(i);
        char             text[1100], line[160];

        if (!simple_list_shows(&gWindow, y, PLACE_H)) {
            continue;
        }
        render_bar_shaded(mainArea, (tRectangle){{MARGIN, y}, {w, PLACE_H - 4.0}}, under_pointer(MARGIN, y, w, PLACE_H - 4.0) ? kHover : gSimpleRow);
        tick_box(MARGIN + 12.0, y + 11.0, p->on, eHitPlace, i);
        ds_plain_text(p->label, text, sizeof(text));
        simple_text(MARGIN + 38.0, y + 4.0, 14.0, w * 0.5, gSimpleWhite, text);
        ds_plain_text((strcmp(p->label, "This Mac") == 0) ? "Everything on the internal disk but macOS itself" : p->path, text, sizeof(text));
        simple_text(MARGIN + 38.0, y + 20.0, SMALL, w * 0.5, gSimpleSoft, text);

        if (p->size > 0) {
            snprintf(line, sizeof(line), "%s of %s used", ds_size(p->used), ds_size(p->size));
            right_text(MARGIN + w - 12.0, y + 4.0, SMALL, gSimpleSoft, line);
            rect(MARGIN + w - 212.0, y + 20.0, 200.0, 8.0, (tRgb){0.14, 0.14, 0.16});
            rect(MARGIN + w - 212.0, y + 20.0, 200.0 * fmin((double)p->used / (double)p->size, 1.0), 8.0, kBar);
        }

        if (p->added) {
            simple_button(&gWindow, eHitPlaceOff, i, MARGIN + w - 112.0, y + 10.0, 100.0, gSimpleButtonGrey, "Take off the list");
        }
        hit_area(MARGIN, y, w, PLACE_H - 4.0, eHitPlace, i);
    }

    if (ds_fine_count() > 0) {
        if (simple_list_shows(&gWindow, y, PLACE_H)) {
            simple_text(MARGIN, y + 10.0, 15.0, w, gSimpleWhite, "Duplicates are fine in");
        }
        y += PLACE_H;
    }

    for (int i = 0; i < ds_fine_count(); i++, y += GROUP_H) {
        char text[DS_PATH_MAX];

        if (!simple_list_shows(&gWindow, y, GROUP_H)) {
            continue;
        }
        render_bar_shaded(mainArea, (tRectangle){{MARGIN, y}, {w, GROUP_H - 3.0}}, gSimpleRow);
        folder_sign(MARGIN + 12.0, y + 9.0, true);
        ds_plain_text(ds_fine(i), text, sizeof(text));
        path_text(MARGIN + 38.0, y + 9.0, TEXT, w - 180.0, gSimpleWhite, text);

        if (idle()) {
            simple_button(&gWindow, eHitFineOff, i, MARGIN + w - 112.0, y + 6.0, 100.0, gSimpleButtonGrey, "Take off the list");
        }
    }

    simple_list_end(&gWindow, y - first);
}

static void draw_search(void) {
    double       y        = gH - FOOT_H - 98.0;
    const char * smallest = kSmallestText[1];
    char         line[80];
    double       x;

    for (size_t i = 0; i < (sizeof(kSmallest) / sizeof(kSmallest[0])); i++) {
        smallest = (ds_smallest() == kSmallest[i]) ? kSmallestText[i] : smallest;
    }

    draw_places();
    x = button(MARGIN, y, eHitAddPlace, 0, gSimpleButtonGrey, "Add a folder to search...");
    x = button(x, y, eHitAddFine, 0, gSimpleButtonGrey, "Add a folder where duplicates are fine...");
    snprintf(line, sizeof(line), "Duplicates of %s or more  v", smallest);
    x = button(MARGIN, y + 28.0, eHitSmallest, 0, gSimpleButtonGrey, line);
    button(x, y + 28.0, eHitIgnore, 0, gSimpleButtonGrey, ds_ignoring() ? "Ignores .DS_Store and other macOS files" : "Counts .DS_Store and other macOS files");

    if (!idle()) {
        simple_text(MARGIN, y + 62.0, TEXT, gW - 40.0, gSimpleGreen, "Working: what is found so far is under Largest and Duplicates.");
        return;
    }

    if (!ds_disks_known()) {
        simple_text(x + 6.0, y + 2.0, SMALL, gW - x - 20.0, gSimpleAmber, "macOS has not said which disks are Time Machine's, so other disks are left out for now. Asking again...");
    }
    x = button(MARGIN, y + 60.0, eHitStart, 0, gSimpleButtonGreen, ds_ready() ? "Search again" : "Search");
    simple_text(x + 6.0, y + 62.0, SMALL, gW - x - 30.0, gSimpleSoft, "Searching changes nothing. Files kept only in iCloud are never downloaded.");
}

// ---- What is left over -------------------------------------------------------------------------------------------------

static void draw_left(uint32_t index, double y, double w) {
    const tDsLeft * l      = ds_clean_item(index);
    double          x = MARGIN, right = x + w - 10.0;
    char            text[DS_PATH_MAX], date[40];
    tRgb            colour = l->locked ? gSimpleSoft : l->ticked ? gSimpleAmber : gSimpleWhite;

    render_bar_shaded(mainArea, (tRectangle){{x, y}, {w, GROUP_H - 3.0}}, (under_pointer(x, y, w, GROUP_H) && !l->locked) ? kHover : gSimpleRow);

    if (l->locked) {
        simple_text(x + 10.0, y + 10.0, 9.0, 40.0, kRed, "locked");
    } else {
        tick_box(x + 14.0, y + 9.0, l->ticked, eHitTickLeft, (int)index);
    }
    hit_area(x, y, w - 120.0, GROUP_H - 3.0, eHitTickLeft, (int)index);
    ds_plain_text(l->path, text, sizeof(text));
    path_text(x + 46.0, y + 3.0, TEXT + 0.5, w - 420.0, colour, text);
    ds_plain_text(l->why, text, sizeof(text));
    simple_text(x + 46.0, y + 18.0, SMALL, w - 420.0, gSimpleSoft, text);
    date_text(l->changed, date, sizeof(date));
    right_text(right - 210.0, y + 9.0, SMALL, gSimpleSoft, date);
    right_text(right - 114.0, y + 8.0, TEXT + 0.5, colour, ds_size(l->alloc));
    simple_button(&gWindow, eHitLeftFinder, (int)index, right - 100.0, y + 7.0, 100.0, gSimpleButtonGrey, "Show in Finder");
}

static void draw_clean_buttons(double x, double y) {
    tDsLeftKind kind = ds_clean_kind();
    uint64_t    alloc;
    uint32_t    n    = ds_clean_ticked(&alloc);
    char        label[96];

    if (!idle()) {
        return;
    }
    x = button(x, y, eHitLook, 0, ds_clean_looked() ? gSimpleButtonGrey : gSimpleButtonGreen, ds_clean_looked() ? "Look again" : "Look");

    if (ds_clean_count() > 0) {
        x = button(x, y, eHitTickAllLeft, 0, gSimpleButtonGrey, "Tick all");
    }

    if (n == 0) {
        return;
    }
    x = button(x, y, eHitUntickLeft, 0, gSimpleButtonGrey, "Untick all") + 12.0;

    if (kind == eDsLeftHeld) {
        snprintf(label, sizeof(label), "Put %u back", n);
        x = button(x, y, eHitBack, 0, gSimpleButtonGreen, label);
    } else {
        snprintf(label, sizeof(label), "Hold %u, %s...", n, ds_size(alloc));
        x = button(x, y, eHitHold, 0, gSimpleButtonAmber, label);
    }

    if ((kind != eDsLeftNoOwner) && (kind != eDsLeftMaker)) {
        snprintf(label, sizeof(label), "Delete %u, %s...", n, ds_size(alloc));
        button(x, y, eHitPurge, 0, gSimpleButtonRed, label);
    }
}

static void draw_clean(void) {
    static const char *const names[eDsLeftKinds] = {"No owner found", "May be in use", "Caches", "Temporary", "Holding area"};
    static const char *const said[eDsLeftKinds]  = {
        "Data of applications that seem to be gone. Nothing here is certain: hold it first, and see that nothing misses it.",
        "Something installed is of the same maker or name. Leave these unless you know them.",
        "Made again when needed. The application may be slower the first time, or download it again.",
        "Work left in the temporary folders. Anything open, or changed in the last 3 days, is locked.",
        "Put aside by you. It keeps its room until you delete it, and can be put back where it was.",
    };
    double                   w = gW - (2.0 * MARGIN) - 16.0, x = MARGIN, first, y;
    uint32_t                 count;
    uint64_t                 alloc;
    char                     label[96];

    for (int i = 0; i < eDsLeftKinds; i++) {
        bool   on    = ds_clean_kind() == (tDsLeftKind)i;

        ds_clean_kind_totals((tDsLeftKind)i, &count, &alloc);
        snprintf(label, sizeof(label), (count > 0) ? "%s  %u" : "%s", names[i], count);
        double width = get_text_width(label, 12.0, eNoCache) + 28.0;

        simple_button(&gWindow, eHitKind, i, x, 46.0, width, on ? gSimpleButtonGreen : gSimpleButtonGrey, label);
        x += width + 1.0;
    }

    draw_clean_buttons(MARGIN, 70.0);
    simple_text(MARGIN, 94.0, SMALL, w, gSimpleSoft, said[ds_clean_kind()]);
    ds_clean_kind_totals(ds_clean_kind(), &count, &alloc);

    if (ds_clean_count() == 0) {
        empty_text((ds_busy() == eDsLooking) ? "Looking..." : !ds_clean_looked() ? "Press Look to find what applications and work have left behind." : "Nothing here.");
        return;
    }
    set_list(0, MARGIN, w, 112.0, gH - FOOT_H - 4.0);
    first = simple_list_begin(&gWindow, 0);
    y     = first;

    for (uint32_t i = 0; i < ds_clean_count(); i++, y += GROUP_H) {
        if (simple_list_shows(&gWindow, y, GROUP_H)) {
            draw_left(i, y, w);
        }
    }

    simple_list_end(&gWindow, y - first);
    snprintf(label, sizeof(label), "%u here, %s on the disk", count, ds_size(alloc));
    right_text(gW - MARGIN - 8.0, gH - 22.0, TEXT, gSimpleSoft, label);
}

// ---- The frame -------------------------------------------------------------------------------------------------------

static void draw_header(void) {
    static const char *const names[eTabCount] = {"Search", "Duplicates", "Largest", "Clean up"};
    double                   x                = MARGIN;

    rect(0.0, 0.0, gW, 38.0, (tRgb){0.15, 0.15, 0.17});

    for (int i = 0; i < eTabCount; i++) {
        bool   there = (i == eTabSearch) || (i == eTabClean) || ds_showing();
        char   name[40];

        snprintf(name, sizeof(name), "%s", names[i]);

        if ((i == eTabDupes) && !ds_ready() && ds_showing() && ((ds_found(false) + ds_found(true)) > 0)) {
            snprintf(name, sizeof(name), "%s  %u", names[i], ds_found(false) + ds_found(true));
        }
        double w     = get_text_width(name, 14.0, eNoCache) + 26.0;

        if (gTab == (tTab)i) {
            rect(x, 8.0, w, 30.0, (tRgb)RGB_BACKGROUND_GREY);
            rect(x, 8.0, w, 2.0, gSimpleAmber);
        }
        simple_text(x + 13.0, 16.0, 14.0, w, !there ? (tRgb){0.42, 0.42, 0.45}
                                                                               : (gTab == (tTab)i) ? gSimpleWhite : gSimpleSoft, name);

        if (there) {
            hit_area(x, 6.0, w, 32.0, eHitTab, i);
        }
        x += w + 4.0;
    }
}

static void draw_footer(void) {
    bool         bad;
    const char * message = ds_message(&bad);
    uint32_t     hidden  = ds_ready() ? atomic_load(&ds_tree()->unreadable) : 0;
    char         line[120];
    double       x       = MARGIN;

    if (!idle()) {                                  // what it is doing, in place of the last thing said
        char doing[200];

        ds_progress_text(doing, sizeof(doing));
        x = button(x, gH - 23.0, eHitStop, 0, gSimpleButtonGrey, "Stop");
        simple_text(x, gH - 22.0, TEXT, (gW * 0.65) - x, gSimpleGreen, doing);
        return;
    }

    if ((hidden > 0) && (message[0] != '\0') && ((gTab == eTabSearch) || (gTab == eTabLargest))) {
        snprintf(line, sizeof(line), "%u folders are closed to it - Full Disk Access...", hidden);
        x = button(x, gH - 23.0, eHitAccess, 0, gSimpleButtonAmber, line);
    }
    simple_text(x, gH - 22.0, TEXT, (gW * 0.6) - x, bad ? gSimpleAmber : gSimpleSoft, message);
}

// What is compared, and can be ticked there, is always in the list
static bool is_listed(uint32_t group) {
    for (uint32_t i = 0; i < ds_shown_count(); i++) {
        if (ds_shown(i) == group) {
            return true;
        }
    }

    return false;
}

static void take_new_results(void) {
    static bool wasReady;

    if (gSeen == ds_generation()) {
        return;
    }
    gSeen    = ds_generation();
    gRecount = true;

    if (!ds_ready()) {                              // still finding them: a row that is open stays so
        wasReady = false;

        if ((ds_busy() != eDsReading) || !ds_files_mode()) {
            open_group(DS_NONE);
        }
        return;
    }

    if (!wasReady && (gGroup != DS_NONE)) {         // the same files, now in the whole list
        gGroup = ds_group_of(gPane[0]);
    }
    wasReady = true;
    open_group(is_listed(gGroup) ? gGroup : DS_NONE);
}

static void draw_frame(void * user, int pixelWidth, int pixelHeight) {
    double units = ds_window_scale() * ZOOM;

    (void)user;
    gW                   = (double)pixelWidth / units;
    gH                   = (double)pixelHeight / units;
    gDsPanel.canvasWidth = gW;

    if (!simple_window_begin(&gWindow, pixelWidth, pixelHeight, gW)) {
        return;
    }

    if (gFontReady) {
        take_new_results();
        gDrawn = moment();
        gTab   = (ds_showing() || (gTab == eTabClean)) ? gTab : eTabSearch;
        draw_header();

        switch (gTab) {
            case eTabDupes:
                draw_dupes();
                break;

            case eTabLargest:

                if (ds_files_mode()) {
                    draw_files();
                } else {
                    draw_folders();
                }
                break;

            case eTabClean:
                draw_clean();
                break;

            default:
                draw_search();
                break;
        }
        draw_footer();
    }
    simple_window_end();
}

// ---- Asking first - notes §2 -------------------------------------------------------------------------------------------

static bool ticks_are_dupes(void) {
    return gTab == eTabDupes;
}

static void marked_words(char * out, size_t len) {
    static char paths[1500];
    tDsMarked   m           = ds_marked(ticks_are_dupes());
    char        system[400] = "";

    ds_marked_paths(ticks_are_dupes(), paths, sizeof(paths));

    if (m.system > 0) {
        snprintf(system, sizeof(system), "\n\nCareful: %u of them %s where macOS or your applications keep their own files.", m.system, (m.system == 1) ? "is" : "are");
    }

    if (m.cloud > 0) {
        size_t at = strlen(system);

        snprintf(&system[at], sizeof(system) - at, "\n\n%u of them %s in iCloud Drive or another cloud folder, and will go from there and from your other devices too.", m.cloud, (m.cloud == 1) ? "is" : "are");
    }
    snprintf(out, len, "%u %s, %s on the disk.%s%s\n\n%s", m.count, (m.count == 1) ? "item" : "items", ds_size(m.alloc),
             ticks_are_dupes() ? " Each is compared again, byte for byte, with a copy that stays, and is left alone if they differ." : "", system, paths);
}

static void delete_answered(int choice) {
    if (choice == 1) {
        ds_act_on_marked(ticks_are_dupes(), eDsDelete, NULL);
    }
}

static void remove_answered(int choice) {
    static char text[2400], line[2800];

    if (choice == 0) {
        ds_act_on_marked(ticks_are_dupes(), eDsToTrash, NULL);
    } else if (choice == 2) {
        marked_words(text, sizeof(text));
        snprintf(line, sizeof(line), "This cannot be undone. %s", text);
        synthlib_update_native_dialog("Delete them for good?", line, "Cancel", "Delete Now", NULL, delete_answered);
    }
}

static void purge_answered(int choice) {
    if (choice == 1) {
        ds_clean_do(eDsTidyDelete);
    }
}

static void hold_answered(int choice) {
    if (choice == 0) {
        ds_clean_do(eDsTidyHold);
    }
}

static void ask_clean(tDsTidy what) {
    uint64_t    alloc;
    uint32_t    n = ds_clean_ticked(&alloc);
    static char line[2400], paths[1500];

    if (!idle() || (n == 0)) {
        return;
    }
    ds_clean_paths(paths, sizeof(paths));

    if (what == eDsTidyHold) {
        snprintf(line, sizeof(line), "%u %s, %s.\n\nThey go to DiskSweep's holding area, where they keep their room and can be put back. Quit the applications they may belong to first.\n\n%s",
                 n, (n == 1) ? "item" : "items", ds_size(alloc), paths);
        synthlib_update_native_dialog("Put what is ticked in the holding area?", line, "Hold", "Cancel", NULL, hold_answered);
    } else {
        snprintf(line, sizeof(line), "%u %s, %s. This cannot be undone.\n\nAnything that is open now, or has changed since the list was made, is left alone.\n\n%s",
                 n, (n == 1) ? "item" : "items", ds_size(alloc), paths);
        synthlib_update_native_dialog("Delete what is ticked for good?", line, "Cancel", "Delete Now", NULL, purge_answered);
    }
}

void ds_ask_remove(void) {
    static char text[2400], line[2800];

    if (gTab == eTabClean) {
        ask_clean(((ds_clean_kind() == eDsLeftNoOwner) || (ds_clean_kind() == eDsLeftMaker)) ? eDsTidyHold : eDsTidyDelete);
        return;
    }

    if ((ds_busy() != eDsIdle) || !ds_ready() || (gTab == eTabSearch) || (ds_marked(ticks_are_dupes()).count == 0)) {
        return;
    }
    marked_words(text, sizeof(text));
    snprintf(line, sizeof(line), "%s\n\nThe Trash keeps them, and their room, until you empty it.", text);
    synthlib_update_native_dialog("Remove what is ticked?", line, "Move to Trash", "Cancel", "Delete Now...", remove_answered);
}

static char gMoveTo[DS_PATH_MAX];

static void move_answered(int choice) {
    if (choice == 0) {
        ds_act_on_marked(ticks_are_dupes(), eDsMove, gMoveTo);
    }
}

static void folder_chosen(const char * path) {
    static char text[2400], line[DS_PATH_MAX + 2800];

    snprintf(gMoveTo, sizeof(gMoveTo), "%s", path);
    marked_words(text, sizeof(text));
    snprintf(line, sizeof(line), "To %s\n\n%s", path, text);
    synthlib_update_native_dialog("Move what is ticked?", line, "Move", "Cancel", NULL, move_answered);
}

void ds_ask_move(void) {
    if ((ds_busy() == eDsIdle) && ds_ready() && ((gTab == eTabDupes) || (gTab == eTabLargest)) && (ds_marked(ticks_are_dupes()).count > 0)) {
        ds_choose_folder("Where should what is ticked go?", "Choose", folder_chosen);
    }
}

void ds_untick(void) {
    if (gTab == eTabClean) {
        ds_clean_tick_all(false);
    } else if ((ds_busy() == eDsIdle) && ds_ready() && (gTab != eTabSearch)) {
        ds_unmark_all(ticks_are_dupes());
        gRecount = true;
    }
}

// ---- The pointer -------------------------------------------------------------------------------------------------------

static void smallest_chosen(int item) {
    ds_set_smallest(kSmallest[item]);
}

static void extras_chosen(int item) {
    if (is_now(gAskedAt) && (ds_busy() == eDsIdle) && ds_ready()) {
        ds_mark_extras((tDsKeep)item, gAsked);
        gRecount = true;
    }
}

static void with_path(uint32_t node, void (*what)(const char * path)) {
    char path[DS_PATH_MAX];

    if ((node != DS_NONE) && ds_path(ds_tree(), node, path, sizeof(path))) {
        what(path);
    }
}

static void row_chosen(int item) {
    static void( *const what[])(const char *) = {
        ds_show_in_finder, ds_open, ds_copy_text
    };

    if (is_now(gAskedAt) && (ds_busy() == eDsIdle) && ds_ready() && (item < 3)) {
        with_path(gAsked, what[item]);
    }
}

// The folder a copy is in, or one of those above it, up to its disk or home folder
static char gFinePaths[FINE_CHOICES][DS_PATH_MAX];

static void fine_chosen(int item) {
    if (is_now(gAskedAt) && (ds_busy() == eDsIdle)) {
        ds_fine_folder_add(gFinePaths[item]);
        gRecount = true;
    }
}

static void ask_fine(const char * path) {
    static char  text[FINE_CHOICES][DS_PATH_MAX + 32];
    const char * items[FINE_CHOICES];
    char         at[DS_PATH_MAX], shown[DS_PATH_MAX];
    int          count = 0;

    snprintf(at, sizeof(at), "%s", path);

    if (!ds_dupes()->groups[gGroup].folder) {
        *strrchr(at, '/') = '\0';
    }

    for (char * slash; (count < FINE_CHOICES) && ((slash = strrchr(at, '/')) != NULL) && (slash != at); *slash = '\0') {
        const char * home = getenv("HOME");

        if (((home != NULL) && (strcmp(at, home) == 0)) || (strcmp(at, "/Volumes") == 0)) {
            break;
        }
        snprintf(gFinePaths[count], sizeof(gFinePaths[0]), "%s", at);
        ds_plain_text(at, shown, sizeof(shown));
        snprintf(text[count], sizeof(text[0]), "Duplicates are fine in %s", shown);
        items[count] = text[count];
        count++;
    }

    if (count > 0) {
        gAskedAt = moment();
        ds_popup_menu(items, count, -1, fine_chosen);
    }
}

static void look_for_left(void) {
    gWindow.lists[0].scroll = 0.0;
    ds_clean_look();
}

static void press_clean(const tSimpleHit * hit) {
    switch ((tHitKind)hit->kind) {
        case eHitKind:
            gWindow.lists[0].scroll = 0.0;
            ds_clean_set_kind((tDsLeftKind)hit->row);
            break;

        case eHitLook:
            look_for_left();
            break;

        case eHitTickLeft:
            ds_clean_toggle((uint32_t)hit->row);
            break;

        case eHitTickAllLeft:
        case eHitUntickLeft:
            ds_clean_tick_all(hit->kind == eHitTickAllLeft);
            break;

        case eHitHold:
            ask_clean(eDsTidyHold);
            break;

        case eHitPurge:
            ask_clean(eDsTidyDelete);
            break;

        case eHitBack:
            ds_clean_do(eDsTidyBack);
            break;

        case eHitLeftFinder:
        {
            const tDsLeft * l = ds_clean_item((uint32_t)hit->row);

            ds_show_in_finder((l->kind == eDsLeftHeld) ? l->held : l->path);
            break;
        }

        default:
            break;
    }
}

static void press_place(const tSimpleHit * hit) {
    switch ((tHitKind)hit->kind) {
        case eHitPlace:
            ds_place_toggle(hit->row);
            break;

        case eHitPlaceOff:
            ds_place_remove(hit->row);
            break;

        case eHitAddPlace:
            ds_choose_folder("Which folder should be searched?", "Add", ds_place_add);
            break;

        case eHitAddFine:
            ds_choose_folder("In which folder are duplicates fine?", "Add", ds_fine_folder_add);
            break;

        case eHitFineOff:
            ds_fine_folder_remove(hit->row);
            break;

        case eHitSmallest:
            ds_popup_menu(kSmallestText, 4, -1, smallest_chosen);
            break;

        case eHitIgnore:
            ds_set_ignoring(!ds_ignoring());
            break;

        case eHitStart:
            open_group(DS_NONE);
            gWindow.lists[0].scroll = 0.0;
            ds_start();
            gTab                    = ds_showing() ? eTabLargest : gTab;        // where what is found shows first
            break;

        case eHitStop:
            ds_stop();
            break;

        case eHitAccess:
            ds_open_privacy_settings();
            break;

        default:
            break;
    }
}

static void press_dupes(const tSimpleHit * hit) {
    uint32_t node = (uint32_t)hit->row;

    switch ((tHitKind)hit->kind) {
        case eHitSort:
            gWindow.lists[0].scroll = 0.0;
            ds_set_by_spare(!ds_by_spare());
            break;

        case eHitTickExtras:
        case eHitTickGroup:
            gAsked                  = (hit->kind == eHitTickGroup) ? node : DS_NONE;
            gAskedAt                = moment();
            ds_popup_menu(kKeepText, eDsKeepCount, -1, extras_chosen);
            break;

        case eHitGroup:
            open_group((gGroup == node) ? DS_NONE : node);
            break;

        case eHitTickCopy:
        case eHitCopy:
            ds_mark_dupe(gGroup, node);
            gRecount                = true;
            break;

        case eHitLeft:
        case eHitRight:
        {
            int side = (hit->kind == eHitLeft) ? 0 : 1;

            if (gPane[1 - side] == node) {          // they change places
                gPane[1 - side] = gPane[side];
            }
            gPane[side] = node;
            compare_panes();
            break;
        }

        case eHitPaneNext:
            next_in_pane(hit->row);
            break;

        case eHitPaneTick:
            ds_mark_dupe(gGroup, gPane[hit->row]);
            gRecount = true;
            break;

        case eHitPaneFine:
            with_path(gPane[hit->row], ask_fine);
            break;

        case eHitPaneFinder:
            with_path(gPane[hit->row], ds_show_in_finder);
            break;

        case eHitPaneOpen:
            with_path(gPane[hit->row], ds_open);
            break;

        default:
            break;
    }
}

static void press_hit(const tSimpleHit * hit) {
    uint32_t node = (uint32_t)hit->row;

    switch ((tHitKind)hit->kind) {
        case eHitTab:
            gTab                    = (tTab)hit->row;
            gWindow.lists[0].scroll = 0.0;
            gRecount                = true;

            if ((gTab == eTabClean) && !ds_clean_looked()) {
                look_for_left();
            }
            break;

        case eHitFolders:
        case eHitFiles:
            gWindow.lists[0].scroll = 0.0;
            ds_set_files_mode(hit->kind == eHitFiles);
            break;

        case eHitNames:
            gWindow.lists[0].scroll = 0.0;
            ds_set_other_names_only(!ds_other_names_only());
            break;

        case eHitMine:
            gWindow.lists[0].scroll = 0.0;
            ds_set_mine_only(!ds_mine_only());
            break;

        case eHitUntick:
            ds_untick();
            break;

        case eHitRemove:
            ds_ask_remove();
            break;

        case eHitMove:
            ds_ask_move();
            break;

        case eHitUp:
            gWindow.lists[0].scroll = 0.0;
            ds_enter(ds_tree()->nodes[ds_folder()].parent);
            break;

        case eHitTickNode:
            ds_mark_space(node);
            gRecount                = true;
            break;

        case eHitNode:

            if (is_folder(node)) {
                gWindow.lists[0].scroll = 0.0;
                ds_enter(node);
            } else if (idle()) {
                ds_mark_space(node);
                gRecount = true;
            }
            break;

        case eHitFinder:
            with_path(node, ds_show_in_finder);
            break;

        default:
            press_place(hit);
            press_dupes(hit);
            press_clean(hit);
            break;
    }
}

// notes §1: looking about goes on while it works; changing anything does not
static bool may_press(int kind) {
    switch ((tHitKind)kind) {
        case eHitStop:
            return !idle();

        case eHitTab:
        case eHitFinder:
        case eHitKind:
        case eHitLeftFinder:
            return true;

        case eHitFolders:
        case eHitFiles:
        case eHitNames:
        case eHitMine:
        case eHitSort:
        case eHitGroup:
        case eHitLeft:
        case eHitRight:
        case eHitPaneNext:
        case eHitPaneFinder:
        case eHitPaneOpen:
        case eHitUp:
        case eHitNode:
            return ds_busy() != eDsActing;

        default:
            return idle();
    }
}

static bool draw_press(void * user, double x, double y) {
    (void)user;

    if (simple_window_press_bar(&gWindow, x, y)) {
        return true;
    }
    const tSimpleHit * hit = simple_window_hit(&gWindow, x, y);

    if ((hit != NULL) && may_press(hit->kind) && ((hit->kind == eHitStop) || is_now(gDrawn))) {
        tSimpleHit pressed = *hit;

        press_hit(&pressed);
    }
    return false;
}

static bool draw_context(void * user, double x, double y) {
    static const char *const items[] = {"Show in Finder", "Open", "Copy its path"};
    const tSimpleHit *       hit     = simple_window_hit(&gWindow, x, y);

    (void)user;

    if ((ds_busy() != eDsIdle) || (hit == NULL) || !is_now(gDrawn)) {
        return true;
    }

    switch ((tHitKind)hit->kind) {
        case eHitGroup:
            gAsked = ds_group_member((uint32_t)hit->row, 0);
            break;

        case eHitCopy:
        case eHitTickCopy:
        case eHitNode:
        case eHitTickNode:
        case eHitFinder:
            gAsked = (uint32_t)hit->row;
            break;

        default:
            return true;
    }
    gAskedAt = moment();
    ds_popup_menu(items, 3, -1, row_chosen);
    return true;
}

static bool draw_keeps_pointer(void * user) {
    (void)user;
    return gWindow.dragging >= 0;
}

static void draw_drag_to(void * user, double x, double y) {
    (void)user;
    (void)x;
    simple_window_drag_bar(&gWindow, y);
}

static void draw_release(void * user, double x, double y) {
    (void)user;
    (void)x;
    (void)y;
    gWindow.dragging = -1;
}

static void draw_pointer(double x, double y) {
    gMouse = (tCoord){
        x, y
    };
}

static void draw_scroll(void * user, double x, double y, double dy) {
    (void)user;
    simple_window_scroll(&gWindow, x, y, dy * WHEEL);
}

static void mouse_coord(tCoord * coord) {
    if (coord != NULL) {
        *coord = gMouse;
    }
}

static void draw_init(void) {
    render_backend_init();
    simple_window_init(&gWindow, (tSimpleList[]){{.x = MARGIN, .w = 100.0}, {.x = MARGIN, .w = 100.0}}, 2);
    gFontReady = simple_window_set_up(mouse_coord);
}

tSynthLibPanel gDsPanel = {
    .canvasWidth  = DS_WINDOW_W / ZOOM,
    .init         = draw_init,
    .frame        = draw_frame,
    .press        = draw_press,
    .release      = draw_release,
    .pointer      = draw_pointer,
    .scroll       = draw_scroll,
    .keepsPointer = draw_keeps_pointer,
    .dragTo       = draw_drag_to,
    .contextPress = draw_context,
};
