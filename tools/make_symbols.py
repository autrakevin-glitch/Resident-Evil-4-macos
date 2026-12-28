#!/usr/bin/env python3
"""Build symbols_g4be08.csv from the symbol list published by Nightjar."""
import pathlib, re, subprocess, sys

URL = ("https://raw.githubusercontent.com/st4rwhx/Resident-Evil-4-Native-Port/"
       "5b9e40fb6bad2d88b49aedab958199dd67c83c28/config/G4BE08/symbols.txt")
LINE = re.compile(r"(\S+) = \.text:0x([0-9A-Fa-f]+); // type:function size:0x([0-9A-Fa-f]+)")

out = pathlib.Path(sys.argv[1])
text = subprocess.check_output(["curl", "-fsSL", URL]).decode()
rows = sorted((int(a, 16), int(n, 16), name)
              for name, a, n in (m.groups() for m in map(LINE.match, text.splitlines()) if m))
if len(rows) != 7395:
    sys.exit(f"expected 7395 functions, got {len(rows)}")
out.write_text("Name,Location,Size\n" + "".join(f"{name},0x{a:08X},{n}\n" for a, n, name in rows))
print(f"wrote {out} ({len(rows)} functions)")
