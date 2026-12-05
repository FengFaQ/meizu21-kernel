"""Serialize a parsed FDT tree back to a valid flattened device tree blob."""
import struct

FDT_MAGIC = 0xD00DFEED
FDT_BEGIN_NODE = 1
FDT_END_NODE = 2
FDT_PROP = 3
FDT_NOP = 4
FDT_END = 9


def _pad4(b):
    return (b + 3) & ~3


def serialize(root, memreserve=(), version=17, last_comp=16, boot_cpu=0,
              strings_blob=None, nameoff=None, pad_to=None):
    """Build an FDT blob.

    strings_blob/nameoff let a caller reuse an existing string table verbatim
    (used to prove byte-identical round-tripping of a factory blob).
    """
    if strings_blob is None:
        order = []
        seen = {}
        for node in root.walk():
            for name, _ in node.props:
                if name not in seen:
                    seen[name] = len(order)
                    order.append(name)
        blob = bytearray()
        offs = {}
        for name in order:
            offs[name] = len(blob)
            blob += name.encode() + b"\0"
        strings_blob = bytes(blob)
    else:
        offs = nameoff or {}

    struct_block = bytearray()

    def emit(node, is_root=False):
        struct_block.extend(struct.pack(">I", FDT_BEGIN_NODE))
        nm = b"" if is_root else node.name.encode()
        struct_block.extend(nm + b"\0")
        while len(struct_block) % 4:
            struct_block.extend(b"\0")
        for name, val in node.props:
            struct_block.extend(struct.pack(">III", FDT_PROP, len(val), offs[name]))
            struct_block.extend(val)
            while len(struct_block) % 4:
                struct_block.extend(b"\0")
        for child in node.children:
            emit(child)
        struct_block.extend(struct.pack(">I", FDT_END_NODE))

    emit(root, True)
    struct_block.extend(struct.pack(">I", FDT_END))

    rsv = bytearray()
    for addr, size in memreserve:
        rsv.extend(struct.pack(">QQ", addr, size))
    if not memreserve:
        rsv.extend(struct.pack(">QQ", 0, 0))

    off_rsvmap = 40
    off_struct = off_rsvmap + _pad4(len(rsv))
    off_strings = off_struct + len(struct_block)
    totalsize = off_strings + len(strings_blob)
    if pad_to:
        totalsize = pad_to

    hdr = struct.pack(">10I", FDT_MAGIC, totalsize, off_struct, off_strings,
                      off_rsvmap, version, last_comp, boot_cpu,
                      len(strings_blob), len(struct_block))
    out = bytearray(hdr)
    out.extend(rsv)
    while len(out) < off_struct:
        out.extend(b"\0")
    out.extend(struct_block)
    out.extend(strings_blob)
    if len(out) < totalsize:
        out.extend(b"\0" * (totalsize - len(out)))
    return bytes(out)
