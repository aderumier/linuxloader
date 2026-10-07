#!/usr/bin/env python3
"""Rebuild .proto files from the serialized FileDescriptorProtos a protobuf
program embeds (its generated code's descriptor bytes), without the protobuf
library.

    proto-from-binary.py <binary> <out dir> [name-regex]

Every embedded descriptor whose file name matches name-regex (default: any
".proto") is decoded and written as <out dir>/<name>.
"""

import os
import re
import sys

TYPES = {1: "double", 2: "float", 3: "int64", 4: "uint64", 5: "int32", 6: "fixed64", 7: "fixed32", 8: "bool",
         9: "string", 10: "group", 11: None, 12: "bytes", 13: "uint32", 14: None, 15: "sfixed32", 16: "sfixed64",
         17: "sint32", 18: "sint64"}
LABELS = {1: "optional", 2: "required", 3: "repeated"}


def varint(data, pos):
    shift = result = 0
    while True:
        if pos >= len(data):
            raise ValueError("truncated varint")
        b = data[pos]
        pos += 1
        result |= (b & 0x7f) << shift
        if not b & 0x80:
            return result, pos
        shift += 7
        if shift > 63:
            raise ValueError("varint too long")


def fields(data, valid=None):
    """(number, wire, value) of a message; stops at the first field number
    not in valid (the end of an embedded descriptor of unknown length)."""
    pos = 0
    out = []
    while pos < len(data):
        start = pos
        try:
            key, pos = varint(data, pos)
        except ValueError:
            break
        number, wire = key >> 3, key & 7
        if number == 0 or (valid is not None and number not in valid):
            return out, start
        if wire == 0:
            value, pos = varint(data, pos)
        elif wire == 2:
            length, pos = varint(data, pos)
            if pos + length > len(data):
                return out, start
            value = data[pos:pos + length]
            pos += length
        elif wire == 5:
            value = data[pos:pos + 4]
            pos += 4
        elif wire == 1:
            value = data[pos:pos + 8]
            pos += 8
        else:
            return out, start
        out.append((number, wire, value))
    return out, pos


def text(value):
    return value.decode("utf-8", "replace")


def field_line(f, indent):
    name = number = label = ftype = type_name = default = None
    for n, w, v in fields(f)[0]:
        if n == 1:
            name = text(v)
        elif n == 3:
            number = v
        elif n == 4:
            label = v
        elif n == 5:
            ftype = v
        elif n == 6:
            type_name = text(v).lstrip(".")
        elif n == 7:
            default = text(v)
    t = TYPES.get(ftype) or type_name or "?"
    line = "%s%s %s %s = %s" % (indent, LABELS.get(label, "optional"), t, name, number)
    if default is not None:
        line += " [default = %s]" % (('"%s"' % default) if t == "string" else default)
    return line + ";"


def enum_lines(e, indent):
    name = None
    values = []
    for n, w, v in fields(e)[0]:
        if n == 1:
            name = text(v)
        elif n == 2:
            vname = vnum = None
            for n2, w2, v2 in fields(v)[0]:
                if n2 == 1:
                    vname = text(v2)
                elif n2 == 2:
                    vnum = v2 - (1 << 64) if v2 >= 1 << 63 else v2
            values.append((vname, vnum))
    lines = ["%senum %s {" % (indent, name)]
    lines += ["%s  %s = %s;" % (indent, a, b) for a, b in values]
    return lines + [indent + "}"]


def message_lines(m, indent):
    name = None
    body = []
    for n, w, v in fields(m)[0]:
        if n == 1:
            name = text(v)
        elif n == 2:
            body.append(field_line(v, indent + "  "))
        elif n == 3:
            body += message_lines(v, indent + "  ")
        elif n == 4:
            body += enum_lines(v, indent + "  ")
    return ["%smessage %s {" % (indent, name)] + body + [indent + "}"]


def service_lines(s):
    name = None
    body = []
    for n, w, v in fields(s)[0]:
        if n == 1:
            name = text(v)
        elif n == 2:
            parts = {n2: text(v2) for n2, w2, v2 in fields(v)[0] if w2 == 2}
            body.append("  rpc %s (%s) returns (%s);" % (parts.get(1), parts.get(2, "").lstrip("."),
                                                       parts.get(3, "").lstrip(".")))
    return ["service %s {" % name] + body + ["}"]


def file_proto(data):
    # FileDescriptorProto: 1 name, 2 package, 3 dependency, 4 message_type,
    # 5 enum_type, 6 service, 7 extension, 8 options, 9 source info,
    # 10/11 public/weak dependency, 12 syntax
    parsed, end = fields(data, valid=set(range(1, 13)))
    name = package = None
    lines = []
    deps = []
    for n, w, v in parsed:
        if n == 1:
            name = text(v)
        elif n == 2:
            package = text(v)
        elif n == 3:
            deps.append(text(v))
        elif n == 4:
            lines += message_lines(v, "") + [""]
        elif n == 5:
            lines += enum_lines(v, "") + [""]
        elif n == 6:
            lines += service_lines(v) + [""]
    head = ["// %s, rebuilt from the descriptor in the binary (tools/proto-from-binary.py)" % name, ""]
    if package:
        head += ["package %s;" % package, ""]
    head += ['import "%s";' % d for d in deps] + ([""] if deps else [])
    return name, "\n".join(head + lines), end


def main():
    binary, out = sys.argv[1], sys.argv[2]
    pattern = re.compile(sys.argv[3] if len(sys.argv) > 3 else r".*\.proto$")
    data = open(binary, "rb").read()
    os.makedirs(out, exist_ok=True)
    for m in re.finditer(rb"\x0a([\x01-\x7f])([A-Za-z0-9_/.\-]+\.proto)", data):
        if m.group(1)[0] != len(m.group(2)) or not pattern.search(m.group(2).decode()):
            continue
        name, source, end = file_proto(data[m.start():m.start() + (1 << 20)])
        path = os.path.join(out, os.path.basename(name))
        with open(path, "w") as f:
            f.write(source + "\n")
        print("%s: %d bytes of descriptor at %#x -> %s" % (name, end, m.start(), path))


if __name__ == "__main__":
    main()
