# IDA Pro 9.5 (idalib / IDAPython) export stub for Dragon City Offline static recompilation
import json
from pathlib import Path

try:
    import ida_funcs
    import ida_bytes
    import idautils
    import ida_auto
    import ida_pro

    def main():
        ida_auto.auto_wait()
        out_dir = Path(r"D:\Documents\ports\Dragon City\src\ida")
        out_dir.mkdir(parents=True, exist_ok=True)
        funcs = []
        for idx in range(ida_funcs.get_func_qty()):
            fn = ida_funcs.getn_func(idx)
            if not fn:
                continue
            name = ida_funcs.get_func_name(fn.start_ea)
            size = fn.end_ea - fn.start_ea
            raw = ida_bytes.get_bytes(fn.start_ea, min(size, 4096)) or b""
            funcs.append({
                "name": name,
                "start": hex(fn.start_ea),
                "end": hex(fn.end_ea),
                "size": size,
                "bytes_hex": raw.hex(),
            })
        out_path = out_dir / "functions_dump.json"
        out_path.write_text(json.dumps(funcs, indent=2), encoding="utf-8")
        print(f"[DC-RECOMP] Exported {len(funcs)} functions to {out_path}")
        ida_pro.qexit(0)

    main()
except ImportError:
    print("Run this script inside IDA Pro 9.5 (idat.exe -S).")
