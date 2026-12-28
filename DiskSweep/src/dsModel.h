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

#ifndef __DS_MODEL_H__
#define __DS_MODEL_H__

#include "dsAct.h"
#include "dsDup.h"

#define DS_PLACES_MAX    (DS_ROOTS_MAX)
#define DS_NAMED         (8)            // paths a question names

typedef struct {
    char     path[1024];
    char     label[128];
    uint64_t used, size;            // of a disk; 0 for a folder
    bool     on;
    bool     added;                 // by the user, so it can be taken off again
} tDsPlace;

typedef enum {
    eDsIdle = 0,
    eDsScanning,
    eDsReading,
    eDsActing,
    eDsLooking,                     // for what is left over: dsClean.c
    eDsTidying,
} tDsBusy;

typedef enum {
    eDsKeepOldest = 0,
    eDsKeepNewest,
    eDsKeepShortest,
    eDsKeepCount,
} tDsKeep;

typedef struct {
    uint32_t count;
    uint64_t alloc;
    uint32_t system;                // of them, not the user's own files
    uint32_t cloud;                 // in iCloud Drive or the like: they go from there too
} tDsMarked;

void ds_model_init(void);                       // after prefs_init()
void ds_model_tick(void);                       // on the main thread, often

bool ds_disks_known(void);                      // false while macOS has not said which disks are Time Machine's
int ds_place_count(void);
const tDsPlace * ds_place(int index);
void ds_place_toggle(int index);
void ds_place_add(const char * path);
void ds_place_remove(int index);

uint64_t ds_smallest(void);
void ds_set_smallest(uint64_t bytes);

bool ds_ignoring(void);                         // .DS_Store and its like
void ds_set_ignoring(bool on);

void ds_start(void);
void ds_stop(void);
tDsBusy ds_busy(void);
void ds_progress_text(char * out, size_t len);
bool ds_ready(void);                            // there are results
bool ds_showing(void);                          // there are, or a search is finding them - notes §1
const char * ds_message(bool * bad);
// Work on a thread of its own, one at a time. It ends with ds_work_done(); `finished` is then called on the main thread.
bool ds_begin(tDsBusy busy, void * (*work)(void *), void (*finished)(void));
void ds_work_done(void);
_Atomic bool * ds_stop_flag(void);
const char * ds_size(uint64_t bytes);           // "1.20 GB", good for a few calls
void ds_say(const char * text, bool bad);

int ds_generation(void);                        // goes up when the results change

// While a search runs these hold what it has found so far; nothing may be ticked then
const tDsTree * ds_tree(void);
const tDsDupes * ds_dupes(void);

bool ds_files_mode(void);                       // files are on show, not folders: the duplicates' and the largest
void ds_set_files_mode(bool on);
bool ds_other_names_only(void);
void ds_set_other_names_only(bool on);
bool ds_mine_only(void);
void ds_set_mine_only(bool on);
bool ds_by_spare(void);
void ds_set_by_spare(bool on);
uint32_t ds_shown_count(void);                  // the groups the filters let through, in order
uint32_t ds_shown(uint32_t index);
void ds_shown_totals(uint64_t * taken, uint64_t * spare);
uint32_t ds_found(bool files);                                          // the groups of either sort that the other filters let through

uint32_t ds_group_member(uint32_t group, uint32_t index);               // of those still there; DS_NONE past the last
uint32_t ds_group_live(uint32_t group);
uint32_t ds_group_fine(uint32_t group);                                 // how many of its copies are where duplicates are fine
void ds_group_room(uint32_t group, uint64_t * taken, uint64_t * spare); // of the others
bool ds_node_fine(uint32_t node);
bool ds_node_stays(uint32_t node);                                      // it can never be ticked as a duplicate
uint32_t ds_fine_hidden(void);                                          // sets not shown because of it
void ds_fine_folder_add(const char * path);
void ds_fine_folder_remove(int index);
uint32_t ds_group_of(uint32_t node);                      // DS_NONE none
uint64_t ds_room(uint32_t node);                          // what it takes on the disk, as far as is known
void ds_mark_dupe(uint32_t group, uint32_t node);         // turns it over; the last copy cannot be ticked
void ds_mark_extras(tDsKeep keep, uint32_t group);        // DS_NONE for every group shown
void ds_mark_space(uint32_t node);
void ds_unmark_all(bool dupes);
tDsMarked ds_marked(bool dupes);
void ds_marked_paths(bool dupes, char * out, size_t len);
void ds_act_on_marked(bool dupes, tDsAction action, const char * folder);

uint32_t ds_inside_count(void);                 // the contents of the folder being looked at, largest first
uint32_t ds_inside_node(uint32_t index);
uint32_t ds_folder(void);                       // DS_NONE: the places scanned
void ds_enter(uint32_t folder);
uint32_t ds_largest_count(void);
uint32_t ds_largest(uint32_t index);

const char * ds_history_path(void);

#endif // __DS_MODEL_H__
