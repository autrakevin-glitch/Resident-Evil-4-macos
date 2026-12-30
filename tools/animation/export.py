"""python3 export.py ../../runtime/src/hle/remaster_curves.inc (needs numpy; the Python inside Blender has it)."""
import sys
from curves import *
o=['// Written by tools/animation/export.py from curves.py: do not edit by hand.',f'constexpr int kSamples = {N};']
fila=lambda r:'{'+', '.join(f'{v:.2f}f' for v in r)+'}'
tabla=lambda fs:'{\n    '+',\n    '.join(map(fila,fs))+'}'
o.append(f'constexpr float kIdle[kSamples][{len(CANALES)}] = '+tabla(CLIPS['idle'][1])+';')
D=sorted(DIRS)
for name, clip in (('Walk', 'walk'), ('Run', 'run')):
    o.append(f'constexpr float k{name}Cycle[8] = {{'+', '.join(f'{CLIPS[f"{clip}_{a:03d}"][0]:.1f}f' for a in D)+'};')
    o.append(f'constexpr float k{name}[8][kSamples][{len(CANALES)}] = {{\n    '+',\n    '.join(tabla(CLIPS[f'{clip}_{a:03d}'][1]) for a in D)+'};')
open(sys.argv[1],'w').write('\n'.join(o)+'\n')
