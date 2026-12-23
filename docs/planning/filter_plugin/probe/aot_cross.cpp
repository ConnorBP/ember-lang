#include "audio_pipeline.hpp"
#include "ext_math.hpp"
#include "thin_lower.hpp"
#include "thin_emit.hpp"
#include "lexer.hpp"
#include "binding_builder.hpp"
#include "lifecycle.hpp"
#include <cstdio>
using namespace ember;
namespace ember { CompiledFn emit_arm64(const ThinFunction&, const CodeGenCtx&); }
int main(int c,char**v){ std::string src=EmberVst3::readTextFile(v[1]); auto lx=tokenize(src,"s"); auto ps=parse(std::move(lx.toks)); Program p=std::move(ps.program); auto slots=assign_script_slots(p);
 std::unordered_map<std::string,NativeSig> nat; ext_audio::register_natives(nat); ext_math::register_natives(nat); auto lay=build_struct_layouts(p); p.string_xor_key=0; auto ck=sema(p,nat,slots,PERM_FFI,nullptr,&lay); if(!ck.ok){puts("sema");return 1;}
 HostGlobalsLayout gl; std::string e; compute_host_globals_layout(p,lay,gl,&e); GlobalsBlock g; register_host_globals(p,gl,g,&e); g.base=0x1000;
 auto fnv=[](uint64_t h,const std::vector<uint8_t>&b){for(auto x:b){h^=x;h*=1099511628211ull;}return h;};
 for(int t=0;t<3;++t){ uint64_t h=1469598103934665603ull; size_t n=0; int bad=0; for(auto&f:p.funcs){ CodeGenCtx x; x.globals_base=0x1000;x.dispatch_base=0x2000;x.globals_index=&g.index;x.globals_offsets=&g.offsets;x.globals_types=&g.types;x.natives=&nat;x.script_slots=&slots;x.structs=&lay;x.use_context_reg=true;x.enable_ir_backend=true;x.safe_defaults(); x.target_arch=t==0?TargetArch::X64_Win64:TargetArch::X64_SysV;
   auto thf=lower_function(f,x); if(thf.blocks.empty()){++bad;continue;} CompiledFn o; try{ o=t==2?emit_arm64(thf,x):emit_x64(thf,x);}catch(std::exception&ex){printf("throw %s\n",ex.what());++bad;continue;}
   for(auto&nf:o.native_fixups) for(int i=0;i<8;++i) o.bytes[nf.code_offset+i]=0; h=fnv(h,o.bytes); n+=o.bytes.size(); if(o.bytes.empty())++bad; }
  printf("%-6s bytes=%zu failed=%d hash=%016lx\n",t==0?"win64":t==1?"sysv":"arm64",n,bad,(unsigned long)h);} }
