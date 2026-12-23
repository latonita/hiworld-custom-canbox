import sys,random,subprocess,struct
sys.path.insert(0,'uc')
from unicorn import *; from unicorn.arm_const import *
P='D:/IDE/arm-none-eabi-gcc/bin/arm-none-eabi-'
stock=open('D:/Repos/car/android-radio/canbox-n32l406-rebuild/renault-lnf30a/reference/2782-H1N4LNF30A-230427.app.bin','rb').read()
ours=open('core.bin','rb').read()
sym={}
for l in subprocess.check_output([P+'nm','-C','core.elf'],text=True).splitlines():
    a=l.split(None,2)
    if len(a)==3 and '()::' not in a[2]: sym[a[2].split('(')[0]]=int(a[0],16)
REGS=[UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3]
# name: (stock addr, our symbol, nargs logged)
H={'gpio_write':(0x800252e,'gpio_write_pin',3),'gpio_init':(0x8002494,'gpio_init_pin',3),'gpio_read':(0x800254c,'gpio_read_pin',2),
 'delay':(0x800337e,'svc::delay::busyLong',1),'key':(0x800ac98,'svc::hu::sendKeyFrame',None),
 'tim_get':(0x8006fdc,'tim_get_it_status',2),'tim_clr':(0x8006ffe,'tim_clear_it_pending',2),
 'exti_get':(0x80045de,'exti_get_it_status',1),'exti_clr':(0x8004600,'exti_clear_it_pending',1),
 'fatal':(0x8002e68,'fatal_error_reset',1),
 'cansleep':(0x8002d20,'svc::can::enterSleep',0),'xcvr':(0x8007466,'svc::can::transceiverStandby',0),
 'adcdma':(0x800352c,'adc_dma_cmd',2),'adcen':(0x8003516,'adc_enable',2),'adcsw':(0x8003582,'adc_sw_start_regular',2),
 'usartoff':(0x80030a8,'usart_disable',0),'apb1':(0x8005cd8,'rcc_apb1_periph_clock',2),
 'nvicgrp':(0x80033cc,'nvic_set_priority_grouping',1),'afio':(0x80054c8,'exti_set_line_source',2),
 'stop':(0x8005664,'pwr_enter_stop',2),
 'kick':(0x8002d44,'wwdg_kick',0),'hsi':(0x80046dc,'rcc_enable_hsi_for_flash',0),'unlock':(0x8004724,'flash_unlock',0),
 'lock':(0x8004730,'flash_lock',0),'erase':(0x80047bc,'flash_erase_page',1),'prog':(0x8004abe,'flash_program_word',2),
 'schedms':(0x8007970,'svc::sched::onMillisecond',0),'clk':(0x800782e,'svc::clock::tick',0)}
class M:
    def __init__(s,img,which):
        s.w=which;u=s.u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS)
        u.mem_map(0x08000000,0x20000);u.mem_write(0x08002000,img);u.mem_map(0x20000000,0x6000)
        u.mem_map(0x40000000,0x30000);u.mem_map(0xE0000000,0x100000)
        s.h={}
        for k,v in H.items():
            a=v[0] if which==0 else sym.get(v[1])
            if a: s.h[a&~1]=(k,v[2])
        u.hook_add(UC_HOOK_CODE,s.code)
    def code(s,u,a,n,_):
        if a==0x08001000: u.emu_stop();return
        s.n+=1
        if a in s.h and a!=s.entry:
            k,n=s.h[a];r=[u.reg_read(x) for x in REGS]
            if k=='key': r=[r[2]&255,r[3]&255] if s.w==0 else [r[0]&255,r[1]&255]
            else: r=r[:n]
            if k!='kick' or 1: s.log.append((k,*r))
            ret=0
            if k=='gpio_read': ret=s.rng.choice([0,0,1]) if s.rnd else s.pins.get((r[0],r[1]),0)
            if k in('tim_get','exti_get','cansleep','hsi'): ret=s.flag
            u.reg_write(UC_ARM_REG_R0,ret);u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR)|1)
            if k=='fatal':u.emu_stop()
    def run(s,entry,args=(),ram=None,flag=1,seed=0,pins=None):
        u=s.u;s.entry=entry&~1;s.log=[];s.n=0;s.flag=flag;s.rng=random.Random(seed);s.rnd=pins is None;s.pins=pins or {}
        if ram is not None:u.mem_write(0x20000F00,ram)
        for i,x in enumerate(args):u.reg_write(REGS[i],x&0xffffffff)
        u.reg_write(UC_ARM_REG_SP,0x20000600);u.reg_write(UC_ARM_REG_LR,0x08001001)
        u.emu_start(entry|1,0x08001000,count=3000000)
        return u.reg_read(UC_ARM_REG_R0),s.log,bytes(u.mem_read(0x20000F00,0x2200))
A=M(stock,0);B=M(ours,1);RN=random.Random(1)
def ram():
    b=bytearray(RN.choice([0,0,1,2,3,4,5,10,11,0x40,0x80,0xC2,0xEA,0xFF,RN.randrange(256)]) for _ in range(0x2200))
    return b
