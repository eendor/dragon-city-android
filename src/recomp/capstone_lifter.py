# Capstone 5.0.7 static disassembly & offline stub lifter for Dragon City
from pathlib import Path
import capstone

OUT_DIR = Path(r"D:\Documents\ports\Dragon City\src\recomp")

def disassemble_x86(data: bytes, base_addr: int = 0x00400000) -> list[str]:
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    lines = []
    for insn in md.disasm(data, base_addr):
        lines.append(f"0x{insn.address:08x}: {insn.mnemonic} {insn.op_str}".strip())
    return lines

def write_offline_shim_header():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    header = OUT_DIR / "dc_offline_shim.h"
    header.write_text(
        """#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct DcOfflineState {
    uint32_t gold;
    uint32_t food;
    uint32_t gems;
    uint32_t tick;
    bool offline_mode;
} DcOfflineState;

void dc_offline_init(DcOfflineState* state);
int  dc_offline_handle_rpc(DcOfflineState* state, const char* method, const char* payload_json, char* out_buf, int out_cap);

#ifdef __cplusplus
}
#endif
""",
        encoding="utf-8",
    )
    return header

if __name__ == "__main__":
    h = write_offline_shim_header()
    print(f"Wrote {h}")
