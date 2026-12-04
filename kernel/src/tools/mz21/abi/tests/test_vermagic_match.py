#!/usr/bin/env python3
"""vermagic 首 token 匹配的单元测试（v2 收据 EXT-VERMAGIC 回归）。"""
import importlib.util, sys
spec = importlib.util.spec_from_file_location("build_receipt", "tools/mz21/build-receipt.py")
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
rel = "6.1.25-00015-g0a35bde9da24"
cases = [
    (rel + " SMP preempt mod_unload modversions aarch64", rel, True),
    (rel, rel, True),
    ("6.1.24-00015-gdeadbeef SMP preempt mod_unload modversions aarch64", rel, False),
    ("UNKNOWN", rel, False),
    ("", rel, False),
]
bad = 0
for vm, r, want in cases:
    got = m.vermagic_matches(vm, r)
    ok = (got == want)
    print(("PASS" if ok else "FAIL"), "vermagic_matches(%r, %r) -> %r want %r" % (vm, r, got, want))
    bad += 0 if ok else 1
print("RESULT:", "PASS" if bad == 0 else "FAIL")
sys.exit(0 if bad == 0 else 2)
