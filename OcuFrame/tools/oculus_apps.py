"""Print canonical name -> display name from a copy of the Meta app's local data.sqlite.

The Objects table stores each record as a 4-byte field count, then per field:
uint32 name length, name, 1-byte type, then the value (type 1: uint8 kind + uint64 length + bytes).
Only string fields are needed here, so anything else is skipped by searching for the next field.

usage: python oculus_apps.py <data.sqlite> [--dump]
"""
import re
import sqlite3
import struct
import sys


def string_fields(blob):
    fields = {}
    # A string field looks like: <u32 len><name> 01 01 <u64 len><utf-8 value>
    for m in re.finditer(rb"([\x01-\x40])\x00\x00\x00([a-z_]{2,64})\x01\x01", blob):
        name_len = m.group(1)[0]
        name = m.group(2)
        if len(name) != name_len:
            continue
        start = m.end()
        if start + 8 > len(blob):
            continue
        (value_len,) = struct.unpack_from("<Q", blob, start)
        value = blob[start + 8 : start + 8 + value_len]
        if len(value) == value_len and value_len < 4096:
            try:
                fields[name.decode()] = value.decode("utf-8")
            except UnicodeDecodeError:
                pass
    return fields


def main():
    con = sqlite3.connect("file:%s?mode=ro" % sys.argv[1], uri=True)
    dump = "--dump" in sys.argv
    for (value,) in con.execute("select value from Objects where typename = 'Application'"):
        fields = string_fields(value)
        if dump:
            print(fields)
        elif "canonical_name" in fields:
            print("%s\t%s" % (fields["canonical_name"], fields.get("display_name", "")))


if __name__ == "__main__":
    main()
