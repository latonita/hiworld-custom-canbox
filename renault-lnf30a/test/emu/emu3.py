src=open('emu.py').read().split("class M:")[0];exec(src)
# call-order trace of main: every bl target that is a top-level task
T={0:{0x8002dc2:'load',0x8003396:'delay',0x80032f6:'time',0x8002df2:'wwdg',0x800781a:'clk',0x800a434:'io',0x8007474:'can',0x800a99c:'kp',0x800b564:'hu',0x8002d44:'kick',0x8007798:'edge',0x800b08e:'kps',0x80074bc:'tx',0x80075a0:'bus',0x800a5ac:'out',0x800bca2:'rxtx',0x8002d4c:'save'},
 1:{sym[k]:v for k,v in {'svc::params::load':'load','svc::delay::ms':'delay','svc::sched::start':'time','wwdg_init':'wwdg','svc::clock::init':'clk','svc::io::statusLinesInit':'io','svc::can::init':'can','logic::keypad::init':'kp','svc::hu::init':'hu','wwdg_kick':'kick','svc::clock::blinkEdgeDetect':'edge','logic::keypad::service':'kps','svc::can::txDrain':'tx','logic::can::busStateMachine':'bus','svc::io::writeStatusLines':'out','svc::hu::rxTxService':'rxtx','svc::params::save':'save'}.items()}}
def go(w,img,entry,med,slow,extra=()):
    u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS);u.mem_map(0x08000000,0x20000);u.mem_write(0x08002000,img);u.mem_map(0x20000000,0x6000);u.mem_map(0x40000000,0x30000)
    log=[];ks=[0];idle=[]
    def h(u,a,n,_):
        if a in T[w] or a in extra:
            if a in T[w]:
                t=T[w][a];log.append(t)
                if t=='kick':
                    ks[0]+=1;i=ks[0]
                    idle.append((int.from_bytes(u.mem_read(0x20001178,4),'little'),u.mem_read(0x2000167a,1)[0],int.from_bytes(u.mem_read(0x20001278,4),'little')))
                    if i%2==0:u.mem_write(med,b'\1')
                    if i%3==0:u.mem_write(slow,b'\1')
                    if i==5:u.mem_write(0x20001178,(3599).to_bytes(4,'little'))
                    if i>14:u.emu_stop();return
            u.reg_write(UC_ARM_REG_PC,u.reg_read(UC_ARM_REG_LR)|1)
    u.hook_add(UC_HOOK_CODE,h);u.reg_write(UC_ARM_REG_SP,0x20000600);u.emu_start(entry|1,0x08001000,count=200000);return log,idle
g=sym['ram::g_appRam']
# locate the sched flags through takeMed/takeSlow disassembly-independent probe
d=subprocess.check_output([P+'gdb','-batch','-ex','p 1','core.elf'],text=True) if 0 else ''
def flag(fn):
    u=Uc(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS);u.mem_map(0x08000000,0x20000);u.mem_write(0x08002000,ours);u.mem_map(0x20000000,0x6000);r=[]
    u.hook_add(UC_HOOK_MEM_READ,lambda u,t,a,s,v,_:r.append(a) if a>=0x20000600 else None)
    u.reg_write(UC_ARM_REG_SP,0x20000600);u.reg_write(UC_ARM_REG_LR,0x08001001);u.emu_start(sym[fn]|1,0x08001000,count=50);return r[0]
m,s=flag('svc::sched::takeMed'),flag('svc::sched::takeSlow')
a=go(0,stock,0x800b478,0x20001119,0x20001120);b=go(1,ours,sym['main'],m,s,(sym['rcc_set_bus_prescalers_div4'],sym['rcc_apb1_periph_clock']))
print(a[0]==b[0],a[1]==b[1]);print(a[0][:22]);print(a[1]);print(hex(m),hex(s),hex(g))
if a!=b:print(b)
