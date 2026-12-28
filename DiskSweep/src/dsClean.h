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

#ifndef __DS_CLEAN_H__
#define __DS_CLEAN_H__

#include "dsLeft.h"

typedef enum {
    eDsTidyHold = 0,
    eDsTidyDelete,                      // only from the answer to a question
    eDsTidyBack,
} tDsTidy;

void ds_clean_init(const char * folder, const char * history);      // where the holding area is kept
void ds_clean_look(void);
bool ds_clean_looked(void);
int ds_clean_generation(void);                                      // goes up when the list changes
void ds_clean_paths(char * out, size_t len);                        // the first few of what is ticked, a line each
void ds_clean_tick(void);                                           // on the main thread, often

tDsLeftKind ds_clean_kind(void);                                    // the list on show
void ds_clean_set_kind(tDsLeftKind kind);
void ds_clean_kind_totals(tDsLeftKind kind, uint32_t * count, uint64_t * alloc);
uint32_t ds_clean_count(void);
const tDsLeft * ds_clean_item(uint32_t index);

void ds_clean_toggle(uint32_t index);
void ds_clean_tick_all(bool on);                                    // of the list on show, but never a locked one
uint32_t ds_clean_ticked(uint64_t * alloc);
void ds_clean_do(tDsTidy what);                                     // with what is ticked in the list on show

void ds_clean_progress(char * out, size_t len);

#endif // __DS_CLEAN_H__
