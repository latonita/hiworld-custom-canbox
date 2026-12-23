import sys,re,subprocess,capstone,difflib
P='D:/IDE/arm-none-eabi-gcc/bin/arm-none-eabi-'
O='C:/Users/latonita/AppData/Local/Temp/claude/s/729910691349/scratchpad/canre/enc/'
ST=open('reference/2782-H1N4LNF30A-230427.app.bin','rb').read();B=0x8002000
md=capstone.Cs(capstone.CS_ARCH_ARM,capstone.CS_MODE_THUMB|capstone.CS_MODE_MCLASS)
F={'CAN_RX0_IRQHandler':(0x8002f24,0x8002f2c),'busActiveFlag':(0x80074b2,0x80074bc),'timersTick':(0x8007752,0x8007768),'transceiverNormal':(0x8007458,0x8007466),'3can4init':(0x8007474,0x80074b2),'txDrain':(0x80074bc,0x8007546),'dispatchByPlatform':(0x800a148,0x800a170),'busStateMachine':(0x80075a0,0x8007628),'9txEnqueue':(0x8007628,0x80076c4),'radarZoneEii':(0x800a0fa,0x800a148),'updateSteeringOutput':(0x800a170,0x800a1d8),'convertCenter120':(0x800a068,0x800a0a2)}
def toks(b,a):
    o=[]
    for i in md.disasm(b,a):
        t=i.mnemonic+' '+i.op_str
        t=re.sub(r'\[pc, #[^\]]*\]','[pc]',t)
        if i.mnemonic[0]=='b' and '#' in i.op_str or i.mnemonic.startswith('cb'): t=re.sub(r'#0x[0-9a-f]+|#\d+','T',t)
        o.append(t)
    return o
for opt in ['-O0','-O1','-Os','-O1 -fno-optimize-sibling-calls -fno-schedule-insns2']:
    objs=[]
    for f in ['services/can_bus','logic/can_decode','logic/interrupts_can']:
        o=O+f.replace('/','_')+'.o'
        subprocess.check_call([P+'g++','-std=c++17','-mcpu=cortex-m4','-mthumb','-mfloat-abi=soft',*opt.split(),'-ffreestanding','-fno-common','-ffunction-sections','-fno-exceptions','-fno-rtti','-fno-unwind-tables','-fno-asynchronous-unwind-tables','-Iapp/include','-Iapp/hal','-Iapp/services','-Iapp/logic','-c','app/'+f+'.cpp','-o',o]); objs.append(o)
    r=[]
    for n,(a,e) in F.items():
        for o in objs:
            sy=[l.split() for l in subprocess.check_output([P+'nm','-S',o],text=True).splitlines()]
            sy=[l for l in sy if len(l)==4 and l[2]in'T' and n in l[3]]
            if sy:
                nm,sz=sy[0][3],int(sy[0][1],16)
                subprocess.check_call([P+'objcopy','-O','binary','-j','.text.'+nm,o,O+'x.bin']); b=open(O+'x.bin','rb').read()[:sz]
                s=toks(ST[a-B:e-B],a); m=toks(b,0)
                r.append('%s %d/%dB %.0f%%%s'%(n,len(b),e-a,100*difflib.SequenceMatcher(None,s,m,False).ratio(),' IDENT' if s==m else ''))
    print(opt,'\n  '+'\n  '.join(r))
