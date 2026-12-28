# dsBackups.c

Time Machine's backups must never be harmed. So they are neither searched nor changed, and several things each refuse alone:

1. **The disk.** Those Time Machine uses now (`tmutil destinationinfo`), and every disk whose APFS role is Backup, used or not
   (`diskutil apfs list`). Both are read from macOS's tables: the disk itself is never looked at. Asked again before every search,
   every change, and every folder added.
2. **Not known is refused.** Unless the whole answer comes, every disk but this Mac's own is treated as a backup disk.
3. **By device as well as by path**, so a link or another path to it does not get round it.
4. **By name.** `Backups.backupdb`, local snapshots, `.backupbundle`, and disk images holding `com.apple.TimeMachine.` files, as made for
   backups over a network. The parts of any `.sparsebundle` are left alone.
5. **By what is inside.** Everything in a folder is walked just before it goes; one such thing in it and none of it goes.

Nothing is moved onto such a disk either. `test_backups` tries each, with a small disk image playing the backup disk.

6. **Each whole answer takes the place of the last**, as macOS gives a disk's number and place to another once it is ejected: an external
   disk must not be refused for what was there before it. An answer that did not all come takes nothing away.
