# How many GCC-compiled functions occur in the stock image (bl/literal-load operands masked)?
import subprocess,sys,re,glob,os,struct
T='D:/IDE/arm-none-eabi-gcc/bin/arm-none-eabi-'
root='D:/Repos/car/android-radio/canbox-n32l406-rebuild/renault-lnf30a/'
R=open(root+'reference/2782-H1N4LNF30A-230427.app.bin','rb').read()
def mask(b):
    h=list(struct.unpack('<%dH'%(len(b)//2),b[:len(b)//2*2]));i=0;o=[]
    while i<len(h):
        x=h[i]
        if x>>11==0b11110 and i+1<len(h) and h[i+1]&0xd000==0xd000: o+=['B','B'];i+=2;continue
        if x>>11==0b01001: o.append(('L',x>>8&7));i+=1;continue
        o.append(x);i+=1
        if x>>11 in(0b11101,0b11110,0b11111) and i<len(h): o.append(h[i]);i+=1
    return o
S=[]  # stock, masked at both alignments is the same stream from known starts; use sliding on raw
def find(m):
    raw=struct.unpack('<%dH'%(len(R)//2),R)
    n=len(m)
    for s in range(len(raw)-n+1):
        ok=True
        for k,v in enumerate(m):
            x=raw[s+k]
            if v=='B':continue
            if isinstance(v,tuple):
                if x>>11!=9 or (x>>8&7)!=v[1]:ok=False;break
            elif x!=v:ok=False;break
        if ok:return 0x8002000+2*s
for f in sys.argv[2:]:
    cpp=f.endswith('cpp');o='t.o'
    subprocess.check_call([T+('g++' if cpp else 'gcc')]+(['-std=c++17','-fno-exceptions','-fno-rtti','-Wno-volatile'] if cpp else ['-std=gnu11'])+['-mcpu=cortex-m4','-mthumb','-mfloat-abi=soft',sys.argv[1],'-ffreestanding','-fno-builtin','-fno-strict-aliasing','-ffunction-sections','-fdata-sections']+['-I'+root+'app/'+d for d in('include','hal','services','logic')]+['-c',f,'-o',o])
    d=subprocess.check_output([T+'objdump','-h',o],text=True)
    tot=hit=0;hb=tb=0
    for m in re.finditer(r'\.text\.(\S+)\s+([0-9a-f]+)\s+\S+\s+\S+\s+([0-9a-f]+)',d):
        nm,sz,off=m[1],int(m[2],16),int(m[3],16)
        if not sz:continue
        b=open(o,'rb').read()[off:off+sz]
        # strip literal pool: cut at $d mapping symbol
        sy=subprocess.check_output([T+'objdump','-t','--special-syms','-j','.text.'+nm,o],text=True)
        dd=[int(l.split()[0],16) for l in sy.splitlines() if l.endswith('$d')]
        if dd:b=b[:min(dd)]
        a=find(mask(b));tot+=1;tb+=sz
        if a:hit+=1;hb+=sz
        print('  %-60s %4d %s'%(nm,len(b),hex(a) if a else '-'))
    print(os.path.basename(f),'match %d/%d'%(hit,tot))
