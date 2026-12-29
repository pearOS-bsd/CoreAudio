#!/usr/bin/env python3
"""decode.py LOG: one line per message of a hal-trace log, between the markers the traced program prints."""
import re
import struct
import sys

NAMES = {0: "Open", 1: "Close", 2: "GetObjectInfo", 3: "CreateIOContext", 4: "DestroyIOContext", 5: "CreateMetaDevice",
         10: "SetClientControlPort", 11: "IOStart", 12: "IOStop", 13: "Has", 14: "IsSettable", 15: "Get",
         16: "Get_DI32", 17: "Get_DI32_QI32", 18: "Get_DI32_QCFString", 19: "Get_DAI32", 20: "Get_DAI32_QAI32",
         21: "Get_DCFString", 22: "Get_DCFString_QI32", 23: "Get_DF32", 24: "Get_DF32_QF32", 25: "Get_DF64",
         26: "Get_DAF64", 27: "Get_DPList", 28: "Get_DCFURL", 29: "Set", 30: "Set_DI32", 31: "Set_DF32",
         32: "Set_DF64", 33: "Set_DCFString", 34: "Set_DPList", 35: "AddListener", 36: "RemoveListener",
         46: "Set_DAI32", 59: "FetchWorkgroup", 69: "Start_ShmemSemTimeout", 71: "Open71"}


def fourcc(b):
    v = struct.unpack("<I", b)[0]
    s = v.to_bytes(4, "big")
    return "'%s'" % s.decode() if all(32 <= c < 127 for c in s) else str(v)


def messages(path):
    message = None
    for line in open(path, errors="replace"):
        if line.startswith("== "):
            if message:
                yield message
            message = None
            yield line.rstrip()
        elif line.startswith(("send id", "recv id")):
            if message:
                yield message
            word = line.split()
            message = [word[0], int(word[2]), bytearray(), [], None]
        elif message is None:
            continue
        elif line.startswith("  desc"):
            message[4] = line.strip()
            message[3].append([line.strip(), bytearray()])
        elif line.startswith("    ") and message[3]:
            message[3][-1][1] += bytes.fromhex("".join(line.split()[1:]))
        elif re.match(r"  [0-9a-f]{4} ", line):
            message[2] += bytes.fromhex("".join(line.split()[1:]))
    if message:
        yield message


for m in messages(sys.argv[1]):
    if isinstance(m, str):
        print(m)
        continue
    direction, ident, data, descriptors, _ = m
    number = ident - 1010000
    if number >= 500:
        name = "notify %d" % number
    else:
        name = NAMES.get(number % 100, str(number % 100))
    complex_ = bool(data[3] & 0x80) if len(data) > 3 else False
    if complex_:
        # skip the descriptors: ports are 12 bytes, out-of-line 16
        at = 0x1c
        for d, _data in descriptors:
            at += 12 if d.startswith("desc port") else 16
    else:
        at = 0x18
    body = data[at + 8:]
    words = [body[i:i + 4] for i in range(0, len(body) - len(body) % 4, 4)]
    if direction == "send" and number not in (71, 0, 3, 69, 2) and len(words) >= 4:
        text = "obj %d %s %s %d %s" % (struct.unpack("<I", words[0])[0], fourcc(words[1]), fourcc(words[2]),
                                       struct.unpack("<i", words[3])[0], " ".join(fourcc(w) for w in words[4:]))
    else:
        text = " ".join(fourcc(w) for w in words)
    extra = " ".join("[%s %s]" % (d.replace("desc ", ""), bytes(b[:96]).hex()) for d, b in descriptors)
    print("%s %d %s: %s %s" % ("->" if direction == "send" else "<-", number, name, text, extra[:400]))
