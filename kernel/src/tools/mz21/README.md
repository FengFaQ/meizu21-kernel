# MZ21 P10 — pure-source independent build

This directory contains the reproducible build entry for the open-source
MZ21 (m2461, SM6375, Flyme 12.6) kernel tree.

Everything is built from source only: no prebuilt `Image`, no vendor
`vmlinux`, no binary module. The build is bound to one commit, one config and
one toolchain identity.

## Files

| file | purpose |
| --- | --- |
| `build-p10.sh` | the build entry (verify lock → clean `O=` → defconfig → full build → hashes) |
| `toolchain.lock.p10` | real toolchain + source lock: path, sha256 and `--version` for every tool, plus locked commit/config |
| `verify-case-sensitivity.sh` | proves the filesystem is case-sensitive and all 13 upstream case-collision path pairs (26 files) match their git blobs byte-for-byte |
| `make-boot-img.py` | boot image packaging helper shipped with the release (not used by the kernel build) |
| `build-receipt.py` | unified build receipt（schema `mz21-build-receipt/2`）：绑定 6 个构建产物、树内 `.ko` 集合与外部模块清单 |
| `abi/run_all.sh` | config/ABI 全量复算 + 离线接口门禁；候选模式只接受 `--receipt` |

## 构建收据（`build-receipt.py`，schema `mz21-build-receipt/2`）

一张收据绑定同一批次的 6 个构建产物（`vmlinux` / `Image` / `System.map` /
`Module.symvers` / `.config` / `modules.order`）、树内 `.ko` 集合与外部模块清单。
v1 收据仍可 `verify`（无外部绑定，`EXTERNAL_COUNT=0`）。

```sh
# 树内 + 外部模块（清单 TSV/CSV）
python3 -I tools/mz21/build-receipt.py create \
    --build-dir /work/p10/out/i1-b1 \
    --modules-dir /work/p10/out/i1-b1 \
    --out /work/p10/out/i1-b1/receipt.json \
    --git-commit <40-hex> \
    --toolchain-lock tools/mz21/toolchain.lock.p10-i1 \
    --external-manifest /work/p10/out/i1-ext-b1/external-manifest.tsv

python3 -I tools/mz21/build-receipt.py verify \
    --receipt /work/p10/out/i1-b1/receipt.json
eval "$(python3 -I tools/mz21/build-receipt.py paths \
    --receipt /work/p10/out/i1-b1/receipt.json)"
```

清单列（首行表头可选，有 `module` 表头时按表头取列）：

```
module          repo                commit       ko_path                  symvers_path                    build_dir        batch  license
qca_cld3_wlan   qca-wifi            <40 位 sha>  out/ext/qca/…/x.ko       out/ext/qca/Module.symvers      out/i1-ext-b1    b1     GPL-2.0-only
wlan_firmware   vendor/wlan-fw      <40 位 sha>  out/ext/fw/…/x.ko        out/ext/fw/Module.symvers       out/i1-ext-b1    b1     PROPRIETARY
```

* 前 4 列 `module,repo,commit,ko_path` 必填；`commit` 必须是 40 位小写 sha。
* 相对路径相对**清单文件所在目录**解析；收据内一律记录绝对路径。
* `symvers_path` 缺失视为无证据，直接失败（不允许不校验就入账）。

同批约束（任一不满足 → exit 2，收据不写出）：

1. 每个外部 `symvers_path` 的 sha256 必须等于收据内 `artifacts.symvers.sha256`；
2. 每个外部 `ko_path` 的 vermagic 必须等于树内 `kernel_release`
   （依次取 `include/config/kernel.release`、`include/generated/utsrelease.h`、
   `vmlinux` 中的 `Linux version ...`）；三者都取不到时收据记录 `UNKNOWN`，
   `create` 显式失败并告警——**不得静默通过**；
3. 外部 `module` 不得与树内 `modules.order` 重名（拒绝静默覆盖树内模块）；
4. 外部条目之间不得重名。

`verify` 重新校验树内 6 产物与 `.ko` 集合，再逐条校验外部 ko 的
sha256/size/vermagic 与 symvers 的 sha256/批次；条目缺失、哈希变化、批次不符
→ exit 2。`paths` 输出新增 `KERNEL_RELEASE`、`EXTERNAL_COUNT`、
`EXTERNAL_KO_PATHS`（供 `run_all.sh` eval）。

测试（全合成样本、离线、可直接跑）：

```sh
python3 -I tools/mz21/abi/tests/test_receipt_external.py
# 证据：/work/p10/out/receipt-ext-tests/run-<UTC>/SUMMARY.txt
# 仓库内留存：tools/mz21/abi/tests/evidence/receipt-external-{tests.log,SUMMARY.txt}
```

## Requirements

* Linux (case-sensitive filesystem). The script **refuses to run on macOS**
  and additionally probes the output filesystem with `CaseTest`/`casetest`
  before doing any work.
* The tools recorded in `toolchain.lock.p10`: Android clang 17.0.2
  (`r487747c`), `ld.lld` 17.0.2, `pahole` 1.25, GNU make 4.3, bc 1.07.1,
  bison 3.8.2, flex 2.6.4, python3 with `pyelftools`, dtc 1.7.0.
