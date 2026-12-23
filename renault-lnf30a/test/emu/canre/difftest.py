import sys,random,struct,collections
from unicorn import *
from unicorn.arm_const import *
from elftools.elf.elffile import ELFFile
S='C:/Users/latonita/AppData/Local/Temp/claude/s/729910691349/scratchpad/canre/'
STOCK=open('D:/Repos/car/android-radio/canbox-n32l406-rebuild/renault-lnf30a/reference/2782-H1N4LNF30A-230427.app.bin','rb').read()
mine=open(S+'mine.elf','rb'); elf=ELFFile(mine)
sym={}
for s in elf.get_section_by_name('.symtab').iter_symbols():
    if s['st_info']['type']=='STT_FUNC': sym[s.name]=s['st_value']&~1
def M(sub):
    c=[v for k,v in sym.items() if sub in k]; assert len(c)==1,(sub,[k for k in sym if sub in k]); return c[0]
ext={}
for l in open(S+'ext.txt'):
    a,n=l.split(); ext[int(a)]=n
# canonical name -> (stock addr, substring in mangled, nargs)
H={'key':(0x800ac98,'sendKeyFrame11',4),'veh1A':(0x800bfd6,'updateVehicleDataFrame1A',0),'feat':(0x8009990,'applyFeatureFlags',0),
'stop':(0x800331a,'shutdownDeepSleep',0),'wwdg_init':(0x8002df2,'wwdg_init',0),'reset':(0x8002e2c,'wwdg_force_reset',0),
'gw':(0x800252e,'gpio_write_pin',3),'gr':(0x800254c,'gpio_read_pin',2),'gi':(0x8002494,'gpio_init_pin',3),'delay':(0x8003396,'util_delay_ms',1),
'tx3':(0x8008c76,'runTxPlatform3',0),'tx6':(0x8009974,'runTxPlatform6',0),'tx5':(0x800e334,'runTxPlatform5',0),
'defs':(0x8009c08,'defaultsAndStateInit',0),'can_tx':(0x8003c76,'can_transmit',1),'can_rx':(0x8003e56,'can_receive_fifo',2),
'prio':(0x80033cc,'nvic_set_priority_grouping',1),'nvic':(0x80033d6,'nvic_init',0),'apb2':(0x8005f70,'rcc_apb2_periph_clock',2),
'apb1':(0x8005cd8,'rcc_apb1_periph_clock',2),'deinit':(0x800399c,'can_deinit',1),'sinit':(0x8003bca,'can_struct_init_defaults',0),
'iregs':(0x80039b4,'can_init_regs',1),'filt':(0x8003ac8,'can_filter_init',0),'itc':(0x80040a6,'can_it_config',3),'csleep':(0x8004036,'can_sleep',1)}
R=[UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3]
RET=0x08300000
class Sim:
    def __init__(s,isStock):
        u=s.u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        u.mem_map(0x08000000,0x400000); u.mem_map(0x20000000,0x6000)
        u.mem_write(0x08002000,STOCK)
        for seg in elf.iter_segments():
            if seg['p_type']=='PT_LOAD' and seg['p_filesz']: u.mem_write(seg['p_vaddr'],seg.data())
        s.st=isStock; s.log=[]
        for n,(a,sub,k) in H.items():
            if not isStock:
                c=[x for x,y in ext.items() if sub in y]; assert len(c)==1,(sub,c); a=c[0]
            u.hook_add(UC_HOOK_CODE,s.hk,(n,k),a,a)
    def hk(s,u,addr,size,ud):
        n,k=ud; a=[u.reg_read(r) for r in R]
        e=[n]+a[:k]
        ret=0
        if n=='key': e[3]&=255; e[4]&=255
        if n=='gr': ret=s.rnd.getrandbits(1)
        if n=='csleep': ret=s.rnd.getrandbits(1)
        if n=='nvic':
            v=[a[0]&255,a[1]&255,a[2]&255,a[3]&255] if not s.st else list(u.mem_read(a[0],4)); e+=v
        if n=='can_tx':
            m=bytes(u.mem_read(a[1],20)); dlc=m[10]; ide=m[8]
            e+=[ide,m[9],dlc,struct.unpack_from('<I',m,4 if ide else 0)[0],m[11:11+min(dlc,8)].hex()]; ret=s.rnd.choice([0,1,2,4])
        if n=='can_rx':
            m=struct.pack('<II',s.rnd.getrandbits(29),s.rnd.getrandbits(29))+bytes([s.rnd.choice([0,4]),0,s.rnd.randrange(16)])+bytes(s.rnd.getrandbits(8) for _ in range(8))+b'\0'
            u.mem_write(a[2],m)
        if n=='sinit': u.mem_write(a[0],bytes(range(0x80,0x8c)))
        if n=='iregs': e.append(bytes(u.mem_read(a[1],12)).hex())
        if n=='filt': e.append(bytes(u.mem_read(a[0],14)).hex())
        s.log.append(tuple(e))
        if n=='reset': u.emu_stop(); s.stopped=True; return
        u.reg_write(UC_ARM_REG_R0,ret)
        if n not in('key',): 
            for r in R[1:]: u.reg_write(r,0xdeadbeef)
        u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR)|1)
    def run(s,addr,ram,args,seed):
        u=s.u; s.log=[]; s.rnd=random.Random(seed); s.stopped=False
        u.mem_write(0x20000000,ram)
        for r,v in zip(R,list(args)+[0]*4): u.reg_write(r,v)
        u.reg_write(UC_ARM_REG_SP,0x20005f00); u.reg_write(UC_ARM_REG_LR,RET|1)
        u.emu_start(addr|1,RET,count=400000)
        if not s.stopped: assert u.reg_read(UC_ARM_REG_PC)&~1==RET,hex(u.reg_read(UC_ARM_REG_PC))
        return bytes(u.mem_read(0x20000000,0x5000)),s.log,u.reg_read(UC_ARM_REG_R0)
