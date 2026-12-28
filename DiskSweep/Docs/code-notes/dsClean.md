# dsClean.c

The Clean up page's list. `gFound` is the worker's; what it finds is passed over under `gLock` and joins the window's `gItems` on the
main thread. Ticks are only in the window's list, and the work is given its own copy of what is ticked, so the list may change meanwhile.
After every change it looks again. Nothing here deletes but `eDsTidyDelete`, which only the answer to a question asks for.
