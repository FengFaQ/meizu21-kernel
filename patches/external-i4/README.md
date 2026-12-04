# I4 外部工作区增量补丁 / I4 External Worktree-Delta Patches

> **语言 / Language**: [简体中文](#简体中文) · [English](#english)（中文为首选语言 / Chinese primary）

---

## 简体中文

本目录归档了历史 I4 工作区中曾未并入外部源码树的两份增量补丁。当前开源发布树的 `external/graphics-kernel` 与 `external/video-driver` **均已合入这两份补丁**（并在 486 模块零缓存冷构建 v2 中实编通过），本目录保留原始补丁文件以供审计追溯。

| 补丁文件 | 目标目录 | SHA-256 |
| --- | --- | --- |
| `0014-graphics-worktree-delta.patch` | `external/graphics-kernel` | `517f32f4cf64896b67ec93331e39cbfa7ec962f815c535f706e52a985cfaa20d` |
| `0015-video-worktree-delta.patch` | `external/video-driver` | `6fda941a77d46eaa34c27a5a3e6a2dd90be561c3cedd2d5cceba7ad63aefe154` |

校验方式：

```sh
sha256sum -c MANIFEST.sha256
```

所有补丁均经过无个人路径扫描（0 命中）并保留完整原始上下文。

---

## English

This directory archives the two historical I4 external worktree-delta patches. Both patches are **already applied** to `external/graphics-kernel` and `external/video-driver` in this published source tree (and verified in the 486-module zero-cache cold build v2); the raw patch files are retained here for provenance and auditability.

| Patch | Target Directory | SHA-256 |
| --- | --- | --- |
| `0014-graphics-worktree-delta.patch` | `external/graphics-kernel` | `517f32f4cf64896b67ec93331e39cbfa7ec962f815c535f706e52a985cfaa20d` |
| `0015-video-worktree-delta.patch` | `external/video-driver` | `6fda941a77d46eaa34c27a5a3e6a2dd90be561c3cedd2d5cceba7ad63aefe154` |

Verify checksums:

```sh
sha256sum -c MANIFEST.sha256
```

Both patches passed personal-path scanning with 0 hits and preserve full source context.
