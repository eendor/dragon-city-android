# Dragon City Offline Static Recompilation Scaffold
# Target: Android armeabi-v7a & arm64-v8a
# Disassembler: D:\Program Files\IDA Professional 9.5 (idat.exe) + Capstone 5.0.7

import os
import sys
import subprocess
from pathlib import Path

ROOT = Path(r"D:\Documents\ports\Dragon City")
IDA_EXE = Path(r"D:\Program Files\IDA Professional 9.5\idat.exe")
SWF_DIR = ROOT / "src" / "swf"
IDA_DIR = ROOT / "src" / "ida"
RECOMP_DIR = ROOT / "src" / "recomp"
LOG_DIR = ROOT / "logs"

def check_env():
    print(f"Workspace: {ROOT}")
    print(f"IDA exists: {IDA_EXE.exists()} ({IDA_EXE})")
    try:
        import capstone
        print(f"Capstone: {capstone.__version__}")
    except ImportError:
        print("Capstone: NOT INSTALLED")
    swf_files = list(SWF_DIR.glob("*.swf"))
    print(f"SWF files in {SWF_DIR}: {[f.name for f in swf_files]}")
    if not swf_files:
        print("ACTION REQUIRED: Place local Dragon City SWF/asset archive in src/swf/ (direct external SWF downloads were blocked by sandbox network policy).")

def run_ida_analysis(target_bin: Path):
    if not IDA_EXE.exists():
        raise FileNotFoundError(f"Missing IDA at {IDA_EXE}")
    script = IDA_DIR / "export_functions.py"
    if not script.exists():
        raise FileNotFoundError(f"Missing IDA script at {script}")
    out_log = LOG_DIR / f"ida_{target_bin.stem}.log"
    cmd = [str(IDA_EXE), "-A", f"-S{script}", f"-L{out_log}", str(target_bin)]
    print("Running:", " ".join(cmd))
    return subprocess.run(cmd, check=False).returncode

if __name__ == "__main__":
    check_env()
    if len(sys.argv) > 1:
        sys.exit(run_ida_analysis(Path(sys.argv[1])))
