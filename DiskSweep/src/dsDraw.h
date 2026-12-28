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

#ifndef __DS_DRAW_H__
#define __DS_DRAW_H__

#include <stdbool.h>

#include "synthlibPanelView.h"

#define DS_WINDOW_W    (1240.0)
#define DS_WINDOW_H    (800.0)

extern tSynthLibPanel gDsPanel;

void ds_ask_remove(void);       // the menu bar's: what is ticked in the list on show
void ds_ask_move(void);
void ds_untick(void);

#endif // __DS_DRAW_H__
