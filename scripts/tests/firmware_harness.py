"""Compile production-source harnesses with the real EDK2 ABI, not local typedefs."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def compile_harness(name, output, compiler='gcc-15', architecture='X64', flags=()):
    command = [compiler, '-std=gnu11', '-O2', '-fshort-wchar', '-DLAUREL_USB_ENABLE=1',
               '-DMDEPKG_NDEBUG', '-Wall', '-Wextra', '-Werror',
               '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
               '-I'+str(ROOT/'Common/edk2/MdePkg/Include'),
               '-I'+str(ROOT/'Common/edk2/MdePkg/Include'/architecture),
               '-I'+str(ROOT/'Silicon/Qualcomm/sm6125/Include'),
               *flags, str(ROOT/'tools/TestHarness'/name), '-o', str(output)]
    subprocess.run(command, check=True, capture_output=True, text=True)


def run_harness(executable, group='all', prefix=()):
    return subprocess.run([*prefix, str(executable), group], check=True,
                          capture_output=True, text=True, timeout=30).stdout
