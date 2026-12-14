#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only

import struct
import sys
from pathlib import Path


OBJECT = struct.Struct(">hhhHHHIhhhh")
HEADER = struct.Struct(">18H")
TREE_INDEX = struct.Struct(">I")

G_BOX, G_BUTTON, G_STRING = 20, 26, 28
OK_FLAGS = 0x27  # SELECTABLE, DEFAULT, EXIT and LASTOB
TITLE = b"pt/Term\0"
OK = b"OK\0"

objects = HEADER.size
trees = objects + 3 * OBJECT.size
strings = trees + TREE_INDEX.size
end = strings + len(TITLE) + len(OK)

# The offsets for unused tables point to valid section boundaries.
header = HEADER.pack(
    0, objects, trees, trees, trees, trees, strings, end, trees, trees,
    3, 1, 0, 0, 0, 0, 0, end,
)
dialog = (
    OBJECT.pack(-1, 1, 2, G_BOX, 0, 0, 0x00001100, 0, 0, 24, 5)
    + OBJECT.pack(2, -1, -1, G_STRING, 0, 0, strings, 8, 1, 7, 1)
    + OBJECT.pack(0, -1, -1, G_BUTTON, OK_FLAGS, 0, strings + len(TITLE), 9, 3, 6, 1)
)
Path(sys.argv[1]).write_bytes(header + dialog + TREE_INDEX.pack(objects) + TITLE + OK)
