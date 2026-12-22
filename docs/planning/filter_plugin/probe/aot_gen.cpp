// probe: Ember script -> position-independent machine code (no relocations), as assembler source.
// Every absolute address the emitter baked is replaced by a load from a per-instance table that follows context_t.
#include "audio_pipeline.hpp"
#include "context.hpp"
#include "x64_emitter.hpp"
#include <cstdio>
#include <cstring>
#include <map>
#include <fstream>
using namespace EmberVst3;
static uint64_t rd64(const std::vector<uint8_t>& b, size_t o){uint64_t v;memcpy(&v,&b[o],8);return v;}
static uint32_t rd32(const std::vector<uint8_t>& b, size_t o){uint32_t v;memcpy(&v,&b[o],4);return v;}
static void wr32(std::vector<uint8_t>& b, size_t o, uint32_t v){memcpy(&b[o],&v,4);}
int main(int argc,char**argv){
  EmberModule m; std::string err;
  if(!m.compileFile(argv[1],err)){fprintf(stderr,"compile: %s\n",err.c_str());return 1;}
  const std::string sym=argv[2]; const size_t tab=(sizeof(ember::context_t)+7)/8*8;
  std::map<std::string,int> natIdx; std::vector<std::string> nat; // table: 0 dispatch,1 globals,2 trap,3.. natives
  size_t nabs=0,nnat=0,ntrap=0,ndetail=0,nraw=0,total=0; std::vector<size_t> foff(m.functions.size());
  std::vector<uint8_t> blob; std::map<int,size_t> slotOff;
  // the trap stub's address: take it from any function (it is the constant the emitter baked)
  for(size_t fi=0;fi<m.functions.size();++fi){
    auto b=m.functions[fi].bytes; auto&f=m.functions[fi];
    std::map<uint32_t,int> cell; // offset -> table index
    for(auto&a:f.abs_fixups){++nabs; int t=-1; if(a.kind==ember::AbsFixup::DispatchTableBase)t=0; else if(a.kind==ember::AbsFixup::GlobalsBase)t=1; else {fprintf(stderr,"unsupported fixup kind %d in %s\n",a.kind,f.name.c_str());return 1;} cell[a.code_offset]=t;}
    for(auto&n:f.native_fixups){++nnat; const std::string nm=n.name; if(!natIdx.count(nm)){natIdx[nm]=3+(int)nat.size();nat.push_back(nm);} cell[n.code_offset]=natIdx[nm];}
#if defined(__x86_64__)
    for(auto&[off,t]:cell){
      uint8_t rex=b[off-2],op=b[off-1]; if((rex&0xFE)!=0x48||(op&0xF8)!=0xB8){fprintf(stderr,"unexpected bytes at fixup\n");return 1;}
      int dst=(op&7)|((rex&1)<<3); size_t p=off-2; uint32_t disp=uint32_t(tab+8*t);
      b[p]=0x48|0x01|((dst>=8)?0x04:0); b[p+1]=0x8B; b[p+2]=0x80|((dst&7)<<3)|6; wr32(b,p+3,disp); b[p+7]=0x0F;b[p+8]=0x1F;b[p+9]=0x00; }
    // trap site: mov rdx/r8,detail(10) ; mov r11/rax,stub(10)   (stub = first arg --trap)
    for(size_t i=0;i+20<=b.size();++i){
      if(((b[i]==0x48&&b[i+1]==0xBA)||(b[i]==0x49&&b[i+1]==0xB8)) && ((b[i+10]==0x49&&b[i+11]==0xBB)||(b[i+10]==0x48&&b[i+11]==0xB8))){
        uint64_t det=rd64(b,i+2), stub=rd64(b,i+12); if(det<0x10000||stub<0x10000) continue; (void)det;
        memset(&b[i+2],0,8); ++ndetail;            // detail = null, the reason code stays
        int dst=(b[i+11]&7)|((b[i+10]&1)<<3); size_t p=i+10; b[p]=0x49|((dst>=8)?0x04:0); b[p+1]=0x8B; b[p+2]=0x80|((dst&7)<<3)|6; wr32(b,p+3,uint32_t(tab+16)); b[p+7]=0x0F;b[p+8]=0x1F;b[p+9]=0x00; ++ntrap; i+=19; }}
#elif defined(__aarch64__)
    for(size_t p=0;p+4<=b.size();p+=4){ uint32_t w=rd32(b,p); if((w&0xFF000000u)!=0x58000000u) continue; int32_t im=int32_t((w>>5)&0x7FFFF); if(im&(1<<18)) im-=1<<19; auto it=cell.find(uint32_t(p+im*4)); if(it==cell.end()) continue;
      uint32_t off=uint32_t(tab+8*it->second); wr32(b,p,0xF9400000u|((off/8)<<10)|(19u<<5)|(w&31)); }
    for(auto&[off,t]:cell) memset(&b[off],0,8);
    // trap site: mov x1,#reason ; mov x2,detail (movz/movk..) ; mov x11,stub (movz/movk..) ; blr x11 (0xD63F0160)
    for(size_t p=0;p+4<=b.size();p+=4){ if(rd32(b,p)!=0xD63F0160u) continue; size_t q=p; auto isw=[&](size_t o,int reg){uint32_t w=rd32(b,o);return ((w&0xFF800000u)==0xF2800000u||(w&0xFF800000u)==0xD2800000u)&&(w&31)==(uint32_t)reg;}; size_t s=q; while(s>=4&&isw(s-4,11)) s-=4; if(s==q) continue; size_t d=s; while(d>=4&&isw(d-4,2)) d-=4; if(d==s) continue;
      wr32(b,d,0xD2800002u); for(size_t o=d+4;o<s;o+=4) wr32(b,o,0xD503201Fu); uint32_t off=uint32_t(tab+16); wr32(b,s,0xF9400000u|((off/8)<<10)|(19u<<5)|11u); for(size_t o=s+4;o<q;o+=4) wr32(b,o,0xD503201Fu); ++ntrap;++ndetail; }
#endif
    while(blob.size()%16) blob.push_back(0xCC);
    slotOff[m.program.funcs[fi].slot]=blob.size(); foff[fi]=blob.size(); total+=b.size(); blob.insert(blob.end(),b.begin(),b.end()); (void)nraw;
  }
  std::ofstream s(std::string(argv[3])+".S");
#if defined(__aarch64__)
  s<<".text\n.p2align 4\n.globl "<<sym<<"_code\n"<<sym<<"_code:\n";
#else
  s<<".text\n.p2align 4\n.globl "<<sym<<"_code\n"<<sym<<"_code:\n";
#endif
  for(size_t i=0;i<blob.size();++i){ if(i%16==0) s<<(i?"\n .byte ":" .byte "); else s<<","; s<<int(blob[i]); } s<<"\n.section .note.GNU-stack,\"\",%progbits\n";
  std::ofstream h(std::string(argv[3])+".inc");
  h<<"extern \"C\" const unsigned char "<<sym<<"_code[];\nstatic const size_t k_tab="<<tab<<";\nstatic const size_t k_slots["<<slotOff.size()<<"]={"; for(auto&[k,v]:slotOff) h<<v<<","; h<<"};\nstatic const char* const k_nat[]={"; for(auto&n:nat) h<<"\""<<n<<"\","; h<<"};\n";
  h<<"static const size_t k_nslots="<<slotOff.size()<<", k_nnat="<<nat.size()<<", k_slot_f32="<<m.slots["process_f32"]<<", k_slot_f64="<<m.slots["process_f64"]<<", k_slot_lat="<<m.slots["get_latency"]<<";\nstatic const unsigned char k_globals["<<m.globalStorage.size()<<"]={"; for(auto c:m.globalStorage) h<<int(c)<<","; h<<"};\n";
  std::ofstream d(std::string(argv[3])+".bin",std::ios::binary); d.write((char*)blob.data(),blob.size());
  printf("%s: %zu functions, %zu code bytes, %zu base fixups, %zu native fixups (%zu natives), %zu trap sites, globals %zu bytes, sizeof(context_t)=%zu\n",argv[2],m.functions.size(),total,nabs,nnat,nat.size(),ntrap,m.globalStorage.size(),sizeof(ember::context_t));
}
