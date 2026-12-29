#!/usr/bin/env python3
"""Find where each function of the retail main.dol starts and ends, from its own code.

The published symbol list comes from the debug build, so its bounds fall in the middle of retail
functions and no call can go straight to its target. Usage: make_bounds.py <main.dol> <out.csv>

A missed start only costs a slower call: any address stays reachable through the dispatcher.
"""
import bisect, pathlib, struct, sys

MFLR_R0, BLR, BCTR, RFI = 0x7C0802A6, 0x4E800020, 0x4E800420, 0x4C000064


def sections(dol):
    head = struct.unpack(">64I", dol[:0x100])
    for i in range(18):
        off, addr, size = head[i], head[18 + i], head[36 + i]
        if off and size:
            yield i < 7, addr, struct.unpack(f">{size // 4}I", dol[off:off + size // 4 * 4])


def branch(op, pc):
    """(target, conditional, link) of a direct branch, or None."""
    kind = op >> 26
    if kind == 18:
        d = op & 0x03FFFFFC
        d -= (d & 0x02000000) << 1
    elif kind == 16:
        d = op & 0xFFFC
        d -= (d & 0x8000) << 1
    else:
        return None
    return (d if op & 2 else pc + d) & 0xFFFFFFFF, kind == 16, op & 1


def ends(op):
    return op in (BLR, BCTR, RFI, 0) or (op >> 26 == 18 and not op & 1)


def prologue(op):
    return op == MFLR_R0 or op >> 16 == 0x9421   # mflr r0 / stwu r1,-n(r1)


def find(dol):
    parts = list(sections(dol))
    code = [(a, w) for is_code, a, w in parts if is_code]
    calls = {t for a, w in code for k, op in enumerate(w)
             if (b := branch(op, a + 4 * k)) and b[2] for t in [b[0]]}
    pointers = {v for is_code, _, w in parts if not is_code for v in w}
    rows = []
    for base, words in code:
        start, reach, table = None, 0, False
        for k, op in enumerate(words):
            pc = base + 4 * k
            if start is not None and (k == 0 or ends(words[k - 1])):
                case = table and pc in pointers and not prologue(op)   # jump table entry
                if op == 0 or pc in calls or (reach < pc and not case and (not table or prologue(op))):
                    rows.append((start, pc))
                    start = None
            if start is None:
                if op == 0:
                    continue
                start, reach, table = pc, 0, False
            table |= op == BCTR
            b = branch(op, pc)
            if b and not b[2] and (b[1] or b[0] not in calls):
                # a plain jump far ahead is a tail call, not part of this function
                if b[1] or b[0] - pc < 0x8000:
                    reach = max(reach, b[0])
        if start is not None:
            rows.append((start, base + 4 * len(words)))
    return rows, calls


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    rows, calls = find(pathlib.Path(sys.argv[1]).read_bytes())
    pathlib.Path(sys.argv[2]).write_text(
        "Name,Location,Size\n" + "".join(f"fn_{a:08X},0x{a:08X},{b - a}\n" for a, b in rows))
    starts = [a for a, _ in rows]
    inside = [t for t in calls if starts and starts[0] <= t < rows[-1][1]]
    direct = sum(starts[bisect.bisect_right(starts, t) - 1] == t for t in inside)
    print(f"{len(rows)} functions, {direct} of {len(inside)} call targets are function starts")


if __name__ == "__main__":
    main()
