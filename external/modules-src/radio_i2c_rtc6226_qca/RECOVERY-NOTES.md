# radio_i2c_rtc6226_qca 源码来源与构建说明

## 1. 来源（verbatim vendor drop，未改一行）

| 项 | 值 |
|---|---|
| 上游项目 | `clo/la/platform/vendor/qcom-opensource/bt-kernel`（Qualcomm bt-kernel，`rtc6226/` 目录）|
| 取得镜像 | `https://github.com/C1014/android_kernel_oneplus_sm8650-modules` |
| 分支 / commit | `16.2` / `b2b6a7fcfef2d0a12d731858e6979fb380dec235`（2025-12-03，`Revert "input/synaptics_hbp: high touch rate 333/500hz->250hz"`）|
| 目录 | `qcom/opensource/bt-kernel/rtc6226/` |

为什么用 OnePlus 镜像：Meizu 公开源码树（`meizu-8650-kernel` 组织 29 个仓库 +
`kernel_manifest/seventeen/meizu_21_pro.xml`）**不包含** fm-radio / rtc6226 源码；
容器内 `/work/vendor/**`、`/work/mz-kernel`、`/work/mz-6125` 全盘 grep `rtc6226`
也**没有**源码。Meizu GPL 发布只含 `bt-kernel` 的 slimbus/btpower 部分，FM 驱动
（`vendor/qcom/opensource/fm-radio` 一线）未随包发布。OnePlus SM8650 的
`bt-kernel` 镜像保留了 Qualcomm 原样的 `rtc6226/`，且与 ROM 二进制完全对齐
（见 §4）。

## 2. 文件（sha256 与 commit blob 一致）

| 文件 | commit blob | sha256 |
|---|---|---|
| `radio-rtc6226-common.c` | `98cbfbfc0e1e84c92515cf234a61e3c0b25c5cb9` | `8f8e28a9ba232962ae4403043a755c31ea689ad38feed9dc3fb50e6f01e9e2b8` |
| `radio-rtc6226-i2c.c` | `4e688bfa858eb0ee77b0249c42935ff5359e732d` | `71f76e508d512cdd654706b4b35ec765cdff955c95d7027db423140615524cb3` |
| `radio-rtc6226.h` | `19d5cb48d467d0f950748607afe4d2e411c06c4a` | `41e6a3c2ff96a41f75fa86a78ff1fcce97f1a3617d0454d99b443f8af37b74cc` |
| `Kconfig`（仅参考，不参与 M= 构建） | `7bc68d747d219c4d7103a683fd9bff1880a2e432` | `4c5069a529e85527363729f87d56d846c047418112aca1fbc5f1a6f3c6b4a371` |

镜像原始 `Makefile` 未复制，功能等价内容在本目录 `Kbuild`，区别只有对象链接顺序
（见 §3）。

## 3. Kbuild 与链接顺序

上游 `Makefile`：

```
radio-i2c-rtc6226-qca-objs := radio-rtc6226-i2c.o radio-rtc6226-common.o
```

本目录 `Kbuild` 改为：

```
radio-i2c-rtc6226-qca-objs := radio-rtc6226-common.o radio-rtc6226-i2c.o
```

理由（实测，不是猜测）：按镜像原顺序构建时 53/53 个函数仍逐字节相同
（20,964/20,964 B），但 `.text` 有 19,358/21,144 B 不同——ROM `.text` 以
`rtc6226_q_event` / `rtc6226_set_freq` / `rtc6226_scan`（common.o）开头，
镜像顺序把 `rtc6226_get_register`（i2c.o）排在最前。把 common.o 放前、
i2c.o 放后重链后，`.text`/`.rodata`/`.rodata.str1.1`/`.data`/`__versions`
等 20 个 `SHF_ALLOC` 非空节全部 sha256 相同，仅 `.note.gnu.build-id` 不同。
这是链接顺序差异，不是源码差异；源文件一行未改。

## 4. 构建

```sh
docker cp 05-modules/radio_i2c_rtc6226_qca/. mz21-ack1:/work/rtc6226/src/
docker exec mz21-ack1 /bin/sh /work/rtc6226/radio_i2c_rtc6226_qca.sh
```

关键选项：`ARCH=arm64 LLVM=1 LLVM_IAS=1 -j2`、`CONFIG_DEBUG_INFO_BTF_MODULES=`、
无 `KBUILD_EXTRA_SYMBOLS`（79 个导入全部由内核树 `Module.symvers` 解析）、
无任何 `-Wno-*`。两次干净构建均为 0 warning，strip 后 sha256 相同：

| 产物 | 大小 | sha256 |
|---|---:|---|
| `radio-i2c-rtc6226-qca.ko`（含 DWARF） | 946,048 B | `7d5c8de963e86ddf8640e530ea69b6fda282f1170584537b01964df81c472ab0` |
| `build_radio-i2c-rtc6226-qca.ko`（llvm-strip --strip-debug） | 84,424 B | `69c1f00ad95e76b4fd1e1a07d6c9a11849eb8b08d0e0be13e0fd276dc4e6b070` |

## 5. 与 ROM 的对齐（摘要，完整数字见 07-verify/REBUILD-radio_i2c_rtc6226_qca.md）

- 导出 0/0（A2 N/A）；导入 79/79 名字 + CRC 位级一致，缺 0 多 0。
- 同名函数 53/53，逐字节相同 20,964/20,964 B = 100.00%。
- `SHF_ALLOC` 非空节 20/21 SAME，唯一 DIFF 为 `.note.gnu.build-id`（36 B）。
- 可加载映像 38,766/38,766 B，差异 0 B；整文件 1,406 B 不同，全部落在
  `.note.gnu.build-id`(20) / `.symtab`(212) / `.strtab`(1,174)（`__UNIQUE_ID`
  编号 +2）。
