#!/usr/bin/env python3
"""Count the instructions the audio engine executes on a 32-bit core.

The FM-1's JieLi pi32v2 core can't be emulated here, so this builds the engine
and host/bench_core.c for two bare-metal 32-bit cores with clang -O2, runs each
scenario in the Unicorn CPU emulator and attributes every executed instruction
to the function it belongs to:

  thumb  Cortex-M3 (Thumb-2): 13 usable registers and a 32x32->64 multiply,
         the closest match to pi32v2 (16 registers, 64-bit products in a
         register pair). The default.
  rv32   RV32IM: 31 registers, but a 64-bit product takes two multiplies.

The audio cost is the sum over the functions the audio interrupt runs
(vs_render and the helpers it calls).

    pip install unicorn
    python3 tools/bench_cpu.py [--rv32] [scenario ...]   # 0 demo, 1 dense, 2 idle, 3 sweep
    python3 tools/bench_cpu.py --profile 1               # per-function breakdown
    python3 tools/bench_cpu.py --lines 0                 # per source line
    python3 tools/bench_cpu.py --engine=old.c 0          # another engine source (e.g. the old one)

Instruction counts are not cycles, but on a simple in-order core they track
them closely, and they are exact and repeatable.
"""
import bisect, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = ["demo", "dense", "idle", "sweep"]
# Functions that run in the audio interrupt. Anything else is control code.
AUDIO = {"vs_render", "soft", "shaper", "voice_trigger", "step_tick", "silence_all",
         "drain_ring", "voice_run", "run_length", "fx_run", "dirt_run"}


def build(out, arch, engine="engine/vs_engine.c"):
    if arch == "rv32":
        srcs = ["host/rv32/start.S"]
        tgt = ["--target=riscv32-unknown-elf", "-march=rv32im", "-mabi=ilp32"]
    else:
        srcs = ["host/thumb/start.S"]
        tgt = ["--target=thumbv7m-none-eabi", "-mcpu=cortex-m3", "-mfloat-abi=soft"]
    srcs += ["host/rv32/main.c", "host/bench_core.c", os.path.abspath(engine)]
    cmd = ["clang"] + tgt + ["-Iengine", "-O2", "-g", "-ffreestanding", "-nostdlib", "-fno-builtin",
           "-ffunction-sections", "-fno-pic", "-Wl,-T,host/rv32/link.ld", "-fuse-ld=lld", "-o", out] + srcs
    subprocess.run(cmd, cwd=ROOT, check=True)


def insn_starts(elf):
    """Addresses of every instruction (Thumb-2 mixes 2- and 4-byte ones)."""
    out = subprocess.run(["llvm-objdump", "-d", "--no-show-raw-insn", elf], capture_output=True,
                         text=True, check=True).stdout
    addrs = []
    for line in out.splitlines():
        p = line.split(":", 1)
        if len(p) == 2 and p[0].strip() and all(ch in "0123456789abcdef" for ch in p[0].strip()) \
                and line.startswith(" "):
            addrs.append(int(p[0], 16))
    addrs.sort()
    return addrs


def symbols(elf):
    syms = []
    for line in subprocess.run(["llvm-nm", "-n", "--defined-only", elf], capture_output=True,
                               text=True, check=True).stdout.splitlines():
        addr, kind, name = line.split()[:3]
        if kind.lower() == "t":
            syms.append((int(addr, 16), name))
    syms.sort()
    return syms


def sym_addr(elf, name):
    for line in subprocess.run(["llvm-nm", elf], capture_output=True, text=True, check=True).stdout.splitlines():
        p = line.split()
        if len(p) == 3 and p[2] == name:
            return int(p[0], 16)
    raise KeyError(name)


