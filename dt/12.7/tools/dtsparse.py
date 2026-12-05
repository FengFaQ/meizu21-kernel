"""Parse the strict DTS subset used by dt/m2461-flyme12.6-v2.dts into the Node model.

Supported: /dts-v1/; comments (/* */ and //); nodes `name {`; props `name = value;`
and bare `name;`; values: quoted strings with escapes, <cells>, [bytes].
No labels, no macro expressions, no /include/, no /delete-node/ (verified absent).
"""
import re
from dtlib import Node

VER_RE = re.compile(r"^\s*/dts-v1/\s*;\s*$")
_ESC = {"0": 0, "a": 7, "b": 8, "t": 9, "n": 10, "v": 11, "f": 12, "r": 13,
        '"': 0x22, "\\": 0x5C}


class DtsError(Exception):
    pass


def strip_comments(text):
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == '"':
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == '"':
                    j += 1
                    break
                j += 1
            out.append(text[i:j])
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            if j < 0:
                raise DtsError("unterminated block comment")
            # keep newlines so line numbers stay meaningful
            out.append("\n" * text.count("\n", i, j))
            i = j + 2
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _decode_string(body):
    out = bytearray()
    i = 0
    while i < len(body):
        c = body[i]
        if c != "\\":
            out.extend(c.encode("utf-8"))
            i += 1
            continue
        nxt = body[i + 1]
        if nxt in _ESC:
            out.append(_ESC[nxt])
            i += 2
        elif nxt == "x":
            out.append(int(body[i + 2:i + 4], 16))
            i += 4
        else:
            raise DtsError("unknown escape \\%s" % nxt)
    return bytes(out)


class _P:
    def __init__(self, text):
        self.t = text
        self.i = 0

    def eof(self):
        return self.i >= len(self.t)

    def skip(self):
        while self.i < len(self.t) and self.t[self.i] in " \t\r\n":
            self.i += 1

    def peek(self):
        return self.t[self.i] if self.i < len(self.t) else ""

    def expect(self, s):
        self.skip()
        if not self.t.startswith(s, self.i):
            raise DtsError("expected %r at %d: %r" % (s, self.i, self.t[self.i:self.i + 40]))
        self.i += len(s)

    def ident(self):
        self.skip()
        j = self.i
        while j < len(self.t) and (self.t[j].isalnum() or self.t[j] in "_,.-+#?@"):
            j += 1
        if j == self.i:
            raise DtsError("expected identifier at %d: %r" % (self.i, self.t[self.i:self.i + 40]))
        s = self.t[self.i:j]
        self.i = j
        return s


def _parse_value(p):
    """Return bytes for one property value (dtc cell/string/byte concatenation)."""
    out = bytearray()
    got = False
    while True:
        p.skip()
        c = p.peek()
        if c == ";" or c == "":
            break
        if c == ",":
            p.i += 1
            continue
        if c == '"':
            p.i += 1
            j = p.i
            while j < len(p.t):
                if p.t[j] == "\\":
                    j += 2
                    continue
                if p.t[j] == '"':
                    break
                j += 1
            out.extend(_decode_string(p.t[p.i:j]))
            out.append(0)                      # dtc terminates every string cell run
            p.i = j + 1
        elif c == "<":
            p.i += 1
            depth = 1
            buf = []
            while depth:
                ch = p.t[p.i]
                if ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                elif ch == ">":
                    depth -= 1
                    if depth == 0:
                        p.i += 1
                        break
                if depth:
                    buf.append(ch)
                p.i += 1
            body = "".join(buf).strip()
            if body:
                for tok in body.split():
                    out.extend(int(tok, 0).to_bytes(4, "big", signed=False))
        elif c == "[":
            j = p.t.index("]", p.i)
            out.extend(bytes(int(t, 16) for t in p.t[p.i + 1:j].split()))
            p.i = j + 1
        elif c == "&":
            raise DtsError("label references are not supported (%r)" % p.t[p.i:p.i + 30])
        else:
            raise DtsError("bad value char %r at %d" % (c, p.i))
        got = True
    if not got:
        return b""
    return bytes(out)


def parse(text):
    body = strip_comments(text)
    p = _P(body)
    p.skip()
    if not VER_RE.match(body.splitlines()[0] if body else ""):
        raise DtsError("missing /dts-v1/;")
    p.i = body.index(";") + 1
    p.skip()
    p.expect("/")
    p.expect("{")
    root = Node("", None)
    stack = [root]
    while True:
        p.skip()
        if p.eof():
            raise DtsError("unexpected EOF")
        c = p.peek()
        if c == "}":
            p.expect("}")
            p.expect(";")
            stack.pop()
            if not stack:
                break
            continue
        name = p.ident()
        p.skip()
        if p.peek() == "{":
            p.i += 1
            child = Node(name, stack[-1])
            stack[-1].children.append(child)
            stack.append(child)
            continue
        if p.peek() == ";":
            p.i += 1
            stack[-1].props.append((name, b""))     # bare boolean property
            continue
        p.expect("=")
        val = _parse_value(p)
        p.expect(";")
        stack[-1].props.append((name, val))
    return root
