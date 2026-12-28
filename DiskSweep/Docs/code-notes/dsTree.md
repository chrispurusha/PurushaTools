# dsTree.c

## 1. The room for it
Nodes and names each have one large stretch of address space, of which only what is written takes memory. Nothing ever moves,
so threads can go on using what they have. A scan that would run past the end stops adding and says so.

## 2. The internal disk
It is scanned at `/System/Volumes/Data`, where everything but macOS is. Its top folders are the same folders as those at `/`
(checked by inode), and those are shown and used by their short paths. A scan never leaves the disk it started on.

## 3. Reading a folder
`getattrlistbulk()` gives names, sizes and dates many at a time, which is several times faster than asking for each. What it
returns is packed, in the order of the attributes' bits, except that the error comes first.

## 4. The user's own files
`DS_SYSTEM` marks what is inside applications and other packages, `Library` (but not iCloud Drive in it), hidden folders,
`node_modules`, and the top folders macOS keeps. It only hides, warns, and keeps the "tick extras" menus off them.

## 5. iCloud
Files that are only in iCloud are marked and never opened, and the process asks macOS not to fetch any on its account.

## 6. Time Machine
Its disks and folders are never entered, sized, compared, deleted from or moved to. `ds_is_backups()` decides by the
path alone: a forbidden disk, or one of the names Time Machine gives its folders.

## 7. What is found so far
A folder's contents are published once they are whole: its `first` and `count`, and the large files among them, under one lock, and what
they take onto every folder above (`soFar`). The window reads only those until the scan has added everything up. Files with several
names are counted once for each until the end.
