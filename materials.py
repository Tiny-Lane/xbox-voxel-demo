"""Generate original BC blocks, SDK BCPack streams and independent SDK references.
The generated files are local build artifacts, not repository assets."""
import ctypes as c
import os
import struct
import sys
from pathlib import Path

def blocks(mode, size):
    out = bytearray()
    stride = 8 if mode in (1,4) else 16
    for i in range(size//stride):
        t = (i//16)%16
        if mode == 1:
            a = 0xffff - t*0x0821
            out.extend(struct.pack('<HHI', a, 0x0841, 0xe4e4e4e4 ^ ((i%4)*0x55555555)))
        elif mode == 3:
            out.extend(bytes([255,32])+bytes([t]*6)+struct.pack('<HHI',0xffff-t*0x0821,0x0841,0xe4e4e4e4))
        elif mode == 4:
            out.extend(bytes([240-t,24])+bytes([t]*6))
        elif mode == 5:
            out.extend(bytes([220-t,30])+bytes([t]*6)+bytes([180+t,60])+bytes([t^3]*6))
        elif mode == 6:
            out.extend(bytes([3])+bytes([t]*15))
        elif mode == 7:
            out.extend(bytes([0x40])+bytes([t*7]*15))
    return bytes(out)

def main():
    root = Path(os.environ.get('GameDKXboxLatest') or r'C:\Program Files (x86)\Microsoft GDK\261000')
    dllpath = root/'xbox/bin/devpctools/gen9/BCPack.dll'
    with os.add_dll_directory(str(dllpath.parent)):
        dll = c.CDLL(str(dllpath))
        comp, dec = dll.BCPackCompress, dll.BCPackDecompress
        comp.argtypes = [c.c_size_t,c.POINTER(c.c_size_t),c.c_void_p,c.c_size_t,c.c_void_p,c.c_size_t]
        dec.argtypes = [c.c_size_t,c.c_void_p,c.c_size_t,c.c_void_p,c.c_size_t]
        comp.restype = dec.restype = c.c_int32
        dest = Path(sys.argv[1]); dest.mkdir(parents=True,exist_ok=True)
        for mode in (1,3,4,5,6,7):
            raw=blocks(mode,32768 if mode in (1,4) else 65536)
            src=c.create_string_buffer(raw)
            packed=c.create_string_buffer(len(raw)*2+65536)
            n=c.c_size_t()
            hr=comp(mode,c.byref(n),packed,len(packed),src,len(raw))
            if hr<0 or n.value>len(packed):
                raise RuntimeError(f'BC{mode} compress {hr & 0xffffffff:08x}')
            ref=c.create_string_buffer(len(raw))
            hr=dec(mode,ref,len(raw),packed,n.value)
            if hr<0: raise RuntimeError(f'BC{mode} decompress {hr & 0xffffffff:08x}')
            (dest/f'bc{mode}.pack').write_bytes(packed.raw[:n.value])
            (dest/f'bc{mode}.ref').write_bytes(ref.raw)
            print(f'BC{mode} bytes={len(raw)} packed={n.value} sdk_roundtrip_exact={ref.raw==raw}')
if __name__=='__main__': main()
