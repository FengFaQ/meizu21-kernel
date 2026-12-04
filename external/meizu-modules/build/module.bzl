# SPDX-License-Identifier: GPL-2.0-only

load("//build/kernel/kleaf:kernel.bzl", "ddk_module")

def meizu_ddk_module(name, out, srcs, includes = []):
    ddk_module(
        name = name,
        out = out,
        srcs = srcs,
        includes = includes,
        kconfig = "Kconfig",
        defconfig = "pineapple_gki.config",
        kernel_build = "//common:kernel_aarch64",
        deps = ["//common:all_headers"],
    )