A=Sim(True);B=Sim(False)
P3='002 0C2 0C6 0E1 17E 186 18D 212 217 350 35C 3B7 3FA 404 44E 450 454 458 46C 4F8 534 558 55D 5B8 5C5 5C9 5CE 5D7 5DE 5E9 60D 646 685 699 7FC 7FF'
P6='314 31B 407 410 534 548 558 559 578 58F 5A8 5E7 63D 63E 7FF'
P5='0A6 0A7 0A8 0AA 17C 25B 25E 337 404 418 43C 43E 46A 46C 46E 46F 47F 482 502 517 53D 5B1 5B9 5C2 5F3'
IDS={3:P3,6:P6,5:P5}; IDS={k:[int(x,16) for x in v.split()] for k,v in IDS.items()}
g=random.Random(int(sys.argv[2]) if len(sys.argv)>2 else 1)
def payload(i):
    r=g.random(); d=[g.getrandbits(8) for _ in range(8)]
    if r<.2: d=[g.choice([0,0xff,0x80,0x7f,8,10,0x2a,1,3]) for _ in range(8)]
    if i==0x7fc and g.random()<.9: d=[0x3f,0xf3,g.choice([0xf2,0xfa,0xfa,0xfa,1]),g.randrange(6),g.choice([0,1,1,2]),g.getrandbits(8),0x3a,0xa3]
    if i in(0xc6,0xe1,0x5a8,2) and g.random()<.4: d[0:3]=[255,255,255]
    if i in(0xa8,0x17c) and g.random()<.4: d[2:4]=[0x2a,g.choice([0,1,255])]
    if i==0x7ff and g.random()<.9: a,b=g.getrandbits(8),g.getrandbits(8); d=[0x7f,0xf7,a,a if g.random()<.9 else b,b,b,0x3a,0xa3]
    if i==0x63d: d[0]=g.choice(list(range(12))+list(range(0x7e,0x8b))+[g.getrandbits(8)])
    if i==0x63e: d[0]=g.choice([0,1,2,3,0x10,0x14,0x20,0x24,0x30,0x34,0x40,0x44,g.getrandbits(8)]); d[1]=g.choice([0,1,2,d[1]])
    if i==0x58f: d[0]=g.choice([0x80,0x89,0x89,0x89,0x89,d[0]]); d[1]=g.choice([0,1,2,3]); d[2]=g.choice([0,1,2,3,4,5,6,7,0x41,0x43,0x44,d[2]])
    if i==0x404: d[6]=g.choice([0x80,0x40,0,d[6]])
    if i==0x3b7: d[5]|=g.choice([0,0x41])
    if i in(0x646,0x314): 
        if g.random()<.3: d[0:2]=[3,255]
        if g.random()<.3: d[4:6]=[0x7f,255]
        if g.random()<.3: d[6]=255; d[7]|=0xf0
    if i==0x5b9 and g.random()<.4: d=[g.choice([255,254]) for _ in range(8)]
    if i in(0x699,0x31b,0x5c2) and g.random()<.4: d[3]|=0xf0; 
    return d
def ram(ids=None,maxf=25,only=None):
    m=bytearray(g.getrandbits(8) if g.random()<.7 else g.choice([0,1,2,255]) for _ in range(0x2700))
    m=bytearray(0x1000)+m[0x1000:0x2700]+bytearray(0x5000-0x2700)
    def w(a,v): struct.pack_into('<I',m,a-0x20000000,v)
    t=g.randrange(100); n=g.randrange(maxf); w(0x2000112c,t); w(0x20001128,(t+n)%100)
    w(0x20001134,g.randrange(100)); w(0x20001130,(struct.unpack_from('<I',m,0x1134)[0]+g.choice([0,1,3,15,99]))%100)
    w(0x20001140,g.choice([0,1])); w(0x20001144,g.choice([0,1]))
    for a in(0x20001180,0x20001274,0x20001268): 
        w(a,g.choice([0,1,2,12,500]))
    struct.pack_into('<HH',m,0x25a4,g.choice([0,5,99,100,101]),g.choice([0,5,99,100]))
    if ids:
        for k in range(100):
            i=g.choice(ids) if g.random()<.93 else g.randrange(0x800)
            if only is not None: i=only
            struct.pack_into('<HHBB8B',m,0x1902+16*k,0 if g.random()<.97 else 1,i,g.randrange(2),g.choice([8,8,8,g.randrange(9)]),*payload(i))
    return m
