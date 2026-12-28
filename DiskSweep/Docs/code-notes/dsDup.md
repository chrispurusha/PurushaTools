# dsDup.c

## 2. What can match at all
Every folder gets a shape: a sum over the sizes and shapes of what is in it. Only what is in a folder whose shape another has,
or as large as another file, needs reading. What cannot be read gets a shape of its own, so that a folder with it in never matches.

## 3. How much is read
16 KB from the beginning, the middle and the end; then all of those still alike, by SHA-256. A resource fork is part of the contents.
A file that changes while it is read matches nothing.

## 4. The fresh look
`ds_fresh_hash()` reads the disk as it is, not as the scan saw it, so a file added to a folder since makes it differ. Names play
no part, as in the search.

## 5. The groups
A group is left out when its copies are each in their own copy of one folder: the folders say it. Copies made by Finder on the same
disk share their room until one is changed, so removing one gains nothing; `spare` counts such room once.

## 6. Side by side
Contents are paired by name, and what has no namesake on the other side by contents. It stops at the most rows it is given.

## 7. macOS's own files
`.DS_Store`, `.localized`, `Icon` and `._` files are left out of the search, of the folders they are in, and of the fresh look,
unless the switch on the Search page says otherwise. A folder deleted takes its own with it.

## 8. Duplicates found so far
Files that may be alike lie side by side, the largest first. The thread that reads the last of such a run compares them all and adds what
is alike to `liveGroups`, which never moves, then raises `liveCount`. Folders are known alike only at the end, as all their files must be read.
Marking what is needed (a flag) while the window follows a path (another) is a race the thread checker names; the flags are one aligned
16-bit number, so neither sees half of it.
