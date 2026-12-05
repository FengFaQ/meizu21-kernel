# 关于本目录中缺失的预编译文件
#
# 本仓库坚持「仅源码」原则（见根目录 README「本仓库明确不包含的内容」），
# 因此这里不提交以下二进制 blobs。它们会在 CI 的 build-recovery.yml 工作流里，
# 于构建时从上游设备树仓库 adontoo/device_meizu_m2461-twrp（twrp-16 分支）
# 自动下载补齐：
#
#   prebuilt/kernel                                  33,892,864 B  预编译内核 Image
#   recovery/root/system/bin/busybox                  2,149,248 B
#   recovery/root/system/bin/lshal                      204,240 B
#   recovery/root/system/etc/event-log-tags              37,818 B
#   recovery/root/system/etc/task_profiles.json          16,625 B
#   recovery/root/system/etc/twrp.flags                   4,439 B
#   recovery/root/system/etc/ueventd.rc                   3,164 B
#   recovery/root/system/lib64/*.so                    (若干 HAL 动态库)
#   recovery/root/vendor/...                            (vendor 二进制/固件)
#
# 本地构建（不走 CI）时，请先自行克隆上游设备树并复制这些文件到对应路径，
# 或直接让 TARGET_PREBUILT_KERNEL 指向你自编内核产出的 Image。
#
# 说明：recovery 镜像自身的内核（prebuilt/kernel）独立于本仓库的 AK3 内核。
# TWRP/recovery 需要一个能启动 recovery ramdisk 的最小内核；上游设备树
# 提供的 prebuilt/kernel 即为此用途，也可替换为本仓库 build-kernel.yml
# 产出的 Image（需保证 cmdline/ramdisk 兼容）。
