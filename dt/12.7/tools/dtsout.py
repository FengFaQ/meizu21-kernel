"""Render a parsed FDT tree back to dtc-style DTS text (dtc 1.7.0 -O dts look)."""
import struct
from dtlib import Node, strlist, cells, is_string, escape_string

IDENT = "\t"


def _quote(val):
    return '"%s"' % escape_string(val)


def _all_zero(val):
    return len(val) > 0 and not any(val)


def fmt_prop(name, val):
    if len(val) == 0:
        return "%s;" % name
    # An all-NUL cell array parses as a string but dtc/the stock tree renders it
    # as cells; keep 12.6 style (`qcom,board-id = <0x00 0x00>`).
    if is_string(val) and not (_all_zero(val) and len(val) % 4 == 0):
        return "%s = %s;" % (name, _quote(val))
    c = cells(val)
    if c is not None:
        return "%s = <%s>;" % (name, " ".join("0x%02x" % x for x in c))
    return "%s = [%s];" % (name, " ".join("%02x" % b for b in val))


def render(node, depth=1, out=None):
    """Emit one node: properties first, then children, no blank lines between siblings."""
    if out is None:
        out = []
    pad = IDENT * depth
    if depth == 0:
        out.append("/ {")
    else:
        out.append("%s%s {" % (pad, node.name))
    for name, val in node.props:
        out.append("%s%s%s" % (pad, IDENT, fmt_prop(name, val)))
    if node.children:
        for child in node.children:
            render(child, depth + 1, out)
    out.append("%s};" % pad)
    return out


def render_body(root):
    """The inside of `/ { … };` — root properties, then every child subtree."""
    out = []
    for name, val in root.props:
        out.append("%s%s" % (IDENT, fmt_prop(name, val)))
    for child in root.children:
        render(child, 1, out)
    return "\n".join(out)


def render_root(root):
    lines = ["/dts-v1/;", "", "/ {"]
    for name, val in root.props:
        lines.append("%s%s" % (IDENT, fmt_prop(name, val)))
    for child in root.children:
        render(child, 1, lines)
    lines.append("};")
    return "\n".join(lines) + "\n"
