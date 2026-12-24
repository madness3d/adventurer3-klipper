# OrcaSlicer profiles

Three presets: printer `Adventurer 3 Lite Klipper`, process
`0.20mm Standard @Adventurer 3 Lite Klipper`, filament
`Generic PLA @Adventurer 3 Lite Klipper`.

1. In OrcaSlicer: **File > Import > Import Configs**, pick the three `.json` files.
2. Select the printer, then edit its connection: host type **OctoPrint**, address
   `<your host's address>:7125`. Moonraker needs `[octoprint_compat]` for uploads.

Tuned for PLA. For ABS and ASA the start G-code also preheats the chamber.
