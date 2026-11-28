# Patch DirectX-Headers for mingw/clang: add by-value inline wrappers next to the RetVal ABI form,
# and lower the rpcndr version check to what mingw-w64 ships.
import re, sys, pathlib
root = pathlib.Path(sys.argv[1])
pat = re.compile(r'(virtual\s+([A-Za-z0-9_]+)\s*\*\s*STDMETHODCALLTYPE\s+([A-Za-z0-9_]+)\(\s*(.*?)\)\s*=\s*0;)', re.S)
for f in root.glob('*.h'):
    s = f.read_text(errors='replace')
    s2 = s.replace('#define __REQUIRED_RPCNDR_H_VERSION__ 500', '#define __REQUIRED_RPCNDR_H_VERSION__ 475')
    def rep(m):
        full, ret, name, params = m.groups()
        ps = [p.strip() for p in re.split(r',(?![^()]*\))', params) if p.strip()]
        if not ps: return full
        if ps[-1].endswith('RetVal'): rest = ps[:-1]; first = False
        elif ps[0].endswith('RetVal'): rest = ps[1:]; first = True
        else: return full
        if '__r; return' in full: return full
        if rest == ['void']: rest = []
        names = []
        for p in rest:
            p2 = re.sub(r'\[.*?\]', '', p).strip()
            nm = re.findall(r'([A-Za-z_][A-Za-z0-9_]*)\s*$', p2)
            names.append(nm[0])
        sig = ', '.join(rest)
        call = ', '.join((['&__r'] + names) if first else (names + ['&__r']))
        return full + f'\n        {ret} STDMETHODCALLTYPE {name}({sig}) {{ {ret} __r; return *{name}({call}); }}'
    s2 = pat.sub(rep, s2)
    if s2 != s: f.write_text(s2); print('patched', f.name)
