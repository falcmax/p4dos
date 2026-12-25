#!/usr/bin/env python3
"""
p4cc - build a P4-DOS program (.ELF) with ESP-IDF's RISC-V toolchain.

    python p4cc.py -o HELLO.ELF hello.c [more.c ...] [-I dir] [-D NAME=1] [-O2] [-v]

The result is an ELF linked at address 0 with its relocations kept (the BIOS loader
relocates it into PSRAM), with the SDK's crt0 and newlib (nano) linked in statically.
"""
import argparse
import glob
import os
import subprocess
import sys
import tempfile

SDK = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

ARCH = ['-march=rv32imafc_zicsr_zifencei_zaamo_zalrsc', '-mabi=ilp32f']
CFLAGS = ARCH + ['-mcmodel=medany', '-mno-relax', '-ffunction-sections', '-fdata-sections',
                 '-fno-common', '-Wall', '-fno-builtin-printf']
LDFLAGS = ARCH + ['-nostartfiles', '-static', '-Wl,--emit-relocs', '-Wl,--no-relax', '-Wl,--gc-sections',
                  '-Wl,-z,max-page-size=16', '-Wl,-z,common-page-size=16', '-Wl,--no-warn-rwx-segments', '-Wl,--strip-debug', '-u', '_printf_float',
                  '-T', os.path.join(SDK, 'ld', 'p4dos.ld')]
LIBS = ['-Wl,--start-group', '-lc_nano', '-lm_nano', '-lgcc', '-Wl,--end-group']


def find_gcc():
    """ESP-IDF's own toolchain first (other RISC-V toolchains on PATH may be incomplete)."""
    exe = 'riscv32-esp-elf-gcc' + ('.exe' if os.name == 'nt' else '')
    if os.environ.get('P4CC_GCC'):
        return os.environ['P4CC_GCC']
    roots = [os.environ.get('IDF_TOOLS_PATH', ''), os.path.join(os.path.expanduser('~'), '.espressif')]
    for root in roots:
        if not root:
            continue
        hits = sorted(glob.glob(os.path.join(root, 'tools', 'riscv32-esp-elf', '*', 'riscv32-esp-elf', 'bin', exe)))
        if hits:
            return hits[-1]
    for d in os.environ.get('PATH', '').split(os.pathsep):
        if os.path.isfile(os.path.join(d, exe)):
            return os.path.join(d, exe)
    sys.exit('p4cc: riscv32-esp-elf-gcc not found (install ESP-IDF, or set IDF_TOOLS_PATH or P4CC_GCC)')


def run(cmd, verbose):
    if verbose:
        print(' '.join(cmd))
    env = dict(os.environ)
    env['PATH'] = os.path.dirname(cmd[0]) + os.pathsep + env.get('PATH', '')
    r = subprocess.run(cmd, env=env)
    if r.returncode != 0:
        sys.exit(r.returncode)


def main():
    ap = argparse.ArgumentParser(description='Build a P4-DOS program')
    ap.add_argument('sources', nargs='+')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('-I', dest='includes', action='append', default=[])
    ap.add_argument('-D', dest='defines', action='append', default=[])
    ap.add_argument('-O', dest='opt', default='s', help='optimisation level (default s)')
    ap.add_argument('-l', dest='libs', action='append', default=[])
    ap.add_argument('-v', '--verbose', action='store_true')
    args = ap.parse_args()

    gcc = find_gcc()
    gxx = gcc.replace('-gcc', '-g++')
    common = CFLAGS + ['-O' + args.opt, '-I', os.path.join(SDK, 'include')]
    common += ['-I' + i for i in args.includes] + ['-D' + d for d in args.defines]

    objs = []
    cpp = False
    with tempfile.TemporaryDirectory(prefix='p4cc_') as tmp:
        srcs = [os.path.join(SDK, 'crt', 'crt0.c'), os.path.join(SDK, 'crt', 'syscalls.c')] + args.sources
        for i, src in enumerate(srcs):
            obj = os.path.join(tmp, '%d_%s.o' % (i, os.path.splitext(os.path.basename(src))[0]))
            is_cpp = src.lower().endswith(('.cpp', '.cc', '.cxx'))
            cpp = cpp or is_cpp
            extra = ['-fno-exceptions', '-fno-rtti', '-std=gnu++17'] if is_cpp else ['-std=gnu11']
            run([gxx if is_cpp else gcc] + common + extra + ['-c', src, '-o', obj], args.verbose)
            objs.append(obj)
        libs = ['-l' + l for l in args.libs] + (['-lstdc++', '-lsupc++'] if cpp else []) + LIBS
        run([gxx if cpp else gcc] + LDFLAGS + objs + libs + ['-o', args.output], args.verbose)
    print('p4cc: %s (%d bytes)' % (args.output, os.path.getsize(args.output)))


if __name__ == '__main__':
    main()
