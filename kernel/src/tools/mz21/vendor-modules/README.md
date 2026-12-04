# vendor-modules — 同一干净构建的厂商模块接入清单（P10 R1）

本目录只放**清单**，不放任何 `.ko`、不放预编译物。

- `PINNED.tsv` — 375 个可接入模块（来自 `40-phase10/vendor-closure/INTEGRATION-CANDIDATE.csv` 的
  375 条候选），每条绑定「模块 / 仓库 / commit / 构建目录 / 期望产物 / 配置项」。
- `verify-pinned.sh` — 只读核对某个 `O=` 构建目录与本清单是否一致（不触发构建）。

## 口径

- 入选条件（全部满足）：原始源码可得（`PRESENT`/`CLOSED-DELTA`）、许可可核验、commit 为 40 位 sha、
  有独立构建证据、非重建源产物、非 `PREBUILT`、运行时无 `GAP`。
- 375 = 321 条树内（`kind=in-tree`，`android_kernel_meizu_sm8650@b6abd4b7b`，源文件均已被
  `git ls-files` 跟踪）+ 54 条外部仓（`kind=external`，audio-kernel-ar/securemsm/touch/bt-kernel/…）。
- **不声明 ROM 二进制等价**。等价性以 `40-phase10/vendor-closure/IDENTITY-472.csv` 的
  `rom_identity_status` 为准（多数为 `UNVERIFIED`/`ABI-PARTIAL`）。
- 未入选的 97 条及原因见 `40-phase10/vendor-closure/EXCLUDED-CANDIDATES.csv`。

## build-p10.sh 如何消费

`tools/mz21/build-p10.sh` 只构建**本树**（`--src` 指向的 `android_kernel_meizu_sm8650`），
因此它直接覆盖的是 `kind=in-tree` 的 321 行：

```sh
# 1) 干净构建（与本清单锁定的同一 commit / defconfig）
tools/mz21/build-p10.sh --config arch/arm64/configs/m2461_defconfig --out ../out/build-r1

# 2) 只读核对：期望产物是否都在、sha 是否与 SHA256SUMS 一致、配置项是否为 m/y
tools/mz21/vendor-modules/verify-pinned.sh ../out/build-r1
```

`verify-pinned.sh` 检查三项：

1. `O=/<expected_artifact>` 存在且在 `modules.ko.list` 中；
2. `O=/SHA256SUMS` 里该产物的 sha256 与实际文件一致；
3. `config_fragment`（如 `CONFIG_6LOWPAN`）在 `O=/.config` 中为 `m`/`y`
   （`config_in_defconfig=check:*` 的行仅提示人工确认，例如组合模块的副开关）。

`kind=external` 的 54 行**不由 build-p10.sh 构建**：它们来自独立厂商仓，构建命令见
`40-phase10/vendor-closure/INTEGRATION-CANDIDATE.csv` 的 `build_command` 列与
`40-phase10/vendor-closure/evidence/build/COMMANDS.txt`；本清单只负责钉住 repo/commit/期望产物，
避免再出现"来源不明的预编译 ko 进镜像"。

外部产物入账必须走统一构建收据（`tools/mz21/build-receipt.py`，schema v2）：
把外部 `.ko` 与其**同批** `Module.symvers` 写进 `--external-manifest`（列
`module,repo,commit,ko_path,symvers_path,build_dir,batch,license`），收据会校验
`symvers` 的 sha256 与树内 `artifacts.symvers` 一致、ko 的 vermagic 等于树内
`kernel_release`、且 module 不与树内 `modules.order` 重名。用法与示例见
`tools/mz21/README.md` 的「构建收据」一节。

## 重新生成

```sh
# 宿主机，需先按 40-phase10/vendor-closure/evidence/r1/REPRODUCE-R1.md 采证
python3 -I 40-phase10/vendor-closure/scripts-r1/gen_pinned.py   # → PINNED.tsv
```

## 边界

- 本清单不改变 `mz-6125` 历史树，也不引入任何二进制；
- 构建执行与否由后续授权决定（Codex 尚未授权全量构建/刷写/发布）；
- 树内 321 行只保证「在该 commit 的 defconfig 下可构建」，不保证与 ROM 逐字节相同。