* `git` (the source tree must contain the locked commit).

## Usage

```sh
# one clean full build into /work/p10/out/build-<build-id>
tools/mz21/build-p10.sh --src /work/p10/wt-build

# explicit output dir and parallelism (never exceeds the lock's jobs_cap=8)
tools/mz21/build-p10.sh --src /work/p10/wt-build \
    --out /work/p10/out/build-<build-id>-rerun -j 8

# evidence helpers
tools/mz21/verify-case-sensitivity.sh --src /work/p10/wt-build \
    --out /work/p10/out/case-sensitivity-evidence.txt

# regenerate the lock on a new host (records the current host's real values)
tools/mz21/build-p10.sh --src /work/p10/wt-build --write-lock
```

Defaults:

* `--src` = two levels above the script
* `--config` = `config=` entry from the lock (`arch/arm64/configs/m2461_defconfig`)
* `--out` = `<src>/../out/build-<build-id>`
* `-j` = `nproc`, clamped to `jobs_cap` from the lock (8)

Fixed and not overridable: `ARCH=arm64 LLVM=1 LLVM_IAS=1`.

## Build ID

```
build_id = first 12 hex of sha256(
    git describe --tags --always <locked commit>
    <locked commit>
    sha256(arch/arm64/configs/m2461_defconfig)
    sha256(tools/mz21/toolchain.lock.p10)
)
```

Changing any of source commit, config bytes or toolchain lock changes the ID.
The ID does not depend on the output path or the job count.

## Output

`O=` contains the normal kernel artifacts plus:

```
build.log            full raw build log (never truncated)
config               copy of the generated .config
versions.txt         identity: build id, source, config, lock, tool versions
BUILD-INFO.txt       exit code, timing, artifact presence, module counts
SHA256SUMS           sha256 of every artifact, log, config and module
modules.order        kbuild module order (at O= root)
modules.ko.list      every built .ko, sorted
source-id.txt        HEAD/source commit, case probe result, status
build-p10.sh         copy of the script that produced the build
toolchain.lock.p10   copy of the lock that produced the build
vmlinux              unstripped vmlinux (with DWARF4 + BTF)
arch/arm64/boot/Image
System.map
Module.symvers
```

## Source binding

Before building, the script verifies that the tracked source tree is identical
to the locked `source_commit` (`git diff` pathspec excludes `tools/mz21` so the
build tooling itself may be committed on top of the release tag). Any other
difference aborts the build unless `--allow-dirty` is passed, and
`--allow-dirty` is recorded in `source-id.txt`.

## Reproducibility boundary (measured)

Deterministic inputs: source commit, config bytes, toolchain binaries,
`KBUILD_BUILD_TIMESTAMP` (locked commit date), `KBUILD_BUILD_USER=mz21`,
`KBUILD_BUILD_HOST=p10`, `SOURCE_DATE_EPOCH` (commit epoch), `LC_ALL=C`,
`TZ=UTC`.

Two independent, measured sources make otherwise identical builds non-bit-identical:

1. **Parallel BTF encoding.** `scripts/pahole-flags.sh` appends `-j` for
   pahole >= 1.22, so BTF is encoded with one job per CPU. With pahole 1.25 the
   same input can produce a different `.BTF` on every run. Measured on one
   `vmlinux`: two runs give `.BTF` sizes 5502477 and 5502208; with `-j1` the
   same input always gives size 5497449 / sha256 `0d25435c...`. Since `.BTF` is
   an allocated section, its size change shifts every following symbol, so
   `System.map`, `Image`, `vmlinux` and all `.ko` differ, while `.text`,
   `.rodata`, `.data` and every `.debug_*` section stay byte-identical. ABI
   identity is unaffected: `Module.symvers`, `modules.order`,
   `modules.builtin` are identical in every build (and `Module.symvers` equals
   the published release asset).
   Remediation: build with `PAHOLE_FLAGS="--btf_gen_floats -j1"` when
   bit-identical output is required.

2. **Absolute output path.** `DW_AT_comp_dir` is the absolute `O=` path and is
   carried into DWARF `.debug_str` / `.debug_info` (both non-allocated). The
   same source built in `/work/p10/out/build-20694ee212fb` and `...-rerun`
   differs in `.debug_str` by exactly +6 bytes (the length of `-rerun`) and in
   `.debug_info` by 324 bytes. This changes `vmlinux` and the debug info inside
   every `.ko`, but not allocated sections, `Image` or `System.map`. BTF itself
   is path-independent: with `-j1` it encodes to the identical hash from both
   paths (verified). Keep `O=` fixed only when byte-identical `vmlinux`/`.ko`
   files are required.

Consequence for this entry: the provided script uses the kernel's default
`-j` for build speed, so two clean builds produce different `Image`/`System.map`
hashes; the phase report lists every difference and confirms that code, ABI and
module set are stable. `--out` and `-j` remain parameterised; neither affects
`build_id`.

## Failure policy

The script never hides a failure: `make`'s exit code is preserved as the script
exit code, the full log stays in `O=/build.log`, and the last 40 log lines are
echoed to stderr. Partial artifacts are still hashed so the failure can be
audited. A missing module source is reported by name and reason, not skipped.
