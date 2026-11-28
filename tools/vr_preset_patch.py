#!/usr/bin/env python3
"""CDVR: turn a first-person camera preset mod (playercamerapreset.xml) into the VR version.

Works on any version of the game's / the first-person mod's preset file, so after a game update you can rebuild the
VR preset pack from the updated first-person mod:

    python3 vr_preset_patch.py path/to/playercamerapreset.xml [out.xml]

Works with "Realistic First-Person Camera" (Bip01 Head pivot) and "TrueFirstPerson" (B_face_com pivot, head mesh cut).
Changes (nothing else is touched; line endings, BOM and encoding are kept):
  1. OffsetByVelocity OffsetLength > 0 -> 0.0   (the camera no longer slides forward when running: in VR that
     moves your eyes away from your head)
  2. Player_Parry_LockOn_LargeEnemy / _02: zoom level 0 on the head bone when it has none (parry lock-on against large
     enemies kept the third-person orbit in first person)
  3. Realistic First-Person only: Player_Bow_AvoidShot zoom level 0 on the head bone (TrueFirstPerson leaves its aim
     presets free on purpose - manual bow / musket aim)
  4. EnableLookAtRotate removed (the game does not read it: not in the current CrimsonDesert.exe)
  5. Player_Rest (TrueFirstPerson Experimental: after 5 s idle the camera leaves the head to show the character) ->
     the main first-person zoom level 0, so the view never jumps out of your head in VR
A preset already on the head bone is left alone, so running the script twice changes nothing.
"""
import re
import sys

HEAD_L0 = ('<ZoomLevel Level="0" UpOffset="-0.10" ZoomDistance="0.0" PivotBoneName="Bip01 Head" '
           'PivotFrontOffset="0.02" MeshCutOffset="0"/>')
VR_ATTRS = ' DisableHidePivotActor="True" NearPlane="0.1" OverlapCharacterHide="False"'


def blocks(t):
    starts = [(m.start(), m.group(1)) for m in re.finditer(r'<(\w+) Type="\w+"', t)]
    for i, (p, n) in enumerate(starts):
        yield n, p, starts[i + 1][0] if i + 1 < len(starts) else len(t)


def patch(t, nl):
    n_vel = 0

    def vel(m):
        nonlocal n_vel
        if float(m.group(2)) > 0:
            n_vel += 1
            return m.group(1) + '0.0' + m.group(3)
        return m.group(0)

    t = re.sub(r'(<OffsetByVelocity\b[^>]*\bOffsetLength=")([-0-9.]+)(")', vel, t)
    t = re.sub(r'\s+EnableLookAtRotate="[^"]*"', '', t)
    # the file's own first-person zoom level 0 (Player_Basic_Default) and its pivot bone
    main_l0, bone = None, 'Bip01 Head'
    for n, p, e in blocks(t):
        if n == 'Player_Basic_Default':
            m = re.search(r'<ZoomLevel Level="0"[^>]*/>', t[p:e])
            if m and 'PivotBoneName' in m.group(0):
                main_l0 = m.group(0)
                bone = re.search(r'PivotBoneName="([^"]*)"', main_l0).group(1)
            break
    head_l0 = HEAD_L0.replace('Bip01 Head', bone)
    n_head = 0
    for name in ('Player_Parry_LockOn_LargeEnemy_02', 'Player_Parry_LockOn_LargeEnemy'):
        for n, p, e in blocks(t):
            if n != name:
                continue
            b = t[p:e]
            if 'Bip01 Head' in b or '<ZoomLevelInfo>' not in b:
                break
            head = b[:b.index('>')]
            if 'DisableHidePivotActor' not in head:
                b = head + VR_ATTRS + b[len(head):]
            i = b.index('<ZoomLevelInfo>') + len('<ZoomLevelInfo>')
            b = b[:i] + nl + head_l0 + b[i:]
            t = t[:p] + b + t[e:]
            n_head += 1
            break
    for n, p, e in blocks(t):
        if n != 'Player_Rest' or not main_l0:
            continue
        b = t[p:e]
        m = re.search(r'<ZoomLevel Level="0"[^>]*/>', b)
        if m and 'PivotBoneName' not in m.group(0):
            t = t[:p] + b.replace(m.group(0), main_l0, 1) + t[e:]
            n_head += 1
        break
    for n, p, e in blocks(t):
        if n != 'Player_Bow_AvoidShot' or bone != 'Bip01 Head':
            continue
        b = t[p:e]
        m = re.search(r'<ZoomLevel Level="0"[^>]*/>', b)
        if m and 'PivotBoneName' not in m.group(0):
            nz = m.group(0).replace('<ZoomLevel Level="0"', '<ZoomLevel Level="0" PivotBoneName="Bip01 Head"', 1)
            t = t[:p] + b.replace(m.group(0), nz, 1) + t[e:]
            n_head += 1
        break
    return t, n_vel, n_head


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) > 2 else src
    raw = open(src, 'rb').read()
    bom = raw.startswith(b'\xef\xbb\xbf')
    t = raw[3:].decode('utf-8') if bom else raw.decode('utf-8')
    nl = '\r\n' if '\r\n' in t else '\n'
    t, a, b = patch(t, nl)
    out = t.encode('utf-8')
    open(dst, 'wb').write((b'\xef\xbb\xbf' if bom else b'') + out)
    print(f'{dst}: {a} OffsetByVelocity set to 0, {b} preset(s) moved onto the head bone')
    return 0


if __name__ == '__main__':
    sys.exit(main())
