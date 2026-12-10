#!/usr/bin/env python3
"""Summarize the loops in the FM-1 (pi32v2) machine code that CI prints.

The Build firmware workflow prints the audio path's disassembly (JieLi's
llvm-objdump) in its log. Save that part of the log to a file and run:

    python3 tools/device_loops.py log.txt [other-log.txt]

For each function and each loop (a backward branch) it prints the loop's size
in instructions, how many of those are multiplies, and how many touch the
stack (register spills). A static count, not a profile: branches inside a loop
skip some of it. It shows whether a change made the device's code tighter.
"""
import re, sys

FUNCS = ("vs_render", "voice_run", "fx_run", "dirt_run", "shaper", "soft")
INSN = re.compile(r"^\s*(?:\d{4}-\d\d-\d\dT[\d:.]+Z\s+)?([0-9a-f]{6,8}):\s*(.*)$")
HEAD = re.compile(r"^\s*(?:\d{4}-\d\d-\d\dT[\d:.]+Z\s+)?([A-Za-z_][\w.]*):\s*$")
BACK = re.compile(r"goto -\d+ <[^:]+: ([0-9a-f]+) >")


def parse(path):
    funcs, cur = {}, None
    for line in open(path, encoding="utf-8", errors="replace"):
        m = HEAD.match(line)
        if m:
            cur = m.group(1) if m.group(1) in FUNCS else None
            if cur:
                funcs[cur] = []
            continue
        m = INSN.match(line)
        if m and cur:
            funcs[cur].append((int(m.group(1), 16), m.group(2).strip()))
    return funcs


def report(path):
    print(path)
    for name, ins in parse(path).items():
        mul = sum(1 for _, t in ins if re.search(r"\w = \w+ \* \w+", t))
        sp = sum(1 for _, t in ins if "sp+" in t)
        print(f"  {name:10s} {len(ins):5d} instructions, {mul:4d} multiplies, {sp:4d} stack accesses")
        addrs = [a for a, _ in ins]
        for a, t in ins:
            m = BACK.search(t)
            if not m:
                continue
            start = int(m.group(1), 16)
            body = [x for x in ins if start <= x[0] <= a]
            bm = sum(1 for _, tt in body if re.search(r"\w = \w+ \* \w+", tt))
            bs = sum(1 for _, tt in body if "sp+" in tt)
            print(f"    loop {start:x}..{a:x}: {len(body):4d} instructions, {bm:3d} multiplies, {bs:3d} stack")


for p in sys.argv[1:]:
    report(p)