def fix(b,a,v):b[a-0x20000F00:a-0x20000F00+len(v)]=v
def diff(name,sa,oa,n=300,args=None,prep=None,ret=False,flag=None,drop=()):
    bad=0;first=None
    for i in range(n):
        r=ram()
        if prep:prep(r)
        ar=args() if args else ();f=RN.choice([0,1]) if flag is None else flag
        try:
            x=A.run(sa,ar,bytes(r),f,i);y=B.run(oa,ar,bytes(r),f,i)
        except UcError as e: print(name,'EMU',e);return
        lx=[t for t in x[1] if t[0] not in drop];ly=[t for t in y[1] if t[0] not in drop]
        if lx!=ly or x[2]!=y[2] or (ret and (x[0]&0xffff)!=(y[0]&0xffff)):
            bad+=1
            if first is None:
                first=(i,[(hex(0x20000F00+k),p,q) for k,(p,q) in enumerate(zip(x[2],y[2])) if p!=q][:6],[z for z in zip(lx,ly) if z[0]!=z[1]][:4],len(lx),len(ly),x[0],y[0])
    print('%-26s %d/%d equal'%(name,n-bad,n),first or '')
def kp(r):
    o=lambda *a:struct.pack('<%dI'%len(a),*a);gA,gB=0x40010800,0x40010c00
    fix(r,0x2000128c,o(gB,gB,gA,gA));fix(r,0x2000129c,o(gB,gA,gA))
    fix(r,0x200010e0,struct.pack('<4H',1,2,16,32));fix(r,0x200010e8,struct.pack('<3H',0x800,0x80,2))
    k=RN.randrange(1,12);
    if RN.random()<.7:fix(r,0x20001160,bytes([k if RN.random()<.7 else 0]))
    if RN.random()<.5:fix(r,0x2000116b,bytes([RN.choice([0,k])]))
    if RN.random()<.5:fix(r,0x20001278,bytes(4))
S=sym
diff('writeStatusLines',0x800a5ac,S['svc::io::writeStatusLines'],3000)
diff('statusLinesInit',0x800a434,S['svc::io::statusLinesInit'],2)
diff('statusLinesShutdown',0x800a4d8,S['svc::io::statusLinesShutdown'],2)
diff('buzzerPhaseTick',0x800a966,S['svc::io::buzzerPhaseTick10ms'])
diff('keypad::init',0x800a99c,S['logic::keypad::init'],3)
diff('keypad::service',0x800b08e,S['logic::keypad::service'],4000,prep=kp)
diff('keypad::timersTick',0x800b0c4,S['logic::keypad::timersTick10ms'])
if 'logic::keypad::repeatHeldKey' in S: diff('keypad::repeat',0x800afd8,S['logic::keypad::repeatHeldKey'],500)
diff('params::defaults',0x8009c08,S['svc::params::defaultsAndStateInit'],1000)
def cm(r): fix(r,0x2000167a+9,bytes([RN.randrange(0x10,0x1f)]))
diff('params::applyFlags',0x8009990,S['svc::params::applyFeatureFlags'],500,prep=cm)
pg=bytes(RN.randrange(256) for _ in range(0x180));[m.u.mem_write(0x0801F800,pg) for m in(A,B)]
diff('params::load',0x8002dc2,S['svc::params::load'],5)
def same(r):
    if RN.random()<.5: r[0x20001320-0x20000F00:0x20001380-0x20000F00]=r[0x200012a8-0x20000F00:0x20001308-0x20000F00]
diff('params::save',0x8002d4c,S['svc::params::save'],40,prep=same)
diff('TIM2_IRQHandler',0x8002f64,S['TIM2_IRQHandler'],1000)
diff('TIM3_IRQHandler',0x8002fde,S['TIM3_IRQHandler'],20)
diff('EXTI9_5',0x8002f30,S['EXTI9_5_IRQHandler'],20)
diff('EXTI15_10',0x8003032,S['EXTI15_10_IRQHandler'],20)
pw=('gpio_write','gpio_init','nvicgrp','afio')
diff('shutdownDeepSleep',0x800331a,S['svc::power::shutdownDeepSleep'],20)
for nm,a in (('parseDigits3p1',0x800b1b4),('parseDigits4',0x800b26a),('parseDigits3',0x800b36c),('parseDigits2',0x800b3f4),('parseDigits1',0x800b44e)):
    k='svc::misc::'+nm
    if k in S:
        def pr(r):fix(r,0x20002000,bytes(RN.choice(b'0123456789 .x-9') for _ in range(5)))
        diff(nm,a,S[k],2000,args=lambda:(0x20002000,),prep=pr,ret=True)
    else:print(nm,'not linked')
if 'svc::misc::bitfieldExtract' in S:
    diff('bitfieldExtract',0x800b192,S['svc::misc::bitfieldExtract'],1000,args=lambda:(RN.randrange(256),RN.randrange(8),RN.randrange(8)),ret=True)
    diff('fill',0x800b150,S['svc::misc::fill'],100,args=lambda:(0x20002000,RN.randrange(256),RN.randrange(200)))
# start-up: RAM image after scatter, stop at main
def boot(m,entry,stop):
    m.u.mem_write(0x20000F00,b'\xA5'*0x2200);m.entry=0;m.n=0;m.log=[];m.u.reg_write(UC_ARM_REG_SP,0x20000600)
    m.u.emu_start(entry|1,stop,count=2000000);return bytes(m.u.mem_read(0x20001000,0x2028)),hex(m.u.reg_read(UC_ARM_REG_PC))
x=boot(A,0x8002400,0x800200c);y=boot(B,S['_start_c'],S['main']);print('startup RAM equal',x[0]==y[0],x[1],y[1],y[0][0xdc:0xe0].hex())
