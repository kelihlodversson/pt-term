/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef PTTERM_AV_START_H
#define PTTERM_AV_START_H

/* pTOS AES copies the string in the message body across address spaces.
 * VA_START carries the executable path. AV_STARTED carries a slave path,
 * or no body when the window is busy. An empty VA_START cancels a claim. */
enum { PTTERM_VA_START = 0x4711, PTTERM_AV_STARTED = 0x4738,
       PTTERM_PATH_MAX = 260, PTTERM_SLAVE_PATH_MAX = sizeof("V:/dev/pts/4294967295") };

#endif
