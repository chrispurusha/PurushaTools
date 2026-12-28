# dsAct.c

## 1. A copy remains
Asked before each duplicate goes, one at a time, of the disk as it then is: a copy that is not ticked, not the same file by another
name, not inside the other, and with the same contents. So something identical is left after every single step, whatever was ticked.

## 2. Never
Disks, the top folders, home folders and their standard folders, `/System`, anything macOS restricts or that is locked, and a folder with another disk mounted in it, since deleting would go into it.

## 3. To another disk
Copied into a new folder of our own there, so that clearing up a failure cannot touch anything else, read back and compared, and only then deleted here. A move never replaces: a name that is taken gets a number.

## 4. Still what was ticked
The last thing before anything goes, all of it is looked at again: how many things, their size, which files they are, and the newest date.
Any difference from the search refuses it, as does anything within that is Time Machine's, on another disk, locked, unreadable or only in
iCloud. `.DS_Store` and `.localized` are left out, as Finder writes them by itself. So it goes whole or not at all.
A copy to another disk is written out to the disk, read back, and the original looked at once more before it goes.

On exFAT and the like macOS keeps a file's extra details in "._name" beside it, and makes that itself while copying "name". So within our own
new folder the copy may write over what it just made; reading back decides whether it is right.
The date of a "._" file is left out of what is compared (§4), as macOS writes it again moments after; its size and which file it is are not.
