# The plan's examples, run on today's console

The five examples of `docs/planning/plan_GPU_SHADERS.md` as Ember that today's console already runs: the shader function is `px`, the
planned built-ins (`lit`, `dither`, `pget` inside a shader, `ray`, `walk`, `sget`) are stand-ins, and the pixels are worked out on the CPU a few
at a time because a tick may do 1,000,000 units of work. They prove the examples' logic and pictures, not their speed.

```
cat plasma.body.ember run_rows.ember > x.ember          # also water and warp
cat cave.body.ember run_quarter_rows.ember > x.ember
cat voxel.body.ember run_eighths.ember > x.ember
console_run x.ember --backend jit --ticks 160 --dump 158 --dump-lit --out OUT --quiet     # cave: 590 and 585; voxel: 2960 and 2955
```
