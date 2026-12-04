# overlay.tar.gz link layout

Source archive: `overlay.tar.gz` (sha256 `0c479b5b856239f27c7d23e51d2072d75c6a2ff62080b87f1418818658585056`)

This archive contains only directories and symlinks; it is not
extracted into the export because exFAT cannot represent the
links.  The table below is the complete content.

| link path | target (relative) |
|-----------|-------------------|
| `overlay/inc/net/cnss2.h` | `../../../wlan-platform/inc/cnss2.h` |
| `overlay/inc/net/cnss_utils.h` | `../../../wlan-platform/inc/cnss_utils.h` |
| `overlay/inc/net/icnss2.h` | `../../../wlan-platform/inc/icnss2.h` |
| `overlay/inc/net/cnss_nl.h` | `../../../wlan-platform/inc/cnss_nl.h` |
| `overlay/inc/net/cnss_prealloc.h` | `../../../wlan-platform/inc/cnss_prealloc.h` |

Recreate on a POSIX filesystem with `_archive-links/recreate-pure-links.sh`.
