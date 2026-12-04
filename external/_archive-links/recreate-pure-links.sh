#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Recreate the relative symlinks carried by the pure-link archives
# (layout.tar.gz, overlay.tar.gz).  Run from the export root on a
# filesystem that supports symlinks (ext4/btrfs/xfs/APFS).  exFAT
# cannot store symlinks, which is why the export ships this script
# and the markdown/TSV description instead.
set -eu

[ -e 'dataipa' ] || [ -L 'dataipa' ] || ln -s 'src-cand-7239069' 'dataipa'
mkdir -p 'overlay/inc/net'
[ -e 'overlay/inc/net/cnss2.h' ] || [ -L 'overlay/inc/net/cnss2.h' ] || ln -s '../../../wlan-platform/inc/cnss2.h' 'overlay/inc/net/cnss2.h'
mkdir -p 'overlay/inc/net'
[ -e 'overlay/inc/net/cnss_utils.h' ] || [ -L 'overlay/inc/net/cnss_utils.h' ] || ln -s '../../../wlan-platform/inc/cnss_utils.h' 'overlay/inc/net/cnss_utils.h'
mkdir -p 'overlay/inc/net'
[ -e 'overlay/inc/net/icnss2.h' ] || [ -L 'overlay/inc/net/icnss2.h' ] || ln -s '../../../wlan-platform/inc/icnss2.h' 'overlay/inc/net/icnss2.h'
mkdir -p 'overlay/inc/net'
[ -e 'overlay/inc/net/cnss_nl.h' ] || [ -L 'overlay/inc/net/cnss_nl.h' ] || ln -s '../../../wlan-platform/inc/cnss_nl.h' 'overlay/inc/net/cnss_nl.h'
mkdir -p 'overlay/inc/net'
[ -e 'overlay/inc/net/cnss_prealloc.h' ] || [ -L 'overlay/inc/net/cnss_prealloc.h' ] || ln -s '../../../wlan-platform/inc/cnss_prealloc.h' 'overlay/inc/net/cnss_prealloc.h'
