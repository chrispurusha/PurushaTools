# DiskSweep

A Mac application that finds duplicate files and folders and shows what takes the most space.

The easiest way to install it is with [ChrisPurushaInstaller](https://github.com/chrispurusha/ChrisPurushaInstaller/releases), which also keeps it up to date. Or take the `.dmg` from the [releases](https://github.com/chrispurusha/PurushaTools/releases) and follow its `Read Me First.txt`. It needs macOS 12 or later, Apple silicon or Intel.

- **Duplicates** are found by contents, not by name, and listed by how much room they take. A folder counts when everything in it is the same; names inside may differ, and it says so. Two copies are shown side by side.
- **Copies made on purpose**, such as samples taken from a large library to play on stage, need not be listed: say in which folders duplicates are fine. What is in them cannot be ticked as a duplicate, and one copy outside them always stays.
- **Largest** shows folders to walk into, or every large file in one list. **Folders** and **Files** switch between the two on both pages.
- **Clean up** lists what applications and work have left behind: data with no owner, caches and temporary work, in lists to tick, each line saying why it is there. Data goes to a holding area first and can be put back.
- Results show while it searches, with its progress in the status line.
- What you tick can go to the Trash, be deleted at once, or be moved to a folder you choose.
- `.DS_Store` and other files macOS leaves about are ignored unless you ask otherwise.

**Use it at your own risk.** It can delete files for good, and comes with no warranty. Have an up-to-date backup first. It says so each time it starts, and does nothing until you accept.

What keeps it safe:

- Nothing is ever deleted without a question first that names them and says how large they are.
- What goes must still be exactly what was listed: anything added or changed since is left alone, and so is a folder with something locked, only in iCloud, or Time Machine's in it.
- One copy of everything always stays: the last cannot be ticked.
- A duplicate is read again and compared with a copy that stays, just before it goes.
- In Clean up, what is open or changed in the last days is locked, and it is asked again just before anything goes.
- It refuses disks, folders with a disk mounted in them, home folders and their standard folders, and what macOS protects.
- "My files only" hides what is inside applications, Library folders and hidden folders.
- Time Machine's disks and folders are never searched or changed. If macOS does not say which disks those are, no external disk is touched.
- Files kept only in iCloud are never downloaded.
- All it moved or deleted is written to a history: File, Show History.

## Use

1. **Search:** tick the disks and folders to look in and press Search. Searching changes nothing.
2. **Duplicates** and **Largest:** tick what should go, then **Remove** (to the Trash, or deleted at once) or **Move** (to a folder you choose).
3. **Clean up:** tick what is left over, then **Hold**. If nothing misses it after a while, delete it from the holding area; if something does, put it back.

To see every folder it needs Full Disk Access: System Settings, Privacy & Security.

External disks can be searched and tidied like the Mac's own, in Apple's formats or exFAT.

## Known limits

- It is new, and tried on one Mac.
- What only an administrator may change is shown but locked.
- Stopping a search throws away what it had found.
- Not tried: files kept only in iCloud, Time Machine over a network, and a power cut in the middle of a move.

## Building

`./do-build` builds and installs it: the [instructions](../README.md#building) are one folder up. `test/do-test` checks the engine on made-up files and small disk images of its own. The design is in [Docs/design.md](Docs/design.md).

GPL v3 or later: [LICENSE](../LICENSE), [THIRD_PARTY.md](../THIRD_PARTY.md).
