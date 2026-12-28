# dsModel.c

## 1. One thread at work
A search, a change or a look for leftovers runs on its own thread, one at a time. While a search runs the lists are made again about every
0.7 s from what it has published (dsTree notes §7, dsDup notes §8), `gView` being the duplicates so far. Nothing can be ticked until it has
finished, so what is ticked always belongs to the final lists.

## 3. Ticks within ticks
What is inside a ticked folder goes with it and is not counted twice.

## 4. Backup disks
Time Machine names its own disks, and the APFS tables give the role of ones it used before. They are forbidden to the engine
(dsTree notes §6) and never listed as places. An old backup disk that is not APFS is known only by the folder names there.

## 6. Disks come and go
While idle the table of mounted disks is compared every 1.5 s. When it has changed, macOS is asked again which are Time Machine's, off the
main thread, and only then is the list of places made again. Until macOS answers, other disks are left out, it says so, and it asks every 15 s.

## 7. Where duplicates are fine
Decided when listing, not when searching, so changing it needs no new search, and Largest still counts all of it.
- A set is listed only while two or more of its copies are elsewhere; its size and what there is to gain are of those.
- What is in such a folder, or has one in it, can never be ticked as a duplicate.
- One copy elsewhere always stays, and is the one compared with before another goes: what was taken along is never the last one.
