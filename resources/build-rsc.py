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
OK_FLAGS = 0x07  # SELECTABLE, DEFAULT, EXIT
BOX_SPEC = 0x00011170

# Object links are relative to the tree. Keep menu item indexes in sync
# with src/aes_app.c.
dialog = [
    (-1, 1, 2, G_BOX, 0, BOX_SPEC, 0, 0, 24, 5),
    (2, -1, -1, G_STRING, 0, "pt/Term", 8, 1, 7, 1),
    (0, -1, -1, G_BUTTON, OK_FLAGS | LASTOB, "OK", 9, 3, 6, 1),
]
menu = [
    (-1, 1, 5, G_IBOX, 0, 0, 0, 0, 80, 25),
    (5, 2, 2, G_BOX, 0, BOX_SPEC, 0, 0, 80, 1),
    (1, 3, 4, G_IBOX, 0, 0, 1, 0, 12, 1),
    (4, -1, -1, G_TITLE, 0, " Desk ", 0, 0, 6, 1),
    (2, -1, -1, G_TITLE, 0, " File ", 6, 0, 6, 1),
    (0, 6, 7, G_IBOX, 0, 0, 0, 1, 80, 24),
    (7, 8, 8, G_BOX, 0, BOX_SPEC, 1, 0, 18, 1),
    (5, 9, 9, G_BOX, 0, BOX_SPEC, 7, 0, 12, 1),
    (6, -1, -1, G_STRING, 0, " About pt/Term ", 0, 0, 18, 1),
    (7, -1, -1, G_STRING, LASTOB, " Quit ", 0, 0, 12, 1),
]

trees = [dialog, menu]
object_count = sum(map(len, trees))
object_table = HEADER.size
tree_table = object_table + object_count * OBJECT.size
string_table = tree_table + len(trees) * TREE_INDEX.size
objects, indexes, strings = bytearray(), bytearray(), bytearray()

for tree in trees:
    indexes.extend(TREE_INDEX.pack(object_table + len(objects)))
    for next_obj, head, tail, kind, flags, spec, x, y, w, h in tree:
        if isinstance(spec, str):
            offset = string_table + len(strings)
            strings.extend(spec.encode("ascii") + b"\0")
        else:
            offset = spec
        objects.extend(OBJECT.pack(next_obj, head, tail, kind, flags, 0, offset, x, y, w, h))

end = string_table + len(strings)
# The offsets for unused tables point to valid section boundaries.
header = HEADER.pack(
    0, object_table, tree_table, tree_table, tree_table, tree_table,
    string_table, end, tree_table, tree_table, object_count, len(trees), 0, 0, 0, 0, 0, end,
)
Path(sys.argv[1]).write_bytes(header + objects + indexes + strings)
