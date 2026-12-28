# DiskSweep - design

The engine is plain C with no window in it; `test/` runs it alone.

| File | |
|---|---|
| `src/dsTree` | Every file and folder a scan finds, and their sizes |
| `src/dsDup` | Which have the same contents; two folders side by side; a fresh look at the disk |
| `src/dsBackups` | Which disks are Time Machine's |
| `src/dsFine` | The folders where duplicates are fine |
| `src/dsAct` | What may never go, whether another copy remains, moving and deleting |
| `src/dsLeft` | What applications and work have left behind, whose it is, and the holding area |
| `src/dsClean` | The Clean up page's lists and ticks |
| `src/dsModel` | What the window shows: places, filters, lists, ticks, and the thread that works |
| `src/dsDraw` | The window, on SynthLib's panel view and simple window |
| `src/dsPlatformMac.m`, `src/main.m` | The Trash, Finder, menus and dialogs; the application |

Order of a search: list everything; compare sizes; read the beginning, middle and end of files as large as another; read whole
only those still alike; build folders up from what is in them.

The window has four pages: Search, Duplicates, Largest and Clean up. Folders / Files is one switch, kept the same on both result pages.

Tests of the window: `DISKSWEEP_SETTINGS=<name>` keeps its settings and history apart from the installed one's, and
`DISKSWEEP_FOLDER=<path>` offers that folder alone.