def main():
    args = sys.argv[1:]
    profile = "--profile" in args
    lines = "--lines" in args
    arch = "rv32" if "--rv32" in args else "thumb"
    engine = next((a.split("=", 1)[1] for a in args if a.startswith("--engine=")), "engine/vs_engine.c")
    args = [a for a in args if not a.startswith("--")]
    scen = [int(a) for a in args] or [0, 1, 2]
    with tempfile.TemporaryDirectory() as td:
        elf = os.path.join(td, "bench.elf")
        build(elf, arch, engine)
        binf = os.path.join(td, "bench.bin")
        subprocess.run(["llvm-objcopy", "-O", "binary", elf, binf], check=True)
        image = open(binf, "rb").read()
        from unicorn import Uc, UC_HOOK_BLOCK
        syms = symbols(elf)
        starts = [a for a, _ in syms]
        if arch == "rv32":
            from unicorn import UC_ARCH_RISCV, UC_MODE_RISCV32
            uc_args = (UC_ARCH_RISCV, UC_MODE_RISCV32)
            entry_off = 0
            def ninsn(addr, sz):
                return sz // 4
        else:
            from unicorn import UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS
            uc_args = (UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
            entry_off = 1
            ins = insn_starts(elf)
            def ninsn(addr, sz):
                return bisect.bisect_left(ins, addr + sz) - bisect.bisect_left(ins, addr)
        for s in scen:
            base = 0x10000
            mu = Uc(*uc_args)
            size = (len(image) + 0x40000 + 0xfff) & ~0xfff
            mu.mem_map(base, size)
            mu.mem_write(base, image)
            mu.mem_write(sym_addr(elf, "bench_scenario"), s.to_bytes(4, "little"))
            blocks = {}

            def on_block(uc, addr, sz, _):
                b = blocks.get(addr)
                if b is None:
                    blocks[addr] = [1, sz]
                else:
                    b[0] += 1

            mu.hook_add(UC_HOOK_BLOCK, on_block)
            done = sym_addr(elf, "bench_main")
            try:
                mu.emu_start(base | entry_off, base + size)
            except Exception as e:
                if not any(k in str(e) for k in ("INSN_INVALID", "EXCEPTION")):
                    raise
            # bench_blocks is only written at the very end: a run that stopped
            # early shows up as zero blocks below.
            per_fn = {}
            for addr, (n, sz) in blocks.items():
                fn = syms[bisect.bisect_right(starts, addr) - 1][1]
                per_fn[fn] = per_fn.get(fn, 0) + n * ninsn(addr, sz)
            nblk = int.from_bytes(mu.mem_read(sym_addr(elf, "bench_blocks"), 4), "little")
            if not nblk:
                raise RuntimeError("the benchmark did not finish")
            chk = int.from_bytes(mu.mem_read(sym_addr(elf, "bench_sum"), 4), "little")
            audio = sum(v for k, v in per_fn.items() if k in AUDIO)
            per_sample = audio / (nblk * 128)
            # at 44.1 kHz, instructions per sample x 44100 = instructions per second
            print(f"{arch:5s} {NAMES[s]:5s} checksum {chk:08x}  {nblk} blocks  audio {per_sample:7.1f} instr/sample"
                  f"  = {per_sample * 44100 / 1e6:6.1f} M instr/s")
            if lines:   # instructions per source line of the engine
                addrs = []
                for addr, (n, sz) in blocks.items():
                    if arch == "rv32":
                        addrs += [(addr + 4 * k, n) for k in range(sz // 4)]
                    else:
                        lo, hi = bisect.bisect_left(ins, addr), bisect.bisect_left(ins, addr + sz)
                        addrs += [(a, n) for a in ins[lo:hi]]
                import json
                res = subprocess.run(["llvm-symbolizer", "--obj=" + elf, "--output-style=JSON", "--inlines"]
                                     + [hex(a) for a, _ in addrs], capture_output=True, text=True).stdout
                per_line = {}
                for (a, n), ent in zip(addrs, json.loads(res)):
                    fn = syms[bisect.bisect_right(starts, a) - 1][1]
                    if fn not in AUDIO:
                        continue
                    fr = ent["Symbol"][-1] if ent["Symbol"] else {"Line": 0}
                    key = f"{fn}:{fr['Line']}"   # line in the outermost (non-inlined) function
                    per_line[key] = per_line.get(key, 0) + n
                for k, v in sorted(per_line.items(), key=lambda kv: -kv[1]):
                    print(f"    {k:28s} {v / (nblk * 128):8.1f} /sample")
            if profile:
                for k, v in sorted(per_fn.items(), key=lambda kv: -kv[1])[:15]:
                    tag = "audio" if k in AUDIO else "ctrl "
                    print(f"    {tag} {k:28s} {v / (nblk * 128):8.1f} /sample")


if __name__ == "__main__":
    main()
