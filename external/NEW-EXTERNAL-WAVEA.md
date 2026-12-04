# Wave A additions — four previously missing external source trees

Added 2026-12-04 by `work/tasks/zcode-i54/01/src/export_missing_external_oss.py`.
The existing sixteen source directories in this `external/` tree were not
modified.

| directory | source archive | archive sha256 | files | bytes |
|-----------|----------------|----------------|------:|------:|
| `camera-kernel/` | `02/src/camera/vendor_qcom_opensource_camera-kernel-9a35fb07.tar.gz` | `3ab2707914a9d14aebd6e3373b4300a65b04e880aa10b23c268ef25eef4d0404` | 597 | 11,142,152 |
| `fastrpc-dsp/` | `sources-v2/fastrpc-6087dc5-dsp.tar.gz` (from `cold03-build-inputs.tar.zst`) | `ce2b29a4bf33085c03b2c3bcee504f8ffe6fe795f6f125c24666a98310577ee4` | 13 | 364,936 |
| `eva-msm/` | `sources-v2/eva-536a3ed-msm.tar.gz` | `32e52606a126e447c4c11a7d9de9050a3f1e0484595e5bde5e1d9b19824f41f8` | 52 | 688,305 |
| `stub-codecs/` | `sources-v2/stub-843dded-asoc-codecs.tar.gz` | `278765004c6166c4c143f575c14cdca6d85459bc93a9f8dd10252bbe19a8db56` | 215 | 6,741,622 |

`camera-kernel/` is the archive extracted with one top-level component
stripped and the five verified camera patches applied in the exact order
declared by `02/src/modules.manifest.json` / `02/src/entry/camera-rebuild.sh`:

1. `patches/0001-T02-camera.patch`
2. `patches/0006-camera-meizu-reconstruction.patch`
3. `0002-camera-qos-revert-normalized.patch`
4. `0006-camcompat-stock-kernel.patch`
5. `0005-actuator-info-real-otp-state.patch`

`patches/0002-vendor-original-unnormalized.patch` is provenance-only and is
deliberately not applied.

All four trees were extracted and patched on a POSIX scratch filesystem, then
copied into this exFAT export with build residue (`*.o`, `*.o.d`,
`*.cmd`, `*.mod*`), OS metadata (`__MACOSX`, `.DS_Store`) and empty files
removed.  Strict scan result: 0 precompiled binaries, 0 `.o.d` / `.DS_Store`,
0 symlinks, and 0 hits for personal host paths (the three prefixes checked by
the Wave-A gate).

Evidence and per-file SHA256:
`work/tasks/zcode-i54/01/out/waveA-missing-external/export-manifest.tsv`.
I4 worktree-delta audit and any patches not yet merged:
`patches/external-i4/` and
`work/tasks/zcode-i54/01/out/waveA-missing-external/i4-patch-audit.tsv`.