bad=0;stats=collections.Counter()
def cmp(name,sa,ma,m,args=(),ret=None,seed=None):
    global bad
    seed=g.getrandbits(30)
    ra,la,r0a=A.run(sa,bytes(m),args,seed); rb,lb,r0b=B.run(ma,bytes(m),args,seed)
    stats[name]+=1
    ok=ra==rb and la==lb and (ret is None or (r0a&ret)==(r0b&ret))
    if not ok:
        bad+=1
        if bad<=8:
            print('MISMATCH',name,args,[(hex(0x20000000+i),ra[i],rb[i],'was',m[i]) for i in range(0x5000) if ra[i]!=rb[i]][:8],hex(r0a),hex(r0b)); print('  stock',la[:6]);print('  mine ',lb[:6])
N=int(sys.argv[1])
E=[('p3',0x8007a6c,'decodePlatform3',3),('p6',0x8008c94,'decodePlatform6',6),('p5',0x800d718,'decodePlatform5',5)]
for n,sa,ms,p in E:
    ma=M(ms)
    for _ in range(N): cmp(n,sa,ma,ram(IDS[p]))
    for i in range(0x800): cmp(n+'-idsweep',sa,ma,ram(IDS[p],3,i))
ps=M('processDecodedState')
for _ in range(N):
    m=ram(); 
    if g.random()<.7: m[0x167a+0x59]=0xea; m[0x167a+0x5b]|=8
    if g.random()<.5: m[0x167a+0x5e:0x167a+0x66]=m[0x167a+0x50:0x167a+0x58]
    if g.random()<.2: m[0x167a+0x50:0x167a+0x58]=b'\xff'*8
    if g.random()<.3: struct.pack_into('<H',m,0x167a+0x5c,g.choice([0,1,2]))
    m[0x1270]=g.choice([0,1,2,20]); m[0x18ec]=g.choice([0,1]); 
    if g.random()<.4: m[0x127c]=m[0x18ea]
    m[0x167a+10]=g.choice([0,29,30,31,49,50,51,255])
    cmp('process',0x800a216,ps,m)
sm=M('busStateMachine')
for _ in range(N):
    m=ram(sum(IDS.values(),[]),6); m[0x1149]=g.choice([0,1,2,3]); m[0x114a]=g.choice([0,1,9]); cmp('statemachine',0x80075a0,sm,m)
for n,sa,ms in [('steer',0x800a170,'updateSteeringOutput'),('txDrain',0x80074bc,'3can7txDrain'),('tx2Drain',0x8007546,'tx2Drain'),('timers',0x8007752,'timersTick'),('isr',0x8002f24,'CAN_RX0_IRQHandler'),('init',0x8007474,'3can4init'),('7FF',0x8009e2c,'decodeInjection7FF')]:
    ma=M(ms)
    for _ in range(max(200,N//4)):
        m=ram([0x7ff]); 
        if n=='steer': m[0x167a+10]=g.choice([0,29,30,31,49,50,51,255])
        if n=='timers': m[0x114a]=g.choice([0,1,50])
        if n=='isr' and g.random()<.3: struct.pack_into('<I',m,0x1128,(struct.unpack_from('<I',m,0x112c)[0]+g.choice([97,98,99,0]))%100)
        cmp(n,sa,ma,m)
for n,sa,ms in [('enq',0x8007628,'9txEnqueue'),('enq2',0x80076c4,'tx2Enqueue')]:
    ma=M(ms)
    for _ in range(max(200,N//4)): cmp(n,sa,ma,ram([0x123]),(g.getrandbits(29),g.randrange(2),g.randrange(12),0x20001902+16*g.randrange(100)+6))
for v in range(-5,300):
    cmp('conv',0x800a068,M('convertCenter120'),ram(),(v&0xffffffff,),0xff)
    for f in (0,1,2):
        cmp('zone',0x800a0fa,M('radarZoneEii'),ram(),(v&0xffffffff,f),0xff); cmp('zoneWide',0x800a0a2,M('radarZoneWide'),ram(),(v&0xffffffff,f),0xff)
for sa,ms in [(0x80074b2,'busActiveFlag'),(0x8002d20,'enterSleep'),(0x8007458,'transceiverNormal'),(0x8007466,'transceiverStandby')]:
    for _ in range(20): cmp(ms,sa,M(ms),ram(),(),0xff if 'x' not in ms[-3:] and ms[0]!='t' else None)
print(dict(stats)); print('MISMATCHES',bad,'of',sum(stats.values()))
