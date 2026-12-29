"""Compare pinned original x86 CRT memory effects/ABI with native wrappers."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import unittest

import pefile
from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EBX, UC_X86_REG_EDI,
                              UC_X86_REG_EFLAGS, UC_X86_REG_ESI, UC_X86_REG_ESP)

from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT/"build/tests/crt-native"
PIN = "0da6d4937077afb7f6e1659d645df95a4918b6fd951b3758f4a176b08c4dca98"
ARENA, STOP, STACK = 0x30000000,0x400000,0x308000
INITIAL = bytes((i*73+(i>>4)*17+0x35)&255 for i in range(16384))


def cases():
    for owner in (0x10014fb0,0x10015320):
        for n in range(41):
            for align in range(4):
                for delta in (-128,-3,-2,-1,0,1,2,3,128):
                    yield owner,n,align,delta,0
        for n in (255,256,257,511,512,513,1023,1024,2047,2048,2049):
            for align in (0,1,2,3,7,15):
                for delta in sorted({0,1,-1,16,-16,65,-65,n-1,1-n,n,-n,n+1,-n-1}):
                    for sse in (0,1):
                        yield owner,n,align,delta,sse
    for n in (*range(41),255,256,257,1023,1024,2048):
        for align in range(16):
            for value in (0,1,255,256,-1):
                for sse in (0,1):
                    yield 0x10014a20,n,align,value,sse
    for n in (*range(41),63,64,65,255,256,257,1024):
        for align in (0,1,2,3,7,15):
            # Compare unsigned bytes at the first or last position.
            for mismatch in (0,-1,1,-2,2):
                yield 0x100158e6,n,align,mismatch,0
    for n in (*range(18),31,32,63,255,4095,4096):
        for align in (-3,-2,-1,0,1,2,3,7,15):
            yield 0x100144d0,n,align,0,0


PREFIX = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef void (*void_fn)(void);
static uint8_t arena[16384],stack[256];
static uint32_t g_eax,g_ecx,g_edx,g_ebx,g_ebp,g_esi,g_edi,g_esp;
static int fallback_calls,missing,added,disabled;
static const char *execution_mode,*legacy_mode;
static void *pointer(uint32_t address) {
    if(address>=0x30000000u&&address<0x30004000u)return arena+(address-0x30000000u);
    assert(address>=0x308000u&&address<0x308100u);return stack+(address-0x308000u);
}
static int void_vm_readable(uint32_t address,uint32_t count) {
    return address>=0x30000000u && (uint64_t)address+count<=0x30004000u;
}
#define GPTR(address) pointer((uint32_t)(address))
#define MEM32(address) (*(uint32_t *)GPTR(address))
#define ARG(i) MEM32(g_esp+4u+(i)*4u)
static void original(void) {++fallback_calls;g_eax=0xbad0u;g_esp+=4;}
static const uint32_t exports[]={0x10014fb0u,0x10015320u,0x10014a20u,0x100158e6u,0x100144d0u};
static void_fn installed[5];
static unsigned entry(uint32_t va) {
    for(unsigned i=0;i<5;++i)if(va==exports[i])return i;
    abort();
}
static void_fn void_dispatch_find(uint32_t va) {
    unsigned i=entry(va);
    return missing?NULL:(installed[i]?installed[i]:original);
}
static void void_dispatch_add(uint32_t va,void_fn fn) {
    installed[entry(va)]=fn;++added;
}
static void void_log(const char *text,...) {(void)text;}
static const char *fixture_getenv(const char *name) {
    if(!strcmp(name,"BIOSHOCK_NATIVE_CRT"))return disabled?"0":NULL;
    if(!strcmp(name,"BIOSHOCK_EXECUTION_MODE"))return execution_mode;
    assert(!strcmp(name,"UT3_EXECUTION_MODE"));return legacy_mode;
}
#define getenv fixture_getenv
'''
HARNESS = r'''
static void args(uint32_t destination,uint32_t source,uint32_t count) {
    g_esp=0x308000;MEM32(g_esp)=0xdead0000;
    MEM32(g_esp+4)=destination;MEM32(g_esp+8)=source;MEM32(g_esp+12)=count;
    g_ebx=0xb1234567;g_ebp=0x71234567;g_esi=0x51234567;g_edi=0x61234567;
    g_ecx=0xc1234567;g_edx=0xd1234567;
}
static void expect_fallback(unsigned i,uint32_t dst,uint32_t src,uint32_t n) {
    args(dst,src,n);g_eax=0x12345678;crt_mode=-1;
    assert(!void_bs1_crt_leaf(exports[i])&&g_eax==0x12345678&&g_esp==0x308000);
    installed[i]();
    assert(fallback_calls==1&&g_eax==0xbad0u&&g_esp==0x308004);
    fallback_calls=0;
}
int main(void) {
    missing=1;void_crt_native_init();assert(!added);missing=0;void_crt_native_init();assert(added==5);
    void_crt_native_init();assert(added==5);
    assert(crt_span(0xffffffffu,1,0x308000)&&!crt_span(0xffffffffu,2,0x308000));
    assert(!void_bs1_crt_leaf(0x12345678));
    for(unsigned i=0;i<5;++i) {
        disabled=1;expect_fallback(i,0x30000000,0,0);disabled=0;
        execution_mode="exact";expect_fallback(i,0x30000000,0,0);execution_mode=NULL;
        legacy_mode="exact";expect_fallback(i,0x30000000,0,0);legacy_mode=NULL;
        expect_fallback(i,0xfffffff0u,0x30000000,32);
        expect_fallback(i,0x307ffcu,0x30000000,8);
        g_esp=8;assert(!void_bs1_crt_leaf(exports[i]));
        g_esp=UINT32_MAX-3;assert(!void_bs1_crt_leaf(exports[i]));
        if(i==4)continue;
        expect_fallback(i,0x30000000,0x30000000,64u*1024u*1024u+1);
        if(i!=2) {
            expect_fallback(i,0x30000000,0xfffffff0u,32);
            expect_fallback(i,0x30000000,0x308004,8);
        }
        args(0xffffffffu,0xffffffffu,0);installed[i]();
        assert(!fallback_calls&&g_eax==(i==3?0u:0xffffffffu)&&g_esp==0x308004u);
    }
    memset(arena,1,sizeof arena);
    expect_fallback(4,0x30003ff0,0,0);
    arena[sizeof arena-1]=0;
    args(0x30003ff0,0,0);assert(void_bs1_crt_leaf(0x100144d0)&&g_eax==15);
    uint8_t initial[16384],expected[16384];
    for(unsigned i=0;i<sizeof initial;++i)initial[i]=(uint8_t)(i*73+(i>>4)*17+0x35);
    for(unsigned direct=0;direct<2;++direct)for(unsigned i=0;i<sizeof vectors/sizeof *vectors;++i) {
        const int64_t *r=vectors[i];uint32_t source=8192u+(uint32_t)r[2];
        uint32_t va=(uint32_t)r[0],destination=source;
        uint32_t n=(uint32_t)r[1];memcpy(arena,initial,sizeof arena);memcpy(expected,initial,sizeof expected);
        if(va==0x100158e6) {
            destination=4096;
            memset(arena+destination,128,n);memset(arena+source,128,n);
            if(n && r[3])arena[destination+((r[3]==1||r[3]==-1)?0:n-1)]=r[3]<0?0:255;
            memcpy(expected,arena,sizeof arena);
        } else if(va==0x100144d0) {
            memset(arena+source,255,n);arena[source+n]=0;
            memcpy(expected,arena,sizeof arena);
        } else {
            if(va!=0x10014a20)destination=(uint32_t)((int64_t)source+r[3]);
            for(uint32_t j=0;j<n;++j)expected[destination+j]=va==0x10014a20?(uint8_t)r[3]:initial[source+j];
        }
        args(0x30000000u+destination,r[0]==0x10014a20?(uint32_t)r[3]:0x30000000u+source,n);
        if(direct)assert(void_bs1_crt_leaf(va));else installed[entry(va)]();
        assert(!memcmp(arena,expected,sizeof arena)&&!fallback_calls&&g_eax==(uint32_t)r[5]&&g_esp==0x308004u);
        assert(g_ebx==0xb1234567&&g_ebp==0x71234567&&g_esi==0x51234567&&g_edi==0x61234567);
        assert(MEM32(0x308000)==0xdead0000);
    }
    printf("PASS native CRT: %zu pinned x86 vectors via direct and import paths, overlap, fill, compare, page-bounded length, cdecl ABI and fallback\n",sizeof vectors/sizeof *vectors);
    return 0;
}
'''


class NativeCRT(unittest.TestCase):
    def test_original_oracle_and_native(self):
        raw=(ROOT/"generated/input/msvcr80.dll").read_bytes()
        self.assertEqual(hashlib.sha256(raw).hexdigest(),PIN)
        pe=pefile.PE(data=raw,fast_load=True)
        base=pe.OPTIONAL_HEADER.ImageBase
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
        exports={entry.name:base+entry.address for entry in pe.DIRECTORY_ENTRY_EXPORT.symbols}
        for name,va in ((b"memcpy",0x10014fb0),(b"memmove",0x10015320),(b"memset",0x10014a20),
                        (b"memcmp",0x100158e6),(b"strlen",0x100144d0)):
            self.assertEqual(exports[name],va,name)
        vm=Uc(UC_ARCH_X86,UC_MODE_32)
        vm.mem_map(base,(pe.OPTIONAL_HEADER.SizeOfImage+4095)&-4096)
        vm.mem_write(base,pe.get_memory_mapped_image())
        vm.mem_map(ARENA,len(INITIAL));vm.mem_map(0x300000,0x10000);vm.mem_map(STOP,4096)
        vectors=[]
        for row in cases():
            owner,n,align,extra,sse=row
            source=8192+align
            destination=source if owner==0x10014a20 else source+extra
            initial=bytearray(INITIAL)
            if owner==0x100158e6:
                destination=4096
                initial[destination:destination+n]=initial[source:source+n]=bytes([128])*n
                if n and extra:
                    initial[destination+(0 if abs(extra)==1 else n-1)]=0 if extra<0 else 255
                result=(extra>0)-(extra<0) if n else 0
            elif owner==0x100144d0:
                initial[source:source+n+1]=bytes([255])*n+bytes(1)
                result=n
            else:
                result=ARENA+destination
            expected=initial.copy()
            if owner not in (0x100158e6,0x100144d0):
                expected[destination:destination+n]=bytes([extra&255])*n if owner==0x10014a20 else INITIAL[source:source+n]
            vm.mem_write(ARENA,bytes(initial));vm.mem_write(0x10095948,struct.pack("<I",sse))
            vm.mem_write(STACK,struct.pack("<4I",STOP,ARENA+destination,(extra&0xffffffff) if owner==0x10014a20 else ARENA+source,n))
            for reg,value in ((UC_X86_REG_ESP,STACK),(UC_X86_REG_EBP,0x71234567),(UC_X86_REG_EBX,0xb1234567),
                              (UC_X86_REG_ESI,0x51234567),(UC_X86_REG_EDI,0x61234567),(UC_X86_REG_EFLAGS,0x246)):
                vm.reg_write(reg,value)
            vm.emu_start(owner,STOP,count=100000)
            self.assertEqual(vm.mem_read(ARENA,len(INITIAL)),expected,row)
            self.assertEqual(vm.reg_read(UC_X86_REG_EAX),result&0xffffffff,row)
            vectors.append((*row,vm.reg_read(UC_X86_REG_EAX)))
            self.assertEqual(vm.reg_read(UC_X86_REG_ESP),STACK+4,row)
            for reg,value in ((UC_X86_REG_EBP,0x71234567),(UC_X86_REG_EBX,0xb1234567),(UC_X86_REG_ESI,0x51234567),(UC_X86_REG_EDI,0x61234567)):
                self.assertEqual(vm.reg_read(reg),value,row)
            self.assertFalse(vm.reg_read(UC_X86_REG_EFLAGS)&0x400,row)
        OUT.mkdir(parents=True,exist_ok=True)
        actual=(ROOT/"android/host/crt_native.c").read_text().replace('#include "host.h"',"")
        table="static const int64_t vectors[][6]={\n"+"".join("{"+",".join(map(str,r))+"},\n" for r in vectors)+"};\n"
        probe=OUT/"probe.c";probe.write_text(PREFIX+actual+table+HARNESS)
        env,linker=environment("x64")
        obj,binary=OUT/"probe.obj",OUT/"probe.exe"
        for command in ([str(CLANG),"/nologo","/O2","/W4","/WX","/std:c11","/clang:--target=x86_64-pc-windows-msvc","/c",str(probe),"/Fo"+str(obj)],
                        [str(linker),"/nologo",str(obj),"/OUT:"+str(binary)],[str(binary)],
                        [str(CLANG.with_name("clang.exe")),"--target=aarch64-linux-android29","-O2","-std=gnu11",str(probe),"-Wl,-z,max-page-size=16384","-o",str(OUT/"test-crt-native")]):
            result=subprocess.run(command,cwd=ROOT,env=env,capture_output=True,text=True,timeout=60)
            self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        (OUT/"receipt.json").write_text(json.dumps(dict(result="PASS",original_sha256=PIN,vectors=len(vectors),
            sources_sha256={p:hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in ("android/host/crt_native.c","tests/test_crt_native.py")}),indent=2)+"\n")


if __name__=="__main__":
    unittest.main()
