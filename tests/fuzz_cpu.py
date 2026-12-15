# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 EduardoVibe
import ctypes,random,sys,collections
from unicorn import *; from unicorn.arm_const import *
from capstone import *
L=ctypes.CDLL(sys.argv[1]); N=int(sys.argv[2]); random.seed(int(sys.argv[3]))
L.t_code.restype=L.t_ram.restype=ctypes.c_void_p
RB=0x14000000
R=[UC_ARM_REG_R0+i for i in range(13)]+[UC_ARM_REG_SP,UC_ARM_REG_LR,UC_ARM_REG_PC]
mis=[0]
def hk(u,t,a,s,v,d):
    if a%s: mis[0]=1
def new():
    u=Uc(UC_ARCH_ARM,UC_MODE_ARM); u.ctl_set_cpu_model(UC_CPU_ARM_TI925T); u.mem_map(0x1000,0x1000); u.mem_map(RB,0x10000)
    u.hook_add(UC_HOOK_MEM_READ|UC_HOOK_MEM_WRITE,hk); return u
uc=new()
mA=Cs(CS_ARCH_ARM,CS_MODE_ARM); mT=Cs(CS_ARCH_ARM,CS_MODE_THUMB)
v5={'clz','blx','bkpt','pld','ldrd','strd','smlabb','qadd','svc','mcr','mrc','cdp','ldc','stc','mcrr','mrrc','bxj','udf'}
bad=0;ok=0;retry=0;skip=0;cov=collections.Counter()
for n in range(N):
    thumb=random.random()<.5
    regs=[]
    for i in range(16):
        k=random.random()
        regs.append(RB+0x4000+4*random.randrange(0x1000) if k<.5 else random.randrange(0,64)*4 if k<.75 else random.getrandbits(32))
    regs[15]=0x1800; fl=random.getrandbits(4)<<28; cpsr=fl|0xd3|(0x20 if thumb else 0)
    if thumb: op=random.getrandbits(16); b=op.to_bytes(2,'little')+b'\xc0\x46'
    else:
        op=random.getrandbits(28)|(0xe<<28 if random.random()<.8 else random.randrange(15)<<28)
        b=op.to_bytes(4,'little')
    i=list((mT if thumb else mA).disasm(b,0x1800))
    if not i: skip+=1; continue
    m=i[0].mnemonic.split('.')[0]
    if i[0].size==4 and thumb or any(m.startswith(x) for x in v5) or (m.startswith(('sm','q','sx','ux','us','ss','sh','uh','uq','uma','pk','rev','sel','cps','set','cb','it','nop','yield','wf','sev','hint','dbg','mls','movw','movt','bf','sbf','ubf','rbit','ldrex','strex','clrex','mrs','msr','swp','stc2','v','f','rfe','srs','ldrt','strt','ldrbt','strbt','ldrht','strht','ldrsbt','ldrsht','dmb','dsb','isb','lda','stl','crc','tt','hvc','smc','eret','hlt','sdiv','udiv')) and not m.startswith(('smull','smlal','mrs','msr','swp','umull','umlal')) or m in('smlald','smlaldx','smlalbb','smlalbt','smlaltb','smlaltt')) : skip+=1; continue
    if m.startswith(('msr','mrs')) : skip+=1; continue
    if not thumb:
        # UNPREDICTABLE: PC in multiply/writeback/register shift, rd==rn with writeback
        rn,rd,rs,rm=(op>>16)&15,(op>>12)&15,(op>>8)&15,op&15; cl=(op>>25)&7
        if cl==0 and op&0x90==0x90 and (15 in(rn,rd,rm) or (op&0x60==0 and (15==rs or rn==rm or rn==rd or rd==rm))): skip+=1; continue
        if cl==0 and op&0x90==0x90 and op&0x60 and ((not op>>24&1 or op>>21&1) and rn==rd): skip+=1; continue
        if cl==0 and op&0x90==0x10 and 15 in(rn,rd,rs,rm): skip+=1; continue
        if cl in(0,1) and rd==15: skip+=1; continue
        if cl in(2,3) and ((not op>>24&1 or op>>21&1) and (rn==15 or rn==rd) or rm==15 and cl==3 or rd==15): skip+=1; continue
        if cl in(2,3) and not op>>24&1 and op>>21&1: skip+=1; continue
        if cl==4 and (rn==15 or op&0xffff==0 or op>>22&1 or (op>>21&1 and op>>rn&1) or op&0x8000): skip+=1; continue
        if cl==1 and (op>>20&0x1f) in(0x10,0x12,0x14,0x16): skip+=1; continue
    else:
        if op>>12==12 and (op&0xff==0 or op>>((op>>8)&7)&1): skip+=1; continue
        if op>>8 in (0xb4,0xbc) and op&0xff==0: skip+=1;continue
        if op>>8 in(0x47,0xbd): skip+=1; continue
        if op>>9==0x23 and op&0x87==0x87: skip+=1;continue
    ram=bytes(random.getrandbits(8) for _ in range(64))*1024
    page=ram[:4096]; ctypes.memmove(L.t_code(),page,4096); uc.mem_write(0x1000,page)   # same initial state on both sides
    ctypes.memmove(L.t_ram(),ram,65536); ctypes.memmove(L.t_code()+0x800,b,4)
    a=(ctypes.c_uint32*16)(*regs); c=ctypes.c_uint32(cpsr)
    if L.t_run(a,ctypes.byref(c)): skip+=1; continue
    def ref(u):   # run 1 instruction in Unicorn
        u.mem_write(0x1000,page); u.mem_write(0x1800,b); u.ctl_remove_cache(0x1000,0x2000); u.mem_write(RB,ram)
        u.reg_write(UC_ARM_REG_CPSR,cpsr)
        for k in range(15): u.reg_write(R[k],regs[k])
        mis[0]=0; u.emu_start(0x1800|thumb,0x1800+len(b) if not thumb else 0x1802,count=1)
    try: ref(uc)
    except UcError as e: skip+=1; continue
    if mis[0]: skip+=1; continue
    ur=[uc.reg_read(x) for x in R]; uf=uc.reg_read(UC_ARM_REG_CPSR)
    mask=0xf0000020 
    if m.startswith(('mul','mla','smull','umull','smlal','umlal')): mask=0xc0000020
    um=bytes(uc.mem_read(RB,65536))+bytes(uc.mem_read(0x1000,4096)); mm=ctypes.string_at(L.t_ram(),65536)+ctypes.string_at(L.t_code(),4096)
    cov[m]+=1
    if [q for q in a]!=ur or um!=mm:   # mismatch: confirm on a fresh instance with no translation cache
        uc=new(); retry+=1
        try: ref(uc)
        except UcError: skip+=1; continue
        ur=[uc.reg_read(q) for q in R]; uf=uc.reg_read(UC_ARM_REG_CPSR); um=bytes(uc.mem_read(RB,65536))+bytes(uc.mem_read(0x1000,4096))
    if [x for x in a]!=ur or (uf^c.value)&mask or um!=mm:
        bad+=1
        if bad<12: print('DIFF',hex(op),'T' if thumb else 'A',i[0].mnemonic,i[0].op_str,[(k,hex(a[k]),hex(ur[k])) for k in range(16) if a[k]!=ur[k]],hex(c.value),hex(uf),um==mm)
    else: ok+=1
print('retried',retry,'ok',ok,'mismatches',bad,'skipped',skip,'mnemonics',len(cov))
