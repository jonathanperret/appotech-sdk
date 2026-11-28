#!/usr/bin/env python3
"""Native endian/relocation checks and generic OpenRISC regression smoke test."""
import json
from pathlib import Path
import subprocess
from elftools.elf.elffile import ELFFile
SDK=Path(__file__).resolve().parents[1]
CROSS=SDK/'toolchain/install/bin/or1k-appotech-elf-'
OUT=SDK/'build/toolchain-check'
def run(tool,*args):
    return subprocess.check_output([str(CROSS)+tool,*map(str,args)],text=True)
def main():
    OUT.mkdir(exist_ok=True)
    source=OUT/'reloc.S'
    source.write_text('''.section .text
.global _start
_start:
 l.movhi r3,hi(target)
 l.ori r3,r3,lo(target)
 l.jal target
 l.nop
target:
 l.jr r9
 l.nop
.section .data
ptr: .long target
 .short 0x1234
 .byte 0x56,0x78
 .quad 0x0123456789abcdef
 .float -1.25
 .double 2.5
''')
    results={}
    for name,endian in [('native','-EL'),('generic','-EB')]:
        obj=OUT/f'{name}.o';elfpath=OUT/f'{name}.elf'
        run('as',endian,'-o',obj,source)
        run('ld',endian,'-Ttext=0x02180000','-Tdata=0x02181000','-e','_start','-o',elfpath,obj)
        with elfpath.open('rb') as stream:
            elf=ELFFile(stream);order='little' if name=='native' else 'big'
            assert elf.little_endian==(order=='little')
            text=elf.get_section_by_name('.text').data();data=elf.get_section_by_name('.data').data()
            target=0x02180010
            words=[int.from_bytes(text[i:i+4],order) for i in range(0,len(text),4)]
            assert words[:3]==[0x18600218,0xa8630010,0x04000002],words
            assert int.from_bytes(data[:4],order)==target
            assert data[4:6]==(0x1234).to_bytes(2,order)
            assert int.from_bytes(data[8:16],order)==0x0123456789abcdef
            assert int.from_bytes(data[16:20],order)==0xbfa00000
            assert int.from_bytes(data[20:28],order)==0x4004000000000000
            disasm=run('objdump','-dr',elfpath)
            assert 'l.movhi r3,0x218' in disasm and 'l.jal' in disasm
            results[name]={'endianness':order,'relocations':['HI16','LO16','REL26','ABS32'],'disassembly':'passed'}
    c=OUT/'endian.c';c.write_text('unsigned value=0x12345678; unsigned f(unsigned x){return x*37+x/7;}')
    for name,flags in [('native',['-mappotech']),('generic',[])]:
        obj=OUT/f'{name}-c.o';run('gcc',*flags,'-O2','-c',c,'-o',obj)
        with obj.open('rb') as stream:
            elf=ELFFile(stream);assert elf.little_endian==(name=='native')
            assert bool(elf.header.e_flags&1)==(name=='native')
    # C++: g++ compiles exceptions/RTTI/iostream for the native profile and links against libstdc++ with the SDK's C++ link recipe
    # (crtbegin/crtend around the objects, constructors and unwind tables kept).
    cpp=OUT/'smoke.cpp';cpp.write_text('''#include <iostream>
#include <stdexcept>
#include <string>
#include <typeinfo>
struct B{virtual ~B()=default;};struct D:B{};
static std::string global_text("ctor");
int smoke(int x){
    try{if(x>3)throw std::runtime_error("big");}catch(const std::exception &e){std::cout<<e.what()<<std::endl;return -1;}
    B *b=new D;bool ok=dynamic_cast<D*>(b)!=nullptr&&typeid(*b)==typeid(D);delete b;
    return ok?static_cast<int>(global_text.size()):0;
}
extern "C" void _start(){smoke(4);for(;;){}}
// Stand-ins for what the SDK runtime provides (src/runtime.c, src/posix_fatfs.c): this check links the toolchain only.
#include <cstdio>
#include <sys/types.h>
extern "C" {
FILE *const stdin=nullptr;FILE *const stdout=nullptr;FILE *const stderr=nullptr;
void _exit(int){for(;;){}}
void *sbrk(intptr_t){return (void *)-1;}
int open(const char *,int,...){return -1;} int close(int){return -1;}
ssize_t read(int,void *,size_t){return -1;} ssize_t write(int,const void *,size_t){return -1;}
off_t lseek(int,off_t,int){return -1;} int fstat(int,struct stat *){return -1;} int isatty(int){return 0;}
int gettimeofday(struct timeval *,void *){return -1;} int unlink(const char *){return -1;}
}
''')
    obj=OUT/'smoke.o';run('g++','-mappotech','-Os','-std=gnu++17','-ffunction-sections','-fdata-sections','-c',cpp,'-o',obj)
    with obj.open('rb') as stream:
        elf=ELFFile(stream);assert elf.little_endian and elf.header.e_flags&1
        assert any(sec.name.startswith('.gcc_except_table') for sec in elf.iter_sections())
    crtbegin=run('gcc','-print-file-name=crtbegin.o').strip();crtend=run('gcc','-print-file-name=crtend.o').strip()
    elfpath=OUT/'smoke.elf'
    run('g++','-mappotech','-nostartfiles','-L',SDK/'linker/cxx','-T',SDK/'linker/ram.ld',
        '-Wl,-e,_start,--gc-sections,--defsym=APX_HEAP_SIZE=16384,--no-warn-rwx-segments',crtbegin,obj,crtend,'-o',elfpath)
    with elfpath.open('rb') as stream:
        elf=ELFFile(stream);syms=elf.get_section_by_name('.symtab')
        for name in ('__cxa_throw','__gxx_personality_v0','_Unwind_RaiseException','__dynamic_cast','__register_frame_info'):
            assert syms.get_symbol_by_name(name),name
        assert elf.get_section_by_name('.eh_frame')['sh_size']>0 and elf.get_section_by_name('.init_array')['sh_size']>0
    version=run('g++','-dumpfullversion').strip()
    results['c++']={'compiler':version,'exceptions':'linked','rtti':'linked','iostream':'linked','constructors':'.init_array kept'}
    print(json.dumps(results,indent=2))
    (SDK/'build/toolchain-check.json').write_text(json.dumps(results,indent=2)+'\n')
if __name__=='__main__':main()
