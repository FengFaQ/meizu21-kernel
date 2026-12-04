# bt_fm_slim 源码来源与构建说明

## 1. 来源（verbatim vendor drop，未改一行）

| 项 | 值 |
|---|---|
| 仓库 | `https://git.codelinaro.org/clo/la/platform/vendor/qcom-opensource/bt-kernel` |
| 项目 ID | 51179（`clo/la/platform/vendor/qcom-opensource/bt-kernel`）|
| commit | `1408642d4f5ab4db2b474bedb06f03ffe879f537` |
| commit 日期/标题 | 2023-08-17，"Revert \"Request to suspend after all ports are closed\"" |
| `slimbus/` tree | `cb592611554fa68734d63741052be4e7a4be26fc` |
| 可达 tag（示例）| `BTFM.LA.1.0.r1-04800-pakala.0` … `BTFM.LA.1.0.r1-07900-pakala.0` |

容器内 `/work/vendor/**` 与镜像内均**没有** bt-kernel 源码（`grep -rl btfm_slim_*`
只命中 `audio-kernel-ar` 的 dailink 引用与 `mz-kernel/drivers/bluetooth/btpower.c`）；
本模块源码从 Qualcomm 官方公开 Git（CodeLinaro）取得，按“ROM `.symtab`
函数名/尺寸 1:1 命中”选定 commit（见 `07-verify/REBUILD-bt_fm_slim.md` §2）。

## 2. 文件（sha256 与 commit blob 一致）

| 文件 | commit blob | sha256 |
|---|---|---|
| `slimbus/btfm_slim.c` | `436008a93bcc3178e52646049a14c23f7dc90552` | `9becac2a196db40778ed9a3bf035aa4b32345f097050b70c45f3063c263fde1c` |
| `slimbus/btfm_slim.h` | `632710dcfdcf132b736f4ec1e326dcd80216dd03` | `22a503433d71cc593d1edf3248b0784654ee53139b66fd1d28802399480e5537` |
| `slimbus/btfm_slim_codec.c` | `c530ef652bf18834d6e1c23150e133b83c990c1c` | `29bc6c448b6705bf15956b4d883a49a766397caf291d4309e08728813b367572` |
| `slimbus/btfm_slim_slave.c` | `fb4493eff289f92e178b120d10d334844aa682d5` | `f959bc85c4013bec316518cac1d13fc7775278230dfa15b9787d6dec2ae78d36` |
| `slimbus/btfm_slim_slave.h` | `3eb0ff8f9d58765b4a395b6caa079e7163c13a9e` | `a9bf92012b5d5b8b08c7d169753927aa1ae28e81f5f9ef31afeff947f627df05` |
| `slimbus/btfm_slim_hw_interface.h` | `371bf890bcd20f3cd63f6854f7bc2f729415be9d` | `286b89aa1bc5995302db6e34e24947e6a8588a2d1ece1c3559fc24acc6315146` |
| `include/btpower.h` | `29b588781947098c72dd15ab2db5b5fe6788ca5a` | `df2f656a69196e175062c0cb8ecf70164c623794d6bd4bb25b17c8bbde6be090` |

`btfm_slim_hw_interface.c` **未编译**：ROM 走 `CONFIG_BTFM_SLIM`（ALSA codec）
分支，模块对象固定为 `btfm_slim.o btfm_slim_codec.o btfm_slim_slave.o`。

## 3. providers

| 文件 | 来源 | 用途 |
|---|---|---|
| `providers/slimbus.symvers` | 自建 `/work/mz-6125/drivers/slimbus/slimbus.ko`（28 条导出，`scripts/p2c/mksymvers.py` 解析）| 本模块用其中 10 条；CRC 10/10 与 ROM `__versions` 相同 |
| `providers/btpower.symvers` | ROM `btpower.ko` 的 `__ksymtab/__kcrctab`（2 条真实导出值）| `btpower` 尚未重建；边界见 `07-verify/PROVIDER-SYMVERS-PROVENANCE.md`。未写入内核树 `Module.symvers` |

## 4. 构建

```sh
docker cp 05-modules/bt_fm_slim/. mz21-ack1:/work/btfm/src/
docker exec mz21-ack1 /bin/sh /work/btfm/bt_fm_slim.sh
```

关键选项：`ARCH=arm64 LLVM=1 LLVM_IAS=1 -j2`、`CONFIG_DEBUG_INFO_BTF_MODULES=`、
`-DCONFIG_BTFM_SLIM=1`、`KBUILD_EXTRA_SYMBOLS=providers/{slimbus,btpower}.symvers`、
`-Wno-format-insufficient-args -Wno-implicit-fallthrough`（仅源码文本诊断，codegen 不变）。
结果：0 warning；剥离后 46,120 B，ROM 与 BUILD 函数体 31/31 逐字节相同。
