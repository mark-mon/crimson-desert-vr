#!/bin/bash
# spv.sh <recon_shader.inc> <outdir> <entries...>
inc=$1; out=$2; shift 2; mkdir -p $out
python3 -c "
import sys;s=open(sys.argv[1]).read();a=s.index('R\"(')+3;b=s.rindex(')\"');open(sys.argv[2],'w').write(s[a:b])" $inc $out/src.hlsl
for e in "$@"; do /tmp/dxc/bin/dxc -spirv -fvk-use-dx-layout -fvk-b-shift 0 0 -fvk-t-shift 10 0 -fvk-u-shift 20 0 -fvk-s-shift 30 0 -T cs_6_0 -E $e $out/src.hlsl -Fo $out/$e.spv 2>&1 | grep -E "error" ; done
ls $out
