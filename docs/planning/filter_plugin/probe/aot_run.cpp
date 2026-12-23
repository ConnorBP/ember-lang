// probe: the ahead-of-time code against the JIT, bit for bit; two instances at once; code stays in read-only .text
#include "audio_pipeline.hpp"
#include "engine.hpp"
#include "ext_math.hpp"
#include "context.hpp"
#include "denormal_guard.hpp"
#include INC
#include <cstdio>
#include <cstring>
#include <cmath>
#include <chrono>
#include <new>
using namespace EmberVst3;
extern "C" void aotTrap(ember::context_t* c,int r,const char*) noexcept { c->last_trap=(ember::TrapReason)r; if(c->has_checkpoint) EMBER_LONGJMP(c->checkpoint,1); abort(); }
struct Inst { std::vector<uint8_t> mem; std::vector<uint8_t> glob; std::vector<void*> disp; ember::context_t* ctx;
  Inst(std::unordered_map<std::string,ember::NativeSig>& nat):mem(k_tab+8*(3+k_nnat)),glob(k_globals,k_globals+sizeof k_globals),disp(k_nslots){
    ctx=new(mem.data()) ember::context_t; void** t=(void**)(mem.data()+k_tab); for(size_t i=0;i<k_nslots;++i) disp[i]=(void*)(CODE+k_slots[i]); t[0]=disp.data(); t[1]=glob.data(); t[2]=(void*)&aotTrap; for(size_t i=0;i<k_nnat;++i) t[3+i]=(void*)nat.at(k_nat[i]).fn_ptr; }
  bool call(size_t slot,int64_t a,int64_t b,int64_t budget=10000000000LL){ ctx->budget_remaining=budget; ctx->call_depth=0; ctx->last_trap=ember::TrapReason::None; ctx->has_checkpoint=true; if(EMBER_SETJMP(ctx->checkpoint)){ctx->has_checkpoint=false;return false;} ember::ember_call_i64_i64(disp[slot],ctx,a,b); ctx->has_checkpoint=false; return true; } };
template<class T,class F> double render(F call,const std::vector<T>&in,std::vector<T>&out,int64_t frames,std::vector<float> pv,int seed){
  auto t0=std::chrono::steady_clock::now(); int64_t blocks[]={512,1,64,37,480,128,7}; int64_t off=0; int bi=seed; out.assign(in.size(),0);
  while(off<frames){ int64_t n=std::min(blocks[bi++%7],frames-off); const T* ip[2]={in.data()+off,in.data()+frames+off}; T* op[2]={out.data()+off,out.data()+frames+off};
    ember::ext_audio::ParameterChange ch[2]; int nc=0; if(bi%5==0){ch[nc++]={0,n/3,float(200+((bi*977)%9000))};} if(bi%211==0){ch[nc++]={5,n/2,float((bi/211)%2)};}
    ember::ext_audio::AudioContext c; c.sample_rate=48000;c.block_size=n;c.num_input_channels=2;c.num_output_channels=2;c.input_buffer_ptr=(int64_t)ip;c.output_buffer_ptr=(int64_t)op;c.sample_precision=sizeof(T)*8;c.parameter_count=pv.size();c.parameter_values_ptr=(int64_t)pv.data();c.parameter_change_count=nc;c.parameter_changes_ptr=nc?(int64_t)ch:0;
    if(!call((int64_t)&c,n)){printf("trap\n");break;} for(int i=0;i<nc;++i) pv[ch[i].param_id]=ch[i].value; off+=n; }
  return std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count(); }
int main(int argc,char**argv){
  ScopedDenormalDisabler dn; const int64_t N=atoi(argv[2]); std::string err; EmberModule jit; if(!jit.compileFile(argv[1],err)){puts(err.c_str());return 1;}
  std::unordered_map<std::string,ember::NativeSig> nat; ember::ext_audio::register_natives(nat); ember::ext_math::register_natives(nat);
  std::vector<float> pv; for(auto&p:jit.declared_params) pv.push_back(p.default_value); pv[1]=0.9f; pv[2]=0.6f;
  std::vector<float> in(2*N),a,b,b2,z; uint32_t r=1; for(auto&x:in){r=r*1664525u+1013904223u; x=(int32_t(r)/2147483648.0f)*0.5f;} std::vector<double> ind(in.begin(),in.end()),da,db;
  Inst A(nat),B(nat),C(nat);
  double tj=render<float>([&](int64_t c,int64_t n){return jit.callProcess(jit.process_f32,c,n);},in,a,N,pv,0);
  double ta=render<float>([&](int64_t c,int64_t n){return A.call(k_slot_f32,c,n);},in,b,N,pv,0);
  // instance B runs a different input between blocks of C, C must equal A
  std::vector<float> junk(2*512,0.25f),jo(2*512); 
  render<float>([&](int64_t c,int64_t n){ const float* ip[2]={junk.data(),junk.data()+512}; float* op[2]={jo.data(),jo.data()+512}; ember::ext_audio::AudioContext q=*(ember::ext_audio::AudioContext*)c; q.input_buffer_ptr=(int64_t)ip;q.output_buffer_ptr=(int64_t)op;q.parameter_change_count=0; B.call(k_slot_f32,(int64_t)&q,n); return C.call(k_slot_f32,c,n);},in,b2,N,pv,0);
  EmberModule jd; jd.compileFile(argv[1],err); Inst D(nat); render<double>([&](int64_t c,int64_t n){return jd.callProcess(jd.process_f64,c,n);},ind,da,N,pv,0); render<double>([&](int64_t c,int64_t n){return D.call(k_slot_f64,c,n);},ind,db,N,pv,0);
  double e=0; for(auto x:a) e+=double(x)*x; 
  printf("rms %.4f  f32 aot==jit %s  two instances independent %s  f64 aot==jit %s  jit %.2f us/frame stereo (%.1f%% of a core at 48k)  aot %.2f us/frame\n",sqrt(e/a.size()),memcmp(a.data(),b.data(),a.size()*4)?"NO":"yes",memcmp(a.data(),b2.data(),a.size()*4)?"NO":"yes",memcmp(da.data(),db.data(),da.size()*8)?"NO":"yes",tj/N*1e6,tj/N*48000*100,ta/N*1e6);
  // control: a budget that runs out must trap back to us through the table, not kill the process
  ember::ext_audio::AudioContext q; q.sample_rate=48000;q.num_input_channels=2;q.num_output_channels=2; const float* ip[2]={junk.data(),junk.data()+512}; float* op[2]={jo.data(),jo.data()+512}; q.input_buffer_ptr=(int64_t)ip;q.output_buffer_ptr=(int64_t)op;q.parameter_count=pv.size();q.parameter_values_ptr=(int64_t)pv.data();
  bool ok=B.call(k_slot_f32,(int64_t)&q,512,5000); printf("budget trap contained: %s (reason %d)\n",ok?"NO":"yes",(int)B.ctx->last_trap);
}
