#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only

import struct
import sys
from pathlib import Path


OBJECT = struct.Struct(">hhhHHHIhhhh")
HEADER = struct.Struct(">18H")
TREE_INDEX = struct.Struct(">I")

G_BOX, G_IBOX, G_BUTTON, G_STRING, G_TITLE = 20, 25, 26, 28, 32
LASTOB = 0x20
FL3DBAK, FL3DACT = 0x400, 0x600
NORMAL, OUTLINED = 0, 0x10
OK_FLAGS = 0x07 | FL3DACT  # SELECTABLE, DEFAULT, EXIT and 3D button
BOX_SPEC = 0x00011170
MENU_BAR_SPEC = 0x00001170  # Solid white fill with no frame.
MENU_BAR_HEIGHT = 0x0201  # One character cell plus two pixels before the AES separator.

# Object links are relative to the tree. Keep menu item indexes in sync
# with src/aes_app.c.
dialog = [
    (-1, 1, 3, G_BOX, FL3DBAK, OUTLINED, 0x00021100, 0, 0, 32, 7),
    (2, -1, -1, G_STRING, 0, NORMAL, "pt/Term", 12, 1, 7, 1),
    (3, -1, -1, G_STRING, 0, NORMAL, "Terminal emulator for ptOS", 3, 3, 26, 1),
    (0, -1, -1, G_BUTTON, OK_FLAGS | LASTOB, NORMAL, "OK", 12, 5, 8, 1),
]
menu = [
    (-1, 1, 5, G_IBOX, 0, NORMAL, 0, 0, 0, 80, 25),
    (5, 2, 2, G_BOX, 0, NORMAL, MENU_BAR_SPEC, 0, 0, 80, MENU_BAR_HEIGHT),
    (1, 3, 11, G_IBOX, 0, NORMAL, 0, 1, 0, 32, 1),
    (4, -1, -1, G_TITLE, 0, NORMAL, " Desk ", 0, 0, 6, 1),
    (10, -1, -1, G_TITLE, 0, NORMAL, " File ", 6, 0, 6, 1),
    (0, 6, 13, G_IBOX, 0, NORMAL, 0, 0, 1, 80, 24),
    (7, 8, 8, G_BOX, 0, NORMAL, BOX_SPEC, 1, 0, 18, 1),
    (12, 9, 9, G_BOX, 0, NORMAL, BOX_SPEC, 7, 0, 12, 1),
    (6, -1, -1, G_STRING, 0, NORMAL, " About pt/Term ", 0, 0, 18, 1),
    (7, -1, -1, G_STRING, 0, NORMAL, " Quit ", 0, 0, 12, 1),
    (11, -1, -1, G_TITLE, 0, NORMAL, " Terminal ", 12, 0, 10, 1),
    (2, -1, -1, G_TITLE, 0, NORMAL, " Encoding ", 22, 0, 10, 1),
    (13, 14, 16, G_BOX, 0, NORMAL, BOX_SPEC, 13, 0, 16, 3),
    (5, 17, 19, G_BOX, 0, NORMAL, BOX_SPEC, 23, 0, 14, 3),
    (15, -1, -1, G_STRING, 0, NORMAL, "  Auto", 0, 0, 16, 1),
    (16, -1, -1, G_STRING, 0, NORMAL, "  ANSI", 0, 1, 16, 1),
    (12, -1, -1, G_STRING, 0, NORMAL, "  Atari VT52", 0, 2, 16, 1),
    (18, -1, -1, G_STRING, 0, NORMAL, "  Auto", 0, 0, 14, 1),
    (19, -1, -1, G_STRING, 0, NORMAL, "  UTF-8", 0, 1, 14, 1),
    (13, -1, -1, G_STRING, LASTOB, NORMAL, "  Atari ST", 0, 2, 14, 1),
]

trees = [dialog, menu]
object_count = sum(map(len, trees))
object_table = HEADER.size
tree_table = object_table + object_count * OBJECT.size
string_table = tree_table + len(trees) * TREE_INDEX.size
objects, indexes, strings = bytearray(), bytearray(), bytearray()

for tree in trees:
    indexes.extend(TREE_INDEX.pack(object_table + len(objects)))
    for next_obj, head, tail, kind, flags, state, spec, x, y, w, h in tree:
        if isinstance(spec, str):
            offset = string_table + len(strings)
            strings.extend(spec.encode("ascii") + b"\0")
        else:
            offset = spec
        objects.extend(OBJECT.pack(next_obj, head, tail, kind, flags, state, offset, x, y, w, h))

end = string_table + len(strings)
# The offsets for unused tables point to valid section boundaries.
header = HEADER.pack(
    0, object_table, tree_table, tree_table, tree_table, tree_table,
    string_table, end, tree_table, tree_table, object_count, len(trees), 0, 0, 0, 0, 0, end,
)
Path(sys.argv[1]).write_bytes(header + objects + indexes + strings)
