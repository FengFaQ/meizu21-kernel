"""Shared FDT / DTS helpers for the Flyme 12.7 device-tree rebuild."""
import struct

FDT_MAGIC = 0xD00DFEED


class Node:
    __slots__ = ("name", "props", "children", "parent", "phandle")

    def __init__(self, name, parent=None):
        self.name = name
        self.props = []           # [(name, bytes)]
        self.children = []
        self.parent = parent
        self.phandle = None

    def prop(self, name):
        for n, v in self.props:
            if n == name:
                return v
        return None

    def set_prop(self, name, val):
        for i, (n, _) in enumerate(self.props):
            if n == name:
                self.props[i] = (n, val)
                return
        self.props.append((name, val))

    def del_prop(self, name):
        self.props = [(n, v) for n, v in self.props if n != name]

    def child(self, name):
        for c in self.children:
            if c.name == name:
                return c
        return None

    def add_child(self, node):
        node.parent = self
        self.children.append(node)
        return node

    def path(self):
        if self.parent is None:
            return "/"
        p = self.parent.path()
        return (p if p != "/" else "") + "/" + self.name

    def walk(self):
        yield self
        for c in self.children:
            yield from c.walk()

    def clone(self, parent=None):
        n = Node(self.name, parent)
        n.props = list(self.props)
        n.phandle = self.phandle
        for c in self.children:
            n.children.append(c.clone(n))
        return n


class Fdt:
    def __init__(self, data):
        self.data = bytes(data)
        (self.magic, self.totalsize, self.off_struct, self.off_strings,
         self.off_rsvmap, self.version, self.last_comp, self.boot_cpu,
         self.size_strings, self.size_struct) = struct.unpack_from(">10I", self.data, 0)
        if self.magic != FDT_MAGIC:
            raise ValueError("bad fdt magic %#x" % self.magic)
        self.memreserve = []
        self._parse_rsvmap()
        self.root = self._parse()
        self.by_phandle = {}
        for n in self.root.walk():
            for pn in ("phandle", "linux,phandle"):
                v = n.prop(pn)
                if v is not None and len(v) == 4:
                    n.phandle = struct.unpack(">I", v)[0]
                    self.by_phandle[n.phandle] = n

    def _parse_rsvmap(self):
        pos = self.off_rsvmap
        while True:
            addr, size = struct.unpack_from(">QQ", self.data, pos)
            pos += 16
            if addr == 0 and size == 0:
                break
            self.memreserve.append((addr, size))

    def _parse(self):
        d = self.data
        strs = d[self.off_strings:self.off_strings + self.size_strings]
        pos = self.off_struct
        root = None
        cur = None
        while True:
            (tok,) = struct.unpack_from(">I", d, pos)
            pos += 4
            if tok == 1:                        # FDT_BEGIN_NODE
                end = d.index(b"\0", pos)
                name = d[pos:end].decode("utf-8", "replace")
                pos = (end + 4) & ~3
                n = Node(name, cur)
                if cur is None:
                    root = n
                else:
                    cur.children.append(n)
                cur = n
            elif tok == 2:                      # FDT_END_NODE
                cur = cur.parent
            elif tok == 3:                      # FDT_PROP
                length, nameoff = struct.unpack_from(">II", d, pos)
                pos += 8
                val = d[pos:pos + length]
                pos += (length + 3) & ~3
                end = strs.index(b"\0", nameoff)
                cur.props.append((strs[nameoff:end].decode("utf-8", "replace"), val))
            elif tok == 4:                      # FDT_NOP
                continue
            elif tok == 9:                      # FDT_END
                break
            else:
                raise ValueError("unknown fdt token %#x" % tok)
        return root

    def paths(self):
        return {n.path(): n for n in self.root.walk()}


# ---------------------------------------------------------------- formatting

def cells(val):
    if val is None or len(val) % 4:
        return None
    return list(struct.unpack(">%dI" % (len(val) // 4), val))


def strlist(val):
    if not val:
        return []
    return [p.decode("utf-8", "replace") for p in val.rstrip(b"\0").split(b"\0")]


def is_string(val):
    """dtc's dtb->dts string test, fitted against the shipped 12.6 DTS.

    The value must end with NUL and consist of non-empty printable-ASCII segments.
    Agreement with dtc over all 22,271 properties of dt/m2461-flyme12.6-v2.dts is
    22,258; the 13 exceptions are values dtc happened to spell as a string where the
    bytes are identical either way (`"\0/]"` == `<0x002f5d00>`), so the rendered
    spelling never changes the compiled bytes.
    """
    if not val or val[-1] != 0:
        return False
    for seg in val[:-1].split(b"\0"):
        if not seg:
            return False
        if not all(0x20 <= b <= 0x7E for b in seg):
            return False
    return True


def fmt_val(val):
    """dtc `-O dts` style rendering of a property value."""
    if len(val) == 0:
        return None                       # bare `prop;`
    if is_string(val):
        return '"%s"' % escape_string(val)
    c = cells(val)
    if c is not None:
        return "<%s>" % " ".join("0x%02x" % x for x in c)
    return "[%s]" % " ".join("%02x" % b for b in val)


_ESC = {0x07: "\\a", 0x08: "\\b", 0x09: "\\t", 0x0A: "\\n", 0x0B: "\\v",
        0x0C: "\\f", 0x0D: "\\r", 0x22: '\\"', 0x5C: "\\\\"}


def escape_string(val):
    out = []
    for b in val[:-1]:                    # drop the dtc-terminator NUL
        if b == 0:
            out.append("\\0")
        elif b in _ESC:
            out.append(_ESC[b])
        elif 0x20 <= b < 0x7F:
            out.append(chr(b))
        else:
            out.append("\\x%02x" % b)
    return "".join(out)


def show(val):
    s = fmt_val(val)
    return s if s is not None else "(empty)"
