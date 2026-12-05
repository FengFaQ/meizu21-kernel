"""Apply a dtbo overlay to an FDT base with fdtoverlay/libufdt semantics and emit DTS.

Semantics implemented (libfdt fdt_overlay_apply order):
  1. delta = fdt_get_max_phandle(base)
  2. every overlay node phandle gets += delta
  3. every __local_fixups__ offset (intra-overlay phandle reference) gets += delta
  4. every __fixups__ reference is patched with the phandle of the *base* symbol,
     which also resolves each fragment's target = <0xffffffff> placeholder
  5. each fragment's __overlay__ is merged into its target node
     (same-name property overwritten in place, new properties/nodes appended)
  6. __fixups__ / __local_fixups__ are dropped; __symbols__ is regenerated
"""
import struct
from dtlib import Node, Fdt, strlist, cells

BIG = ">I"


class MergeError(Exception):
    pass


def _u32(val, off):
    return struct.unpack_from(BIG, val, off)[0]


def _put_u32(val, off, v):
    return val[:off] + struct.pack(BIG, v) + val[off + 4:]


def fragment_targets(ov, base, base_sym, pathmap):
    """Resolve every fragment's target placeholder to a base node path.

    Returns {fragment_name: base_node} and the set of patched (path, prop, off)."""
    targets = {}
    refs = []                                   # (node_in_ovl, prop_name, offset, value)
    fix = ov.root.child("__fixups__")
    if fix is None:
        return targets, refs
    ovpaths = ov.paths()
    for sym, val in fix.props:
        if sym not in base_sym:
            raise MergeError("__fixups__ symbol %r missing from base __symbols__" % sym)
        bpath = base_sym[sym]
        bnode = pathmap.get(bpath)
        if bnode is None:
            raise MergeError("symbol %r -> %r not present in base tree" % (sym, bpath))
        if bnode.phandle is None:
            raise MergeError("base node %r has no phandle (symbol %r)" % (bpath, sym))
        for ref in strlist(val):
            p, prop, off = ref.rsplit(":", 2)
            off = int(off)
            node = ovpaths.get(p)
            if node is None:
                raise MergeError("fixup path %r not found in overlay" % p)
            if prop == "target":
                targets[node.name] = bnode
            else:
                refs.append((node, prop, off, bnode.phandle))
    return targets, refs


def renumber(ov, delta):
    """Add delta to every overlay phandle and to every intra-overlay reference."""
    for node in ov.root.walk():
        for pn in ("phandle", "linux,phandle"):
            v = node.prop(pn)
            if v is not None and len(v) == 4:
                node.set_prop(pn, _put_u32(v, 0, _u32(v, 0) + delta))
    lf = ov.root.child("__local_fixups__")
    n = 0
    if lf is not None:
        lpaths = ov.paths()
        for frag in lf.children:
            # __local_fixups__/fragment@N mirrors fragment@N of the real tree
            real_frag = "/" + frag.name
            for node in frag.walk():
                if node is frag:
                    continue
                rel = node.path()[len(frag.path()):]
                oid = lpaths.get(real_frag + rel)
                if oid is None:
                    raise MergeError("local fixup mirrors missing node %r" % (real_frag + rel))
                for pn, pv in node.props:
                    target_val = oid.prop(pn)
                    if target_val is None:
                        raise MergeError("local fixup %s/%s has no matching property"
                                         % (oid.path(), pn))
                    for off in cells(pv) or []:
                        if off + 4 > len(target_val):
                            raise MergeError("local fixup offset out of range %s:%s:%d"
                                             % (oid.path(), pn, off))
                        target_val = _put_u32(target_val, off,
                                              _u32(target_val, off) + delta)
                        n += 1
                    oid.set_prop(pn, target_val)
    return n


def patch_refs(refs):
    for node, prop, off, val in refs:
        cur = node.prop(prop)
        if cur is None or off + 4 > len(cur):
            raise MergeError("fixup %s:%s:%d out of range" % (node.path(), prop, off))
        node.set_prop(prop, _put_u32(cur, off, val))


def merge_into(dst, src):
    """fdtoverlay node merge: overwrite same-name props in place, append the rest."""
    for pn, pv in src.props:
        dst.set_prop(pn, pv)
    for child in src.children:
        same = dst.child(child.name)
        if same is None:
            dst.add_child(child.clone(dst))
        else:
            merge_into(same, child)


def apply_overlay(base, ov, symbols_out=None):
    base_sym = {n: strlist(v)[0] for n, v in base.root.child("__symbols__").props}
    pathmap = base.paths()
    delta = max(base.by_phandle) if base.by_phandle else 0
    if delta < 0:
        delta = 0

    # symbols of the overlay point at /fragment@N/__overlay__/... paths
    ov_sym = {}
    if ov.root.child("__symbols__") is not None:
        ov_sym = {n: strlist(v)[0] for n, v in ov.root.child("__symbols__").props}

    targets, refs = fragment_targets(ov, base, base_sym, pathmap)
    local = renumber(ov, delta)
    patch_refs(refs)

    frags = [c for c in ov.root.children if c.name.startswith("fragment@")]
    applied = 0
    for frag in frags:
        if frag.name not in targets:
            raise MergeError("fragment %s has no resolvable target" % frag.name)
        body = frag.child("__overlay__")
        if body is None:
            raise MergeError("fragment %s has no __overlay__" % frag.name)
        merge_into(targets[frag.name], body)
        applied += 1

    # rebuild __symbols__: base symbols keep their original order, overlay-only
    # symbols are appended in the order the overlay lists them (dtc preserves
    # insertion order, which is what the stock 12.6 tree shows).
    merged = {}
    order = []
    for label, path in base_sym.items():
        merged[label] = path
        order.append(label)
    for label, path in ov_sym.items():
        hit = None
        for frag in frags:
            prefix = "/%s/__overlay__" % frag.name
            if path == prefix or path.startswith(prefix + "/"):
                tgt = targets[frag.name]
                rest = path[len(prefix):]
                base_path = tgt.path()
                hit = (base_path if base_path != "/" else "") + rest
                hit = hit or "/"
                break
        if hit is None:
            raise MergeError("overlay symbol %r path %r is not under a fragment" % (label, path))
        if label not in merged:
            order.append(label)
        merged[label] = hit

    # drop helper nodes from the output tree, append a fresh __symbols__
    for helper in ("__fixups__", "__local_fixups__"):
        n = base.root.child(helper)
        if n is not None:
            base.root.children.remove(n)

    # verification: every merged symbol path must exist
    paths = base.paths()
    missing = [(k, v) for k, v in merged.items() if v not in paths]
    symnode = base.root.child("__symbols__")
    base.root.children.remove(symnode)
    fresh = Node("__symbols__", base.root)
    for label in order:
        fresh.props.append((label, merged[label].encode() + b"\0"))
    base.root.add_child(fresh)

    stats = dict(delta=delta, applied=applied, local_fixups=local,
                 base_refs=len(refs), symbols=len(merged),
                 missing_symbol_paths=len(missing), max_phandle=max(
                     [n.phandle for n in base.root.walk() if n.phandle is not None] or [0]))
    return stats, missing
