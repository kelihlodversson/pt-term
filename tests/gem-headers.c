/* SPDX-License-Identifier: GPL-3.0-only */

#ifdef VDI_HEADER_FIRST
#include <libvdi_surface.h>
#include <libaes.h>
#else
#include <libaes.h>
#include <libvdi_surface.h>
#endif
#include <libvdi_display.h>
#include <libvdi_driver.h>

#if __has_include(<ptos_job.h>)
#if __has_include(<sys/ioctl.h>)
#include <sys/ioctl.h>
#endif
#include <ptos_job.h>
#endif
