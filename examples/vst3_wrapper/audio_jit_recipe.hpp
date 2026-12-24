// audio_jit_recipe.hpp - the audio JIT's pass recipe and its default option words, in one place for everything that compiles an
// audio script the way the VST wrapper does: audio_pipeline.cpp (run-time compile) and ember_aot (the build-time compile of the
// built-in filters; the console's music and Cinderbox run that code). The passes never change a float result (no reassociation,
// no fusing, no reordering of float operations), so a faster recipe keeps every output bit for bit.
#pragma once

namespace EmberVst3 {

// The audio ABI is one module compiled at once, so `inline` may take any function of it.
inline constexpr const char* kAudioPassRecipe =
    "inline,ssa,constprop,forward,copyprop,instcombine,cse,gvn,licm,lsr,bounds-elim,boolbranch,dce,dse,simplifycfg,spill_elim,peephole";
// What "default" means for EMBER_AUDIO_JIT and filter_bench --opts (parse_audio_jit_options).
inline constexpr const char* kDefaultAudioJitSpec = "passes,regalloc,inline,samples,forward,operands,cmpbr,index,layout,framesp,cold,norm,divc,intidx,direct,nodepth,regs,consts,boolbr,mathops";

}  // namespace EmberVst3
