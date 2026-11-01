"""Print the exception and loaded modules from a Windows minidump (stdlib only).

usage: python dumpinfo.py <file.dmp>
"""
import struct
import sys

EXCEPTION_STREAM = 6
MODULE_LIST_STREAM = 4
THREAD_LIST_STREAM = 3


def read_utf16_string(data, rva):
    (length,) = struct.unpack_from("<I", data, rva)
    return data[rva + 4 : rva + 4 + length].decode("utf-16-le")


def main(path):
    data = open(path, "rb").read()
    sig, _ver, nstreams, dir_rva = struct.unpack_from("<4sIII", data, 0)
    if sig != b"MDMP":
        sys.exit("not a minidump")

    streams = {}
    for i in range(nstreams):
        stype, size, rva = struct.unpack_from("<III", data, dir_rva + i * 12)
        streams[stype] = (size, rva)

    modules = []
    if MODULE_LIST_STREAM in streams:
        _, rva = streams[MODULE_LIST_STREAM]
        (count,) = struct.unpack_from("<I", data, rva)
        for i in range(count):
            off = rva + 4 + i * 108
            base, size = struct.unpack_from("<QI", data, off)
            (name_rva,) = struct.unpack_from("<I", data, off + 20)
            modules.append((base, size, read_utf16_string(data, name_rva)))

    def module_for(addr):
        for base, size, name in modules:
            if base <= addr < base + size:
                return "%s+0x%x" % (name.split("\\")[-1], addr - base)
        return "?"

    if EXCEPTION_STREAM in streams:
        _, rva = streams[EXCEPTION_STREAM]
        thread_id, _ = struct.unpack_from("<II", data, rva)
        code, flags, _rec, addr, nparams, _ = struct.unpack_from("<IIQQII", data, rva + 8)
        params = struct.unpack_from("<%dQ" % min(nparams, 15), data, rva + 40)
        print("thread   %d" % thread_id)
        print("code     0x%08x  flags 0x%x" % (code, flags))
        print("address  0x%x  (%s)" % (addr, module_for(addr)))
        print("params   %s" % ", ".join("0x%x" % p for p in params))

        # Context lives at the end of the exception stream; RSP/RIP give us a crude stack walk.
        ctx_size, ctx_rva = struct.unpack_from("<II", data, rva + 8 + 152)
        if ctx_size >= 0x100:
            rsp, = struct.unpack_from("<Q", data, ctx_rva + 0x98)
            rip, = struct.unpack_from("<Q", data, ctx_rva + 0xF8)
            print("rip      0x%x  (%s)" % (rip, module_for(rip)))
            print("stack return-address candidates:")
            stack = find_memory(data, streams, rsp, 0x2000)
            if stack:
                seen = 0
                for i in range(0, len(stack) - 8, 8):
                    (val,) = struct.unpack_from("<Q", stack, i)
                    where = module_for(val)
                    if where != "?":
                        print("  [rsp+0x%04x] %s" % (i, where))
                        seen += 1
                        if seen >= 25:
                            break

    print("\nmodules of interest:")
    for base, size, name in modules:
        low = name.lower()
        if any(k in low for k in ("revive", "libovr", "openxr", "vrclient", "ovrplatform", "earth.exe", "d3d11", "dxgi")):
            print("  0x%016x %8x %s" % (base, size, name))


MEMORY_LIST_STREAM = 5
MEMORY64_LIST_STREAM = 9


def find_memory(data, streams, addr, length):
    if MEMORY_LIST_STREAM in streams:
        _, rva = streams[MEMORY_LIST_STREAM]
        (count,) = struct.unpack_from("<I", data, rva)
        for i in range(count):
            start, size, mrva = struct.unpack_from("<QII", data, rva + 4 + i * 16)
            if start <= addr < start + size:
                off = addr - start
                return data[mrva + off : mrva + min(size, off + length)]
    if MEMORY64_LIST_STREAM in streams:
        _, rva = streams[MEMORY64_LIST_STREAM]
        count, base_rva = struct.unpack_from("<QQ", data, rva)
        cur = base_rva
        for i in range(count):
            start, size = struct.unpack_from("<QQ", data, rva + 16 + i * 16)
            if start <= addr < start + size:
                off = addr - start
                return data[cur + off : cur + min(size, off + length)]
            cur += size
    return None


if __name__ == "__main__":
    main(sys.argv[1])
