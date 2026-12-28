/*
 * DiskSweep - what the Mac does for it.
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

#ifndef __DS_PLATFORM_H__
#define __DS_PLATFORM_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool ds_trash(const char * path, char * why, size_t len);
bool ds_app_for_id(const char * id, char * path, size_t len);    // an application with that identifier, on any disk
void ds_show_in_finder(const char * path);
void ds_open(const char * path);
void ds_copy_text(const char * text);
void ds_open_privacy_settings(void);
void ds_choose_folder(const char * title, const char * button, void (*done)(const char * path));       // not called when cancelled
void ds_popup_menu(const char *const * items, int count, int current, void (*done)(int item));         // at the pointer; current -1 none
void ds_plain_text(const char * name, char * out, size_t len);                                         // what the window's letters can show
double ds_window_scale(void);                                                                          // pixels to a point

#endif // __DS_PLATFORM_H__
