# vl53l1 — stock-parity audit (Flyme 12.6.0, M2461)

Status: **no functional change required / hardware not enabled on M2461**.

The vendor `vendor_dlkm/vl53l1.ko` reports `.text` = 174,720 B / 635
functions while the rebuilt module reports 154,616 B / 616 functions.  The
25-symbol delta is **not** missing source: every omitted symbol is present in
this tree and is either a `static` helper that the rebuild compiler inlined or
a helper reached only through the `USE_CAMERA_CCI` / PM configuration split.

Evidence:

* `cci_write()` is `static int cci_write(...)` in `stmvl53l1_i2c.c` under
  `#ifndef USE_CAMERA_CCI`; it is called only by `cci_read()` and
  `cci_write_byte()/cci_write_array()`, so `-O2` folds it into its callers.
* `ctrl_param_crosstalk_enable()`, `ctrl_param_distance_mode()`,
  `ctrl_param_dmax_mode()`, `ctrl_param_dmax_reflectance()` and the other
  `ctrl_param_*` setters live in `stmvl53l1_module.c`; they are reached from
  the ioctl `switch` and are inlined the same way when small.
* The stock symbol list (recovered with the AArch64 objdump) still carries
  those names because the vendor build kept them out of line; the source
  semantics are identical.  Forcing `noinline` would only cosmetically match
  the symbol table and is deliberately not done.

Device tree:

* `dt/m2461-flyme12.6-v2.dts` contains **no** `vl53l1` / `stmvl53l1`
  compatible node and no `st,*vl53l1*` property.  The only TOF mention is the
  `pm8550_rear_tof_therm` thermal zone.  The laser/proximity driver is
  therefore not instantiated on M2461: there is no hardware consumer for the
  25 inlined helpers.
* `vl53l1.ko` in the stock image is a vendor_dlkm payload shipped for other
  boards; it is not bound by this DTB.

Conclusion: apply no code change.  `0002-vl53l1-stock-parity.patch` records
this audit so the delta is accounted for instead of being mistaken for a
build defect.
