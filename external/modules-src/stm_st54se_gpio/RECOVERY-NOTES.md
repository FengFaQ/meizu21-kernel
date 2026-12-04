# stm_st54se_gpio 源码来源与构建说明

## 1. 来源（verbatim，未改一行）

| 项 | 值 |
|---|---|
| 模块 | `stm_st54se_gpio.ko`（`ST54SPI GPIO driver`，ROM vendor_dlkm）|
| 上游仓库 | `platform/vendor/st/opensource/eSE-driver`（ST54 Android eSE driver）|
| 可获取镜像 | `https://github.com/fairphone-mirror/platform_vendor_st_opensource_eSE-driver` |
| 分支 | `odm/rc/target/15/fp6` |
| commit | `005f7e869465808523e2a563bc9271880a392395`（2023-10-11，`stm_st54se_gpio driver module for sun target`）|
| `st54spi_gpio.c` blob | `884400c48870f5a9a26ce5462b8147a06f9293e2`（9,156 B）|
| `Kbuild` blob | `d819a0d3ef2a50755f2ba08f9f4995978d4bb08d`（124 B）|
| 本地 sha256 | `st54spi_gpio.c` = `7731d21ba7dc7f4745b56b2828a6ab9bb22ee2ced56c4cc564671f4deefc6057`；`Kbuild` = `04f1fe14f7e0a813708ed30371a37f72ffa44b97c1c45fbaadbe5101f0366dc2` |

容器 `/work/vendor/**` 与内核树内**没有** ST eSE/NFC 源码（`/work/vendor` 无
`vendor_st_opensource_*`）。本模块源码取自上述公开镜像；该镜像是 Fairphone Gerrit
`platform/vendor/st/opensource/eSE-driver` 的只读镜像，`git ls-remote` 可达。
上游 CodeLinaro `clo/la/platform/vendor/st/opensource/eSE-driver` 同样可达
（HTTP 200），但未提供匿名 raw 下载，故按 GitHub 镜像固定 commit/blob。

## 2. 版本判定

`st54spi_gpio.c` 在镜像中的 8 个历史 commit 里，ROM 可观测特征排除了 2024 年以后的版本：

| commit | 日期 | 与 ROM 的关系 |
|---|---|---|
| `8386c4075d7d` | 2025-02-28 | 新增 `device_name`/`strscpy`，ROM 无（无 `strscpy`/`device_get_match_data` 导入）|
| `0ef37be2c79f` | 2025-01-20 | 新增按平台设置设备节点名，同上 |
| `3d9ecb770706` | 2024-04-12 | 新增 `usleep_range(3000,3001)` 与 `spi_nreset`，ROM 无 `usleep_range` 导入、无该字符串 |
| **`005f7e869465`** | **2023-10-11** | **选中：字符串/函数/数据布局与 ROM 全部一致** |
| `23d923460c67` | 2022-02-25 | 与选中版仅差 `linux/version.h` include、6.3 `class_create` 条件编译与版权行；6.1 下 codegen 相同 |
| `f6d90e1536b4` | 2022-02-02 | 同上（更早一版）|
| `39e260bdf00a` | 2021-11-16 | 尚无 `ESE_CONF_GPIO_OPEN_RELEASE`（open/release 无 GPIO 操作），ROM 不符 |
| `dc79738ad39e` | 2021-11-03 | 初版，不符 |

选 `005f7e869465`（2024 年改动之前的最后一版）。未改一行；ROM `.ko` 的
`.symtab` 函数名、尺寸、`.rodata` 结构、26 条字符串、`__versions` 与构建结果逐一相同。

## 3. 与 `stm_nfc_i2c` 的关系

两者同属 ST 的 Android NFC/eSE 开源家族，但**不是同一源码目录**：

- `stm_st54se_gpio` ← `vendor/st/opensource/eSE-driver`（本模块）
- `stm_nfc_i2c` ← `vendor/st/opensource/driver`（`nfc/st21nfc.c`）

没有共享的文件，也没有共享的 `Kbuild`；仅共用同一套 ST 授权头与构建模型。
本目录只交付 `stm_st54se_gpio`。

## 4. 构建

```sh
docker cp 05-modules/stm_st54se_gpio/. mz21-ack1:/work/st54/src/
docker exec mz21-ack1 /bin/sh /work/st54/stm_st54se_gpio.sh
```

关键选项：`ARCH=arm64 LLVM=1 LLVM_IAS=1 -j2`、`CONFIG_DEBUG_INFO_BTF_MODULES=`
（ROM 的 vendor DLKM 无 `.BTF`）。`Kbuild` 原样保留 vendor 的
`-Wno-misleading-indentation`；本树/本编译器实测**不加该开关也是 0 warning**
（`/work/st54/logs/build3-nowarn.log`，`.text`/节/重定位与加开关的构建一致），
保留它只为与上游文件逐字节一致。结果：**0 warning**；strip 后 **20,648 B**，与 ROM 同尺寸；
除 `.note.gnu.build-id` 20 B 外整文件逐字节相同。
