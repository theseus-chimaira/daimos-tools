#!/usr/bin/env python3
"""Experimental source-bound p10super driver for guarded sums.

Input is the complete, byte-identically rebound compiler-object set
and source/label manifests from DAS (V292). Only invoke for ordinary
compiler-produced C: no computed entry into function bodies, no code
address arithmetic, no self modification, no inline assembler, and no
requirement to observe intermediate register states asynchronously.
No deployment or arbitrary assembly semantics are promised.
"""
import argparse
from pathlib import Path
import re
import subprocess

ap = argparse.ArgumentParser(description=__doc__)
ap.add_argument('--closed-c-domain', action='store_true', required=True,
                help='Confirm the closed compiler-source contract in this tool description')
ap.add_argument('--p10super', required=True)
ap.add_argument('--das', required=True)
ap.add_argument('binding', type=Path)
ap.add_argument('output', type=Path)
a = ap.parse_args()
if not __debug__:
    raise RuntimeError('Source binding checks must not be disabled')
a.output.mkdir()
objs = [Path(p) for p in (a.binding/'dsh-link-order').read_text().splitlines()]
bind = {}
for row in (a.binding/'source-binding.tsv').read_text().splitlines():
    kind,obj,source,origin,status = row.split('\t')
    p = Path(obj)
    if p not in objs: continue
    assert status == 'exact' and p not in bind
    bind[p] = (Path(source),origin)
assert set(bind) == set(objs)
markers = {}
for row in (a.binding/'marker-binding.tsv').read_text().splitlines():
    kind,obj,source,origin,label,count = row.split('\t')
    if Path(obj) not in objs or origin != 'generated-header': continue
    assert bind[Path(obj)][0] == Path(source)
    markers[Path(obj)] = Path(label)
# Existing DAS binding: reassemble original source, not a stale report.
for i,p in enumerate(objs):
    q = a.output/('%02d-base.dobj'%i)
    subprocess.run([a.das,'-F','-C','-O',str(q),str(bind[p][0])],check=True)
    assert q.read_bytes() == p.read_bytes(), p
    q.unlink()
plan = subprocess.check_output([a.p10super,'--guarded-plan',*map(str,objs)],text=True)
(a.output/'guarded.plan').write_text(plan)
by_obj = {}
for row in plan.splitlines():
    obj,off,src,dst,k = row.split('\t')
    p = Path(obj)
    if p not in markers: continue
    by_obj.setdefault(p,[]).append(tuple(int(x,8) for x in (off,src,dst,k)))
# Reject unfamiliar source constructs in the changed module. A direct
# compiler-source subset, not a substitute for DAS parsing/relocation.
plain = set('add addi addm blt caig cail came camg camge caml camn hrli move movei movem pop push setzm skipe skipn sub subi trna'.split())
label_re = re.compile(r'[%A-Za-z_][%A-Za-z_0-9]*')

def source_subset(lines):
    # Direct code labels are legal only in transfer operands, never as
    # ordinary pointer values. Numeric literal pools remain admitted.
    text_labels=set();in_text=False
    for line in lines:
        t=line.strip().lower()
        if t=='.text':in_text=True
        elif t=='.bss':in_text=False
        elif in_text and t.endswith(':'):text_labels.add(t[:-1])
    for line in lines:
        s=line.strip().lower()
        if not s: continue
        if s.endswith(':') and label_re.fullmatch(s[:-1]): continue
        if s.startswith('.'):
            if re.fullmatch(r'\.(?:abi native71|text|bss|globl\s+[a-z_][a-z_0-9]*|space\s+[0-9]+)',s): continue
            return False
        op, _, arg = s.partition(' ')
        arg=arg.strip()
        if op in plain:
            # No literal code addresses: only numeric literals in brackets.
            if '[' in arg and not re.fullmatch(r'[0-7]+,\[[-0-7,]+\]',arg): return False
            if text_labels.intersection(re.findall(r'[%a-z_][%a-z_0-9]*',arg)): return False
            continue
        if op=='jrst' and label_re.fullmatch(arg): continue
        if op=='jumpe' and re.fullmatch(r'[0-7]+,%l[0-9]+',arg): continue
        if op=='pushj' and re.fullmatch(r'0?17,[a-z_][a-z_0-9]*',arg): continue
        if op=='popj' and re.fullmatch(r'0?17,',arg): continue
        return False
    return True

new_objects=[]
for i,p in enumerate(objs):
    if p not in by_obj:
        new_objects.append(p);continue
    source=bind[p][0]
    lines=source.read_text().splitlines(keepends=True)
    assert source_subset(lines), ('outside compiler-source subset', source)
    labels={};real=set();mapped=[]
    for row in markers[p].read_text().splitlines():
        name,off=row.split();off=int(off,8)
        if name.startswith('p10audit_v292_l'):
            n=int(name.rsplit('l',1)[1]);labels[off]=n;mapped.append(n)
        else:real.add(off)
    # Regenerate the exact marked source and compare both DAS outputs.
    marked=a.output/('%02d-marked.s'%i);obj=marked.with_suffix('.dobj');lab=marked.with_suffix('.labels')
    ii=set(mapped)
    marked.write_text(''.join(('p10audit_v292_l%06d:\n'%n if n in ii else '')+l for n,l in enumerate(lines,1)))
    subprocess.run([a.das,'-F','-C','-L',str(lab),'-O',str(obj),str(marked)],check=True)
    assert obj.read_bytes()==p.read_bytes() and lab.read_bytes()==markers[p].read_bytes()
    edits=[]
    for off,src,dst,k in by_obj[p]:
        n=labels[off];assert labels[off+1]==n+1
        assert off not in real and off+1 not in real
        # All guards must map to consecutive actual source instructions,
        # with no source labels between them (even unused local labels).
        prev=lines[n-2].strip().lower()
        guard=off-5 if prev.startswith('subi ') else off-3
        assert all(j in labels for j in range(guard,off+2))
        assert [labels[j] for j in range(guard,off+2)]==list(range(labels[guard],n+2))
        assert not real.intersection(range(guard+1,off+2))
        def pair(line,op,x,y):
            m=re.fullmatch(r'\s*'+op+r'\s+([0-7]+),([0-7]+)\s*',line.lower())
            return m is not None and (int(m[1],8),int(m[2],8))==(x,y)
        assert pair(lines[n-1],'move',dst,src) and pair(lines[n],'addi',dst,k)
        edits.append((n, '\tmovei %o,%o(%o)\n'%(dst,k,src)))
    for n,line in sorted(edits,reverse=True): lines[n-1:n+1]=[line]
    new=a.output/('%02d-%s.s'%(i,p.stem));new.write_text(''.join(lines));q=new.with_suffix('.dobj')
    subprocess.run([a.das,'-F','-C','-O',str(q),str(new)],check=True)
    new_objects.append(q)
    print(p.name, len(edits), 'guarded source rewrites')
(a.output/'objects.list').write_text(''.join(str(p)+'\n' for p in new_objects))
