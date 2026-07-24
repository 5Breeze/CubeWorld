# AP management page stability (v13)

v12 could reboot with `StoreProhibited` immediately after an AP client opened the
management page. The HTTP worker had an 8 KiB stack while the root handler kept
several large HTML, settings, and player-summary buffers on that same stack.
Formatting the page could corrupt the worker stack before the response was sent.

v13 moves all large request buffers and the world status structure to PSRAM-backed
heap allocations, reuses one 6 KiB scratch buffer, frees allocations on every exit
path, and raises the HTTP worker stack to 16 KiB. The AP boot/restart architecture
from v12 remains unchanged.
