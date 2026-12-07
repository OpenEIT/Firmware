/*
 * Firmware identification, reported over the serial port in the status line:
 *
 *   #OpenEIT fw=<FW_VERSION> git=<FW_GIT> mode=<a..h> n=<values per data line>
 *
 * Bump FW_VERSION when the serial protocol or data format changes.
 * FW_GIT is filled in by the gcc/Makefile (git describe) via build/fw_git.h.
 */
#ifndef __VERSION_H__
#define __VERSION_H__

#define FW_VERSION  "2.15.0"

#if defined(__has_include)
#  if __has_include("fw_git.h")
#    include "fw_git.h"
#  endif
#endif

#ifndef FW_GIT
#define FW_GIT      "unknown"
#endif

#endif /* __VERSION_H__ */
