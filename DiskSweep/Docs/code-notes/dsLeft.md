# dsLeft.c

## 1. What is installed
Bundles in the application and plug-in folders, by identifier, name and executable; makers from copyright lines and the folders they are
kept in; what starts at login or boot; installer records; and every file a program has open. A bundle found among application data is
only a hint (it can make something "may be in use", never "owned"), since it may itself be left over.

## 2. Whose is it
Doubt always goes towards keeping. In order: an exact name or identifier, or an application macOS knows by that identifier on any disk,
means it has an owner and is not listed. The same maker, a word of the name said by anything installed, a folder inside with the name of
something installed, a name too short to tell, or a change in the last 30 days puts it under "May be in use". Only the rest has "No owner".
macOS's own names are left out. Temporary things are locked for 3 days after the last change, and anything open is locked.

## 3. The holding area
`Held/<random>/` beside the settings, with `from.txt` (when, size, where from) written to the disk before the thing is moved in by one
rename, so at every moment it is whole in one place or the other. A note without its thing is passed over. Putting back never replaces.
Just before anything is moved, what is open is asked again, and any change since the list was made refuses it.
Deleting a cache or temporary thing holds it first, then deletes what is held: nothing new under the old name can be caught by it.

## 4. Is it open
Asked of `lsof` for the whole list, in UTF-8, and believed only if it has met DiskSweep's own program; if not, everything counts as open.
Then asked of the system for each thing just before it is moved, and again after, when it goes back if something opened it meanwhile.
Programs of other users cannot be seen, which is why what an administrator owns is locked.

## 5. A note that cannot be read
The thing is still listed in the holding area, locked, for the user to see to in Finder. When deleting, the note goes last.
