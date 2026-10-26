#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
out=${1:-"${LAUREL_WORKSPACE:-$(dirname -- "$repo")}/artifacts/winpe-usb-diag"}
llvm=${CLANG38_BIN:-/usr/lib/llvm-21/bin/}
for tool in clang llvm-dlltool lld-link; do
  [ -x "$llvm/$tool" ] || { echo "Missing $llvm/$tool" >&2; exit 1; }
done
mkdir -p -- "$out"
"$llvm/llvm-dlltool" -m arm64 -d "$repo/tools/WinPE/kernel32.def" -l "$out/kernel32.lib"
"$llvm/clang" --target=aarch64-w64-windows-gnu -isystem /usr/share/mingw-w64/include \
  -std=c11 -O2 -Wall -Wextra -Werror -fno-stack-protector -fno-builtin \
  -c "$repo/tools/WinPE/usb-diag.c" -o "$out/usb-diag.obj"
"$llvm/lld-link" /machine:arm64 /subsystem:console /entry:mainCRTStartup /nodefaultlib \
  /out:"$out/laurel-usb-diag.exe" "$out/usb-diag.obj" "$out/kernel32.lib"
python3 - "$out/laurel-usb-diag.exe" <<'PY'
import hashlib,struct,sys
from pathlib import Path
p=Path(sys.argv[1]);b=p.read_bytes();pe=struct.unpack_from('<I',b,0x3c)[0]
assert b[:2]==b'MZ' and b[pe:pe+4]==b'PE\0\0'
assert struct.unpack_from('<H',b,pe+4)[0]==0xaa64, 'Not ARM64'
print(p, len(b), hashlib.sha256(b).hexdigest())
PY
