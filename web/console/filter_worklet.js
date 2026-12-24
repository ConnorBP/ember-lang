/* filter_worklet.js - the AudioWorkletProcessor behind the console music's lane filters (docs/planning/plan_FILTER_LAB.md 6.1,
 * plan_WASM_BACKEND.md 4.3 and 7). One node per lane (lead, bass, arpeggio): one mono input, one mono output.
 *
 * The filters are the Ember scripts of examples/filters (howl, cascade, prism, squelch) compiled ahead of time to WebAssembly
 * by `ember_cli emit-wasm --profile audio`; this file only moves samples and parameters in and out of them. It is not a
 * second implementation of any filter. The settings of the tune's filter line arrive as a-rate AudioParams scheduled at each
 * note onset (sample accurate); a change of `trig` restarts the cutoff envelope (the glue of the scripts does the envelope and
 * the key tracking). The same settings -> parameter mapping as console/native/pocket_filters.cpp (EmberLaneFilters::start).
 *
 * processorOptions: { rate, quality, modules: [ArrayBuffer x 4] (howl, cascade, prism, squelch), defaults: [[16 floats] x 4] }.
 * Shipped inside filter_modules.js (tools/build_filter_modules.sh) and loaded through a Blob URL, so it works wherever the page does. */
'use strict';
(function () {
  // filter type 1..8 -> [script, Mode, the filter's fifth parameter (-1 = keep its default)]
  var TYPES = [null, [0, 0, 0], [0, 1, 0], [0, 0, 1], [1, 0, 0], [1, 1, 0], [2, 0, 0], [2, 1, 0], [3, 0, -1]];
  var NAMES = ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'];
  var NPARAM = 16;
  var IDLE_PEAK = 1e-5;

  class EmberLane extends AudioWorkletProcessor {
    static get parameterDescriptors() {
      return NAMES.map(function (n) { return { name: n, defaultValue: 0, automationRate: 'a-rate' }; });
    }
    constructor(options) {
      super();
      var o = options.processorOptions;
      this.rate = o.rate;
      this.quality = o.quality ? 1 : 0;
      this.defaults = o.defaults;
      this.inst = [null, null, null, null];
      this.dead = [false, false, false, false];
      this.trapped = false;
      // a throw out of a constructor or process() fires processorerror and the node is silent for good, so every failure
      // here becomes a pass-through (the dry sound) plus one trap message for the page
      try {
        this.mods = o.modules.map(function (b) { return new WebAssembly.Module(b); });
      } catch (e) {
        this.mods = [];
        this.dead = [true, true, true, true];
        this.fail(e);
      }
      this.script = -1;
      this.last = new Float32Array(NAMES.length);   // the parameter values of the previous sample
      this.have = false;
      this.silent = 0;                               // samples of silent input and tail since the lane last sounded
    }
    fail(e) {
      if (this.trapped) return;
      this.trapped = true;
      try { this.port.postMessage({ trap: String(e) }); } catch (e2) { /* ignore */ }
    }
    instance(s) {
      if (this.inst[s]) return this.inst[s];
      var mod = this.mods[s];
      var imports = { ember: {} };
      WebAssembly.Module.imports(mod).forEach(function (i) {
        var f = { tan_f64: Math.tan, exp_f64: Math.exp, log_f64: Math.log }[i.name];
        if (!f) throw new Error('unexpected import ' + i.name);
        imports.ember[i.name] = f;
      });
      var ex = new WebAssembly.Instance(mod, imports).exports;
      var ctx = ex.ember_ctx.value;
      var dv = new DataView(ex.memory.buffer);
      var set64 = function (off, v) { dv.setBigInt64(ctx + off, BigInt(v), true); };
      set64(0, this.rate); set64(16, 1); set64(24, 1); set64(48, 32); set64(80, NPARAM); set64(96, 0); set64(112, 0);
      dv.setBigInt64(Number(dv.getBigInt64(ctx + 32, true)), BigInt(ex.ember_in.value), true);
      dv.setBigInt64(Number(dv.getBigInt64(ctx + 40, true)), BigInt(ex.ember_out.value), true);
      var p = new Float32Array(NPARAM);
      p.set(this.defaults[s]);
      return (this.inst[s] = { ex: ex, p: p });
    }
    // apply the settings of the tune's filter line (the values of the AudioParams at one sample)
    apply(v) {
      var ty = Math.round(v[2]);
      if (ty < 1 || ty > 8) return false;
      var tm = TYPES[ty], inst;
      this.script = tm[0];
      if (this.dead[tm[0]]) return false;
      try { inst = this.instance(tm[0]); } catch (e) { this.dead[tm[0]] = true; this.fail(e); return false; }
      var p = inst.p;
      p[0] = Math.max(20, Math.min(20000, Math.round(v[3])));
      p[1] = Math.fround(Math.max(0, Math.min(15, Math.round(v[4]))) / 15);
      p[2] = Math.fround(Math.max(0, Math.min(15, Math.round(v[7]))) / 15);
      p[3] = tm[1];
      if (tm[2] >= 0) p[4] = tm[2];
      p[5] = this.quality;
      p[7] = 0; p[8] = 0;
      p[11] = Math.fround(Math.max(0, Math.min(15, Math.round(v[5]))) * 6 / 15);
      p[12] = Math.max(1, Math.min(5000, Math.round(v[6])));
      p[13] = Math.fround(Math.max(0, Math.min(15, Math.round(v[8]))) / 15);
      p[14] = v[1];
      p[15] = v[0];
      return true;
    }
    process(inputs, outputs, parameters) {
      var out = outputs[0][0];
      if (!out) return true;
      var n = out.length;
      var inp = inputs[0] && inputs[0][0];
      var arrs = NAMES.map(function (nm) { return parameters[nm]; });
      var self = this;
      // idle: nothing in, nothing ringing for 100 ms -> silence without running the script
      var zero = true;
      if (inp) for (var q = 0; q < n; q++) if (inp[q] !== 0) { zero = false; break; }
      if (zero && this.silent >= this.rate / 10) {
        out.fill(0);
        for (var k = 0; k < arrs.length; k++) this.last[k] = arrs[k][arrs[k].length - 1];
        this.have = true;
        return true;
      }
      var vals = new Float32Array(NAMES.length);
      var a = 0, peak = 0;
      while (a < n) {
        for (var k2 = 0; k2 < arrs.length; k2++) vals[k2] = arrs[k2].length > 1 ? arrs[k2][a] : arrs[k2][0];
        var changed = !this.have;
        for (var k3 = 0; k3 < vals.length && !changed; k3++) if (vals[k3] !== this.last[k3]) changed = true;
        if (changed) { this.apply(vals); this.last.set(vals); this.have = true; }
        var b = a + 1;
        while (b < n) {
          var c = false;
          for (var k4 = 0; k4 < arrs.length; k4++) if (arrs[k4].length > 1 && arrs[k4][b] !== arrs[k4][b - 1]) { c = true; break; }
          if (c) break;
          b++;
        }
        var len = b - a;
        var s = this.script;
        if (s < 0 || this.dead[s]) {
          for (var i = a; i < b; i++) out[i] = inp ? inp[i] : 0;
        } else {
          var inst = this.inst[s], ex = inst.ex, mem = ex.memory.buffer;
          new Float32Array(mem, ex.ember_params.value, NPARAM).set(inst.p);
          var ib = new Float32Array(mem, ex.ember_in.value, len);
          if (inp) ib.set(inp.subarray(a, b)); else ib.fill(0);
          try {
            ex.ember_block(len);
            out.set(new Float32Array(ex.memory.buffer, ex.ember_out.value, len), a);
          } catch (e) {
            this.dead[s] = true;
            for (var j = a; j < b; j++) out[j] = inp ? inp[j] : 0;
            this.fail(e);
          }
        }
        a = b;
      }
      for (var m = 0; m < n; m++) { var y = Math.abs(out[m]); if (y > peak) peak = y; }
      if (zero && peak < IDLE_PEAK) this.silent += n; else this.silent = 0;
      return true;
    }
  }
  registerProcessor('ember-lane', EmberLane);

  // Shared helper for single-instance mix-bus effects (reverb_room, bus_glue) using the exact same WASM import table.
  function instantiateMixModule(buf, defaults, rate, nparam) {
    var mod = new WebAssembly.Module(buf);
    var imports = { ember: {} };
    WebAssembly.Module.imports(mod).forEach(function (i) {
      var f = { tan_f64: Math.tan, exp_f64: Math.exp, log_f64: Math.log }[i.name];
      if (!f) throw new Error('unexpected import ' + i.name);
      imports.ember[i.name] = f;
    });
    var ex = new WebAssembly.Instance(mod, imports).exports;
    var ctx = ex.ember_ctx.value;
    var dv = new DataView(ex.memory.buffer);
    var set64 = function (off, v) { dv.setBigInt64(ctx + off, BigInt(v), true); };
    set64(0, rate); set64(16, 1); set64(24, 1); set64(48, 32); set64(80, nparam); set64(96, 0); set64(112, 0);
    dv.setBigInt64(Number(dv.getBigInt64(ctx + 32, true)), BigInt(ex.ember_in.value), true);
    dv.setBigInt64(Number(dv.getBigInt64(ctx + 40, true)), BigInt(ex.ember_out.value), true);
    var p = new Float32Array(nparam);
    if (defaults) p.set(defaults.slice ? defaults.slice(0, nparam) : defaults);
    return { ex: ex, p: p };
  }

  // Shared room reverb (examples/filters/reverb_room.ember) running 100% wet on the parallel send bus.
  class EmberReverb extends AudioWorkletProcessor {
    static get parameterDescriptors() {
      return [
        { name: 'size', defaultValue: 7, automationRate: 'a-rate' },
        { name: 'damp', defaultValue: 7, automationRate: 'a-rate' },
        { name: 'active', defaultValue: 0, automationRate: 'a-rate' }
      ];
    }
    constructor(options) {
      super();
      var o = options.processorOptions;
      this.rate = o.rate;
      this.quality = o.quality ? 1 : 0;
      this.inst = null;
      this.dead = false;
      this.trapped = false;
      this.silent = this.rate;
      try {
        this.inst = instantiateMixModule(o.module, o.defaults, this.rate, 9);
      } catch (e) {
        this.dead = true;
        this.fail(e);
      }
    }
    fail(e) {
      if (this.trapped) return;
      this.trapped = true;
      try { this.port.postMessage({ trap: String(e) }); } catch (e2) { /* ignore */ }
    }
    process(inputs, outputs, parameters) {
      var out = outputs[0][0];
      if (!out) return true;
      var n = out.length;
      if (this.dead || !this.inst) { out.fill(0); return true; }
      var inp = inputs[0] && inputs[0][0];
      var zero = true;
      if (inp) for (var q = 0; q < n; q++) if (inp[q] !== 0) { zero = false; break; }
      var act = parameters.active[parameters.active.length - 1] > 0.5;
      if (!act && zero && this.silent >= this.rate / 10) { out.fill(0); return true; }
      if (zero && this.silent >= this.rate / 10) { out.fill(0); return true; }
      var p = this.inst.p;
      p[0] = Math.fround(Math.max(0, Math.min(15, Math.round(parameters.size[0]))) / 15);
      p[1] = Math.fround(Math.max(0, Math.min(15, Math.round(parameters.damp[0]))) / 15);
      p[2] = 1.0;          // 100% wet on the parallel send bus
      p[5] = this.quality; // 0 Eco mono, 1 Good stereo
      p[8] = 0.0;
      var ex = this.inst.ex, mem = ex.memory.buffer;
      new Float32Array(mem, ex.ember_params.value, 9).set(p);
      var ib = new Float32Array(mem, ex.ember_in.value, n);
      if (inp) ib.set(inp.subarray(0, n)); else ib.fill(0);
      try {
        ex.ember_block(n);
        out.set(new Float32Array(ex.memory.buffer, ex.ember_out.value, n));
      } catch (e) {
        this.dead = true;
        out.fill(0);
        this.fail(e);
        return true;
      }
      var peak = 0;
      for (var m = 0; m < n; m++) { var y = Math.abs(out[m]); if (y > peak) peak = y; }
      if (zero && peak < IDLE_PEAK) this.silent += n; else this.silent = 0;
      return true;
    }
  }
  registerProcessor('ember-reverb', EmberReverb);

  // Music-bus glue compressor + kick sidechain ducker (examples/filters/bus_glue.ember).
  var GLUE_PRESETS = [
    [0.0, 1.0, 12.0, 120.0, 6.0, 0.0],    // 0: off (unity compression so kick ducking runs alone)
    [-14.0, 2.5, 12.0, 120.0, 6.0, 1.5],  // 1: gentle
    [-18.0, 3.0, 15.0, 160.0, 8.0, 2.5],  // 2: warm
    [-16.0, 4.0, 25.0, 90.0, 4.0, 2.0]    // 3: punch
  ];
  class EmberGlue extends AudioWorkletProcessor {
    static get parameterDescriptors() {
      return [
        { name: 'preset', defaultValue: 0, automationRate: 'a-rate' },
        { name: 'mix', defaultValue: 15, automationRate: 'a-rate' },
        { name: 'duckAmt', defaultValue: 0, automationRate: 'a-rate' },
        { name: 'duckRel', defaultValue: 140, automationRate: 'a-rate' },
        { name: 'kickTrig', defaultValue: 0, automationRate: 'a-rate' }
      ];
    }
    constructor(options) {
      super();
      var o = options.processorOptions;
      this.rate = o.rate;
      this.quality = o.quality ? 1 : 0;
      this.inst = null;
      this.dead = false;
      this.trapped = false;
      this.silent = this.rate;
      this.lastKick = 0;
      try {
        this.inst = instantiateMixModule(o.module, o.defaults, this.rate, 13);
      } catch (e) {
        this.dead = true;
        this.fail(e);
      }
    }
    fail(e) {
      if (this.trapped) return;
      this.trapped = true;
      try { this.port.postMessage({ trap: String(e) }); } catch (e2) { /* ignore */ }
    }
    process(inputs, outputs, parameters) {
      var out = outputs[0][0];
      if (!out) return true;
      var n = out.length;
      var inp = inputs[0] && inputs[0][0];
      var preset = Math.max(0, Math.min(3, Math.round(parameters.preset[0])));
      var duckAmt = Math.max(0, Math.min(15, Math.round(parameters.duckAmt[0])));
      var kt = parameters.kickTrig[parameters.kickTrig.length - 1];
      if (this.dead || !this.inst || (preset <= 0 && duckAmt <= 0)) {
        if (inp) out.set(inp.subarray(0, n)); else out.fill(0);
        return true;
      }
      var zero = true;
      if (inp) for (var q = 0; q < n; q++) if (inp[q] !== 0) { zero = false; break; }
      if (zero && this.silent >= this.rate / 10 && kt === this.lastKick) { out.fill(0); return true; }
      var gp = GLUE_PRESETS[preset];
      var p = this.inst.p;
      p[0] = gp[0]; p[1] = gp[1]; p[2] = gp[2]; p[3] = gp[3]; p[4] = gp[4]; p[5] = gp[5];
      p[6] = Math.fround(duckAmt / 15);
      p[7] = Math.max(20, Math.min(500, Math.round(parameters.duckRel[0])));
      p[8] = 0.0;
      p[9] = kt > 8388608 ? (kt % 8388608) : kt;
      p[10] = preset <= 0 ? 1.0 : Math.fround(Math.max(0, Math.min(15, Math.round(parameters.mix[0]))) / 15);
      p[11] = 0.0;
      p[12] = this.quality;
      this.lastKick = kt;
      var ex = this.inst.ex, mem = ex.memory.buffer;
      new Float32Array(mem, ex.ember_params.value, 13).set(p);
      var ib = new Float32Array(mem, ex.ember_in.value, n);
      if (inp) ib.set(inp.subarray(0, n)); else ib.fill(0);
      try {
        ex.ember_block(n);
        out.set(new Float32Array(ex.memory.buffer, ex.ember_out.value, n));
      } catch (e) {
        this.dead = true;
        if (inp) out.set(inp.subarray(0, n)); else out.fill(0);
        this.fail(e);
        return true;
      }
      var peak = 0;
      for (var m = 0; m < n; m++) { var y = Math.abs(out[m]); if (y > peak) peak = y; }
      if (zero && peak < IDLE_PEAK) this.silent += n; else this.silent = 0;
      return true;
    }
  }
  registerProcessor('ember-glue', EmberGlue);
})();
