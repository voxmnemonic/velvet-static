#!/usr/bin/env python3
"""Count the instructions the audio engine executes on a 32-bit core.

The FM-1's JieLi core can't be emulated here, so this builds the engine and
host/bench_core.c for bare-metal RV32IM (32-bit registers, a hardware
multiplier with a high-half multiply, like the FM-1's) with clang -O2, runs
each scenario in the Unicorn CPU emulator and attributes every executed
instruction to the function it belongs to. The audio cost is the sum over the
functions the audio interrupt runs (vs_render and the helpers it calls).

    pip install unicorn
    python3 tools/bench_rv32.py [scenario ...]        # 0 demo, 1 dense, 2 idle, 3 sweep
    python3 tools/bench_rv32.py --profile 1           # per-function breakdown

Instruction counts are not cycles, but on a simple in-order core they track
them closely, and they are exact and repeatable.
"""
import bisect, os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = ["demo", "dense", "idle", "sweep"]
# Functions that run in the audio interrupt. Anything else is control code.
AUDIO = {"vs_render", "soft", "shaper", "voice_trigger", "step_tick", "silence_all",
         "drain_ring", "voice_run", "run_length", "fx_run"}


def build(out):
    srcs = ["host/rv32/start.S", "host/rv32/main.c", "host/bench_core.c", "engine/vs_engine.c"]
    cmd = ["clang", "--target=riscv32-unknown-elf", "-march=rv32im", "-mabi=ilp32", "-O2", "-g",
           "-ffreestanding", "-nostdlib", "-fno-builtin", "-ffunction-sections", "-fno-pic",
           "-Wl,-T,host/rv32/link.ld", "-fuse-ld=lld", "-o", out] + srcs
    subprocess.run(cmd, cwd=ROOT, check=True)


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
    args = [a for a in args if not a.startswith("--")]
    scen = [int(a) for a in args] or [0, 1, 2]
    with tempfile.TemporaryDirectory() as td:
        elf = os.path.join(td, "bench.elf")
        build(elf)
        binf = os.path.join(td, "bench.bin")
        subprocess.run(["llvm-objcopy", "-O", "binary", elf, binf], check=True)
        image = open(binf, "rb").read()
        from unicorn import Uc, UC_ARCH_RISCV, UC_MODE_RISCV32, UC_HOOK_BLOCK
        syms = symbols(elf)
        starts = [a for a, _ in syms]
        for s in scen:
            base = 0x10000
            mu = Uc(UC_ARCH_RISCV, UC_MODE_RISCV32)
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
            try:
                mu.emu_start(base, base + size)
            except Exception:
                from unicorn.riscv_const import UC_RISCV_REG_PC
                pc = mu.reg_read(UC_RISCV_REG_PC)
                if pc != sym_addr(elf, "_start") + 12 and int.from_bytes(mu.mem_read(pc, 4), "little") != 0x00100073:
                    raise RuntimeError(f"emulation stopped at {pc:#x}")
            per_fn = {}
            for addr, (n, sz) in blocks.items():
                fn = syms[bisect.bisect_right(starts, addr) - 1][1]
                per_fn[fn] = per_fn.get(fn, 0) + n * (sz // 4)
            nblk = int.from_bytes(mu.mem_read(sym_addr(elf, "bench_blocks"), 4), "little")
            chk = int.from_bytes(mu.mem_read(sym_addr(elf, "bench_sum"), 4), "little")
            audio = sum(v for k, v in per_fn.items() if k in AUDIO)
            per_sample = audio / (nblk * 128)
            # at 44.1 kHz, instructions per sample x 44100 = instructions per second
            print(f"{NAMES[s]:5s} checksum {chk:08x}  {nblk} blocks  audio {per_sample:7.1f} instr/sample"
                  f"  = {per_sample * 44100 / 1e6:6.1f} M instr/s")
            if lines:   # instructions per source line of the engine
                addrs = []
                for addr, (n, sz) in blocks.items():
                    for k in range(sz // 4):
                        addrs.append((addr + 4 * k, n))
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
