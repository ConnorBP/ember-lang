# filter_lab report: /home/connor/ember-lang-plugin/tests/filter_lab/controls.flab

- script: `/home/connor/ember-lang-plugin/tests/filter_lab/controls.flab` ()
- tier: quick, FTZ: on (as the VST wrapper), seed 1

| check | file:line | expected | outcome | verdict |
|---|---|---|---|---|
| response#1 | rbj_lp_f64.flab:8 | PASS | PASS | ok |
| cutoff#1 | rbj_lp_f64.flab:9 | PASS | PASS | ok |
| cutoff#2 | rbj_lp_f64.flab:10 | PASS | PASS | ok |
| slope#1 | rbj_lp_f64.flab:11 | PASS | PASS | ok |
| resonance#1 | rbj_lp_f64.flab:12 | PASS | PASS | ok |
| thd#1 | rbj_lp_f64.flab:13 | PASS | PASS | ok |
| dc#1 | rbj_lp_f64.flab:14 | PASS | PASS | ok |
| stability#1 | rbj_lp_f64.flab:15 | PASS | PASS | ok |
| denormal#1 | rbj_lp_f64.flab:16 | PASS | PASS | ok |
| zipper#1 | rbj_lp_f64.flab:17 | PASS | PASS | ok |
| glide#1 | rbj_lp_f64.flab:18 | PASS | PASS | ok |
| blocks#1 | rbj_lp_f64.flab:19 | PASS | PASS | ok |
| precision#1 | rbj_lp_f64.flab:20 | PASS | PASS | ok |
| channels#1 | rbj_lp_f64.flab:21 | PASS | PASS | ok |
| reload#1 | rbj_lp_f64.flab:22 | PASS | PASS | ok |
| rate_change#1 | rbj_lp_f64.flab:23 | PASS | PASS | ok |
| cpu#1 | rbj_lp_f64.flab:24 | PASS | PASS | ok |
| response#1 | filter_vst.flab:12 | PASS | PASS | ok |
| cutoff#1 | filter_vst.flab:13 | PASS | PASS | ok |
| slope#1 | filter_vst.flab:14 | PASS | PASS | ok |
| resonance#1 | filter_vst.flab:15 | PASS | PASS | ok |
| dc#1 | filter_vst.flab:16 | PASS | PASS | ok |
| stability#1 | filter_vst.flab:17 | PASS | PASS | ok |
| blocks#1 | filter_vst.flab:18 | PASS | PASS | ok |
| precision#1 | filter_vst.flab:19 | PASS | PASS | ok |
| channels#1 | filter_vst.flab:20 | PASS | PASS | ok |
| reload#1 | filter_vst.flab:21 | PASS | PASS | ok |
| glide#1 | filter_vst.flab:22 | PASS | PASS | ok |
| response#1 | filter_vst_broken.flab:11 | FAIL | FAIL | ok |
| resonance#1 | filter_vst_broken.flab:12 | FAIL | FAIL | ok |
| dc#1 | filter_vst_broken.flab:13 | PASS | PASS | ok |
| stability#1 | filter_vst_broken.flab:14 | PASS | PASS | ok |
| blocks#1 | filter_vst_broken.flab:15 | PASS | PASS | ok |
| precision#1 | filter_vst_broken.flab:16 | PASS | PASS | ok |
| channels#1 | filter_vst_broken.flab:17 | PASS | PASS | ok |
| reload#1 | filter_vst_broken.flab:18 | PASS | PASS | ok |
| response#1 | onepole_tpt.flab:7 | PASS | PASS | ok |
| cutoff#1 | onepole_tpt.flab:8 | PASS | PASS | ok |
| slope#1 | onepole_tpt.flab:9 | PASS | PASS | ok |
| slope#2 | onepole_tpt.flab:12 | FAIL | FAIL | ok |
| denormal#1 | onepole_tpt.flab:13 | PASS | PASS | ok |
| dc#1 | onepole_tpt.flab:14 | PASS | PASS | ok |
| blocks#1 | onepole_tpt.flab:15 | PASS | PASS | ok |
| channels#1 | onepole_tpt.flab:16 | PASS | PASS | ok |
| reload#1 | onepole_tpt.flab:17 | PASS | PASS | ok |
| thd#1 | shaper_cubic.flab:4 | PASS | PASS | ok |
| thd#2 | shaper_cubic.flab:7 | FAIL | FAIL | ok |
| thd#3 | shaper_cubic.flab:10 | FAIL | FAIL | ok |
| blocks#1 | shaper_cubic.flab:11 | PASS | PASS | ok |
| precision#1 | shaper_cubic.flab:12 | PASS | PASS | ok |
| dc#1 | dc_offset.flab:5 | FAIL | FAIL | ok |
| blocks#1 | dc_offset.flab:6 | PASS | PASS | ok |
| channels#1 | dc_offset.flab:7 | PASS | PASS | ok |
| response#1 | delay8.flab:6 | PASS | PASS | ok |
| latency#1 | delay8.flab:7 | PASS | PASS | ok |
| blocks#1 | delay8.flab:8 | PASS | PASS | ok |
| reload#1 | delay8.flab:9 | PASS | PASS | ok |
| response#1 | m_nosmooth.flab:12 | PASS | PASS | ok |
| dc#1 | m_nosmooth.flab:13 | PASS | PASS | ok |
| stability#1 | m_nosmooth.flab:14 | FAIL | FAIL | ok |
| blocks#1 | m_nosmooth.flab:15 | PASS | PASS | ok |
| channels#1 | m_nosmooth.flab:16 | PASS | PASS | ok |
| reload#1 | m_nosmooth.flab:17 | PASS | PASS | ok |
| zipper#1 | m_nosmooth.flab:18 | FAIL | FAIL | ok |
| glide#1 | m_nosmooth.flab:19 | FAIL | FAIL | ok |
| response#1 | m_fixedsmooth.flab:9 | PASS | PASS | ok |
| dc#1 | m_fixedsmooth.flab:10 | PASS | PASS | ok |
| stability#1 | m_fixedsmooth.flab:11 | PASS | PASS | ok |
| blocks#1 | m_fixedsmooth.flab:12 | PASS | PASS | ok |
| channels#1 | m_fixedsmooth.flab:13 | PASS | PASS | ok |
| reload#1 | m_fixedsmooth.flab:14 | PASS | PASS | ok |
| glide#1 | m_fixedsmooth.flab:15 | FAIL | FAIL | ok |
| response#1 | m_blocksmooth.flab:9 | PASS | PASS | ok |
| dc#1 | m_blocksmooth.flab:10 | PASS | PASS | ok |
| stability#1 | m_blocksmooth.flab:11 | PASS | PASS | ok |
| channels#1 | m_blocksmooth.flab:12 | PASS | PASS | ok |
| reload#1 | m_blocksmooth.flab:13 | PASS | PASS | ok |
| blocks#1 | m_blocksmooth.flab:14 | FAIL | FAIL | ok |
| zipper#1 | m_blocksmooth.flab:15 | FAIL | FAIL | ok |
| response#1 | m_ratecache.flab:9 | PASS | PASS | ok |
| cutoff#1 | m_ratecache.flab:10 | PASS | PASS | ok |
| blocks#1 | m_ratecache.flab:11 | PASS | PASS | ok |
| reload#1 | m_ratecache.flab:12 | PASS | PASS | ok |
| rate_change#1 | m_ratecache.flab:13 | FAIL | FAIL | ok |
| response#1 | m_savepartial.flab:8 | PASS | PASS | ok |
| cutoff#1 | m_savepartial.flab:9 | PASS | PASS | ok |
| dc#1 | m_savepartial.flab:10 | PASS | PASS | ok |
| stability#1 | m_savepartial.flab:11 | PASS | PASS | ok |
| blocks#1 | m_savepartial.flab:12 | PASS | PASS | ok |
| channels#1 | m_savepartial.flab:13 | PASS | PASS | ok |
| reload#1 | m_savepartial.flab:14 | FAIL | FAIL | ok |
| response#1 | m_sharedstate.flab:8 | PASS | PASS | ok |
| cutoff#1 | m_sharedstate.flab:9 | PASS | PASS | ok |
| dc#1 | m_sharedstate.flab:10 | PASS | PASS | ok |
| reload#1 | m_sharedstate.flab:11 | PASS | PASS | ok |
| channels#1 | m_sharedstate.flab:12 | FAIL | FAIL | ok |
| response#1 | m_pathsplit.flab:9 | PASS | PASS | ok |
| cutoff#1 | m_pathsplit.flab:10 | PASS | PASS | ok |
| blocks#1 | m_pathsplit.flab:11 | PASS | PASS | ok |
| channels#1 | m_pathsplit.flab:12 | PASS | PASS | ok |
| reload#1 | m_pathsplit.flab:13 | PASS | PASS | ok |
| precision#1 | m_pathsplit.flab:14 | FAIL | FAIL | ok |
| response#1 | m_dc.flab:8 | PASS | PASS | ok |
| stability#1 | m_dc.flab:9 | PASS | PASS | ok |
| blocks#1 | m_dc.flab:10 | PASS | PASS | ok |
| reload#1 | m_dc.flab:11 | PASS | PASS | ok |
| dc#1 | m_dc.flab:12 | FAIL | FAIL | ok |
| response#1 | m_noprewarp.flab:10 | FAIL | FAIL | ok |
| cutoff#1 | m_noprewarp.flab:11 | FAIL | FAIL | ok |
| denormal#1 | m_noprewarp.flab:12 | PASS | PASS | ok |
| dc#1 | m_noprewarp.flab:13 | PASS | PASS | ok |
| blocks#1 | m_noprewarp.flab:14 | PASS | PASS | ok |
| reload#1 | m_noprewarp.flab:15 | PASS | PASS | ok |
| response#1 | m_noflush.flab:9 | PASS | PASS | ok |
| slope#1 | m_noflush.flab:10 | PASS | PASS | ok |
| dc#1 | m_noflush.flab:11 | PASS | PASS | ok |
| blocks#1 | m_noflush.flab:12 | PASS | PASS | ok |
| channels#1 | m_noflush.flab:13 | PASS | PASS | ok |
| reload#1 | m_noflush.flab:14 | PASS | PASS | ok |
| denormal#1 | m_noflush.flab:15 | FAIL | FAIL | ok |
| response#1 | m_latency0.flab:7 | PASS | PASS | ok |
| blocks#1 | m_latency0.flab:8 | PASS | PASS | ok |
| reload#1 | m_latency0.flab:9 | PASS | PASS | ok |
| latency#1 | m_latency0.flab:10 | FAIL | FAIL | ok |
| selfosc#1 | m_nosat_cascade.flab:10 | FAIL | FAIL | ok |
| compress#1 | m_nosat_cascade.flab:11 | FAIL | FAIL | ok |
| response#1 | m_nosat_cascade.flab:12 | PASS | PASS | ok |
| blocks#1 | m_nosat_cascade.flab:13 | PASS | PASS | ok |
| contrast#1 | m_lateclip_howl.flab:9 | FAIL | FAIL | ok |
| response#1 | m_lateclip_howl.flab:10 | PASS | PASS | ok |
| blocks#1 | m_lateclip_howl.flab:11 | PASS | PASS | ok |
| response#1 | m_noos_howl.flab:11 | FAIL | FAIL | ok |
| alias#1 | m_noos_howl.flab:12 | FAIL | FAIL | ok |
| latency#1 | m_noos_howl.flab:13 | FAIL | FAIL | ok |
| blocks#1 | m_noos_howl.flab:14 | PASS | PASS | ok |
| nonosc#1 | m_norfloor_prism.flab:9 | FAIL | FAIL | ok |
| response#1 | m_norfloor_prism.flab:10 | PASS | PASS | ok |
| blocks#1 | m_norfloor_prism.flab:11 | PASS | PASS | ok |
| response#1 | m_noprewarp_howl.flab:10 | FAIL | FAIL | ok |
| cutoff#1 | m_noprewarp_howl.flab:11 | FAIL | FAIL | ok |
| selfosc#1 | m_noprewarp_howl.flab:12 | FAIL | FAIL | ok |
| blocks#1 | m_noprewarp_howl.flab:13 | PASS | PASS | ok |
| nlref#1 | m_hotdrive_prism.flab:12 | FAIL | FAIL | ok |
| alias#1 | m_hotdrive_prism.flab:13 | FAIL | FAIL | ok |
| response#1 | m_hotdrive_prism.flab:14 | PASS | PASS | ok |
| blocks#1 | m_hotdrive_prism.flab:15 | PASS | PASS | ok |
| nonosc#1 | m_longring_prism.flab:8 | FAIL | FAIL | ok |
| blocks#1 | m_longring_prism.flab:9 | PASS | PASS | ok |
| decay#1 | m_trapezoid_prism.flab:12 | FAIL | FAIL | ok |
| nlref#1 | m_trapezoid_prism.flab:13 | FAIL | FAIL | ok |
| nlref#2 | m_trapezoid_prism.flab:14 | FAIL | FAIL | ok |
| nlref#3 | m_trapezoid_prism.flab:15 | FAIL | FAIL | ok |
| response#1 | m_trapezoid_prism.flab:16 | PASS | PASS | ok |
| blocks#1 | m_trapezoid_prism.flab:17 | PASS | PASS | ok |
| silence#1 | m_bracketfirst_prism.flab:11 | FAIL | FAIL | ok |
| response#1 | m_bracketfirst_prism.flab:12 | PASS | PASS | ok |
| blocks#1 | m_bracketfirst_prism.flab:13 | PASS | PASS | ok |
| nonfinite#1 | m_noguard_cascade.flab:9 | FAIL | FAIL | ok |
| response#1 | m_noguard_cascade.flab:10 | PASS | PASS | ok |
| blocks#1 | m_noguard_cascade.flab:11 | PASS | PASS | ok |

RESULT: OK (160 checks, 0 unexpected)

## response#1 (rbj_lp_f64.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=10 | worst 0.00007 dB @1395 Hz, 0.0003 deg @1335 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=10 | worst 0.00004 dB @16718 Hz, 0.0005 deg @16718 Hz (nl -151 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=0.7071 | worst 0.00000 dB @15554 Hz, 0.0000 deg @20465 Hz (nl -150 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=2 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21064 Hz (nl -149 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=10 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21064 Hz (nl -146 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![rbj_lp_f64_flab_response_1](plots/rbj_lp_f64_flab_response_1.svg)

data: `data/rbj_lp_f64_flab_response_1.csv`

## cutoff#1 (rbj_lp_f64.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 Q=0.7071 | -3dB at 99.995 Hz (-0.088 cents) | 100.000 Hz +/- 0.5 cents (set cutoff) |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.983 Hz (-0.029 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |
| PASS | fs=48000 Cutoff=8000 Q=0.7071 | -3dB at 7999.803 Hz (-0.043 cents) | 8000.000 Hz +/- 0.5 cents (set cutoff) |

## cutoff#2 (rbj_lp_f64.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 Q=2 | -3dB at 148.410 Hz (+0.000 cents) | 148.410 Hz +/- 0.5 cents (rbj_lp) |
| PASS | fs=48000 Cutoff=1000 Q=2 | -3dB at 1481.976 Hz (+0.000 cents) | 1481.976 Hz +/- 0.5 cents (rbj_lp) |
| PASS | fs=48000 Cutoff=8000 Q=2 | -3dB at 10826.474 Hz (-0.000 cents) | 10826.474 Hz +/- 0.5 cents (rbj_lp) |

## slope#1 (rbj_lp_f64.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=200 Q=0.7071 | -12.227 dB/oct over 1600..3200 Hz | -12.227 +/- 0.05 (rbj_lp) |

## resonance#1 (rbj_lp_f64.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=2 | peak 6.301 dB @935.46 Hz Q=1.7341 (+0.000 dB, -0.00 cents, dQ 0.00%) | peak 6.301 dB @935.46 Hz Q=1.7341 (rbj_lp) |
| PASS | fs=48000 Cutoff=1000 Q=5 | peak 14.022 dB @989.79 Hz Q=4.9110 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 14.022 dB @989.79 Hz Q=4.9110 (rbj_lp) |
| PASS | fs=48000 Cutoff=1000 Q=10 | peak 20.011 dB @997.42 Hz Q=9.9776 (+0.000 dB, +0.00 cents, dQ 0.00%) | peak 20.011 dB @997.42 Hz Q=9.9776 (rbj_lp) |

## thd#1 (rbj_lp_f64.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=1000.5 level=-6.0 Cutoff=4000 | THD -177.07 dB; H2=-183.2 H3=-190.4 H4=-184.4 H5=-186.8 | THD in [-1e+09, -100] dB |

## dc#1 (rbj_lp_f64.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |

## stability#1 (rbj_lp_f64.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.031 | all finite, peak <= 16 |

## denormal#1 (rbj_lp_f64.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 | 0 subnormal output samples in the last 2.0 s | 0 (FTZ off) |

## zipper#1 (rbj_lp_f64.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | sidebands at carrier +/- m*fs/512: -50.4 dB | <= -46 dB |

## glide#1 (rbj_lp_f64.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 4.069 ms | 4.000 ms +/- 8% |
| PASS | fs=96000  | 63% rise 4.035 ms | 4.000 ms +/- 8% |

## blocks#1 (rbj_lp_f64.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (rbj_lp_f64.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 7.45e-09 (4.01e-08 of peak) | <= 2^-23 of peak |

## channels#1 (rbj_lp_f64.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (rbj_lp_f64.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (rbj_lp_f64.flab:23, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+0.000dB 44100Hz:+0.000dB | within 0.1 dB |

## cpu#1 (rbj_lp_f64.flab:24, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | stereo 48k | 330.8 ns per sample per channel (median of 5, includes compile) | printed only (--gate-time gates) |

## response#1 (filter_vst.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.01283 dB @68 Hz, 0.0353 deg @63 Hz (nl -88 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.01419 dB @57 Hz, 0.0723 deg @51 Hz (nl -84 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=10 | worst 0.03427 dB @53 Hz, 0.3371 deg @50 Hz (nl -85 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00004 dB @1683 Hz, 0.0002 deg @16479 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00010 dB @1260 Hz, 0.0011 deg @986 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=10 | worst 0.00011 dB @1044 Hz, 0.0011 deg @1000 Hz (nl -106 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=0.7071 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21371 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=2 | worst 0.00000 dB @17208 Hz, 0.0000 deg @15111 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=15000 Q=10 | worst 0.00001 dB @15331 Hz, 0.0001 deg @14895 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |

![filter_vst_flab_response_1](plots/filter_vst_flab_response_1.svg)

data: `data/filter_vst_flab_response_1.csv`

## cutoff#1 (filter_vst.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 Q=0.7071 | -3dB at 100.011 Hz (+0.191 cents) | 100.000 Hz +/- 1 cents (set cutoff) |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.981 Hz (-0.032 cents) | 1000.000 Hz +/- 1 cents (set cutoff) |
| PASS | fs=48000 Cutoff=8000 Q=0.7071 | -3dB at 7999.803 Hz (-0.043 cents) | 8000.000 Hz +/- 1 cents (set cutoff) |

## slope#1 (filter_vst.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=200 Q=0.7071 | -12.227 dB/oct over 1600..3200 Hz | -12.227 +/- 0.1 (rbj_lp) |

## resonance#1 (filter_vst.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=2 | peak 6.301 dB @935.45 Hz Q=1.7341 (+0.000 dB, -0.01 cents, dQ 0.00%) | peak 6.301 dB @935.46 Hz Q=1.7341 (rbj_lp) |
| PASS | fs=48000 Cutoff=1000 Q=5 | peak 14.022 dB @989.79 Hz Q=4.9110 (+0.000 dB, -0.01 cents, dQ 0.00%) | peak 14.022 dB @989.79 Hz Q=4.9110 (rbj_lp) |
| PASS | fs=48000 Cutoff=1000 Q=10 | peak 20.011 dB @997.42 Hz Q=9.9776 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 20.011 dB @997.42 Hz Q=9.9776 (rbj_lp) |

## dc#1 (filter_vst.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -192.53 dBFS | <= -80 dBFS |

## stability#1 (filter_vst.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.030 | all finite, peak <= 16 |

## blocks#1 (filter_vst.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (filter_vst.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 0 (0 of peak) | <= 2^-23 of peak |

## channels#1 (filter_vst.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (filter_vst.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## glide#1 (filter_vst.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 4.187 ms | 4.156 ms +/- 8% |

## response#1 (filter_vst_broken.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=50 Q=0.7071 | worst 0.99263 dB @51 Hz, 3.3479 deg @26 Hz (nl -86 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=50 Q=2 | worst 0.99071 dB @51 Hz, 3.3776 deg @39 Hz (nl -86 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=50 Q=10 | worst 0.99081 dB @50 Hz, 3.4824 deg @53 Hz (nl -85 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.98438 dB @1000 Hz, 3.2450 deg @501 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=1000 Q=2 | worst 0.98438 dB @1000 Hz, 3.2454 deg @772 Hz (nl -114 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=1000 Q=10 | worst 0.98429 dB @1000 Hz, 3.2352 deg @944 Hz (nl -106 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=15000 Q=0.7071 | worst 0.98397 dB @14895 Hz, 3.2448 deg @9800 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=15000 Q=2 | worst 0.98124 dB @14895 Hz, 3.2449 deg @13080 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |
| FAIL | fs=48000 Cutoff=15000 Q=10 | worst 0.91192 dB @14895 Hz, 3.2252 deg @15331 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs rbj_lp |

![filter_vst_broken_flab_response_1](plots/filter_vst_broken_flab_response_1.svg)

data: `data/filter_vst_broken_flab_response_1.csv`

## resonance#1 (filter_vst_broken.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=1000 Q=2 | peak 5.391 dB @918.27 Hz Q=1.4785 (-0.910 dB, -32.11 cents, dQ 14.74%) | peak 6.301 dB @935.46 Hz Q=1.7341 (rbj_lp) |
| FAIL | fs=48000 Cutoff=1000 Q=5 | peak 13.050 dB @987.20 Hz Q=4.3620 (-0.973 dB, -4.53 cents, dQ 11.18%) | peak 14.022 dB @989.79 Hz Q=4.9110 (rbj_lp) |
| FAIL | fs=48000 Cutoff=1000 Q=10 | peak 19.030 dB @996.78 Hz Q=8.8977 (-0.982 dB, -1.11 cents, dQ 10.82%) | peak 20.011 dB @997.42 Hz Q=9.9776 (rbj_lp) |

## dc#1 (filter_vst_broken.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -183.35 dBFS | <= -80 dBFS |

## stability#1 (filter_vst_broken.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 1.989 | all finite, peak <= 16 |

## blocks#1 (filter_vst_broken.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (filter_vst_broken.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 0 (0 of peak) | <= 2^-23 of peak |

## channels#1 (filter_vst_broken.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (filter_vst_broken.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## response#1 (onepole_tpt.flab:7, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 | worst 0.00002 dB @16961 Hz, 0.0002 deg @19316 Hz (nl -137 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |
| PASS | fs=48000 Cutoff=1000 | worst 0.00000 dB @21371 Hz, 0.0000 deg @20172 Hz (nl -145 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |
| PASS | fs=48000 Cutoff=15000 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21064 Hz (nl -149 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |

![onepole_tpt_flab_response_1](plots/onepole_tpt_flab_response_1.svg)

data: `data/onepole_tpt_flab_response_1.csv`

## cutoff#1 (onepole_tpt.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 | -3dB at 99.998 Hz (-0.036 cents) | 100.000 Hz +/- 0.5 cents (set cutoff) |
| PASS | fs=48000 Cutoff=1000 | -3dB at 999.997 Hz (-0.006 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |
| PASS | fs=48000 Cutoff=8000 | -3dB at 7999.925 Hz (-0.016 cents) | 8000.000 Hz +/- 0.5 cents (set cutoff) |

## slope#1 (onepole_tpt.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 | -6.233 dB/oct over 1600..6400 Hz | -6.233 +/- 0.1 (onepole_lp) |

## slope#2 (onepole_tpt.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=100 | -6.233 dB/oct over 1600..6400 Hz | -12.481 +/- 0.1 (rbj_lp) |

## denormal#1 (onepole_tpt.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## dc#1 (onepole_tpt.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -208.49 dBFS | <= -100 dBFS |

## blocks#1 (onepole_tpt.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (onepole_tpt.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (onepole_tpt.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## thd#1 (shaper_cubic.flab:4, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=499.5 level=-20.0  | THD -61.56 dB; H2=-185.7 H3=-61.6 H4=-186.0 H5=-182.5 (H3 -61.562 dBc) | H3 -61.562 dBc, H1 -20.022 dBFS +/- 0.05 dB |
| PASS | fs=48000 f=499.5 level=-10.0  | THD -41.36 dB; H2=-183.6 H3=-41.4 H4=-179.6 H5=-181.0 (H3 -41.364 dBc) | H3 -41.364 dBc, H1 -10.220 dBFS +/- 0.05 dB |
| PASS | fs=48000 f=499.5 level=-4.0  | THD -28.67 dB; H2=-180.7 H3=-28.7 H4=-182.0 H5=-188.9 (H3 -28.673 dBc) | H3 -28.673 dBc, H1 -4.911 dBFS +/- 0.05 dB |
| PASS | fs=48000 f=1999.5 level=-20.0  | THD -61.56 dB; H2=-185.7 H3=-61.6 H4=-186.2 H5=-188.5 (H3 -61.562 dBc) | H3 -61.562 dBc, H1 -20.022 dBFS +/- 0.05 dB |
| PASS | fs=48000 f=1999.5 level=-10.0  | THD -41.36 dB; H2=-180.1 H3=-41.4 H4=-177.7 H5=-182.6 (H3 -41.364 dBc) | H3 -41.364 dBc, H1 -10.220 dBFS +/- 0.05 dB |
| PASS | fs=48000 f=1999.5 level=-4.0  | THD -28.67 dB; H2=-179.7 H3=-28.7 H4=-182.2 H5=-186.6 (H3 -28.673 dBc) | H3 -28.673 dBc, H1 -4.911 dBFS +/- 0.05 dB |

## thd#2 (shaper_cubic.flab:7, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 f=499.5 level=-10.0  | THD -41.36 dB; H2=-183.6 H3=-41.4 H4=-179.6 H5=-181.0 (H3 -41.364 dBc) | H3 -39.018 dBc, H1 -10.287 dBFS +/- 0.05 dB |

## thd#3 (shaper_cubic.flab:10, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 f=499.5 level=-4.0  | THD -28.67 dB; H2=-180.7 H3=-28.7 H4=-182.0 H5=-188.9 | THD in [-1e+09, -30] dB |

## blocks#1 (shaper_cubic.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (shaper_cubic.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 2.98e-08 (4.47e-08 of peak) | <= 2^-23 of peak |

## dc#1 (dc_offset.flab:5, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | zero input -60.00 dBFS, multisine -60.00 dBFS | <= -80 dBFS |

## blocks#1 (dc_offset.flab:6, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (dc_offset.flab:7, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## response#1 (delay8.flab:6, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | worst 0.00000 dB @88 Hz, 0.0000 deg @20172 Hz (nl -152 dB) | <= 0.0005 dB, 0.005 deg vs delay:8 |

![delay8_flab_response_1](plots/delay8_flab_response_1.svg)

data: `data/delay8_flab_response_1.csv`

## latency#1 (delay8.flab:7, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | impulse delay 8 samples, get_latency 8 | agree within 1 sample |

## blocks#1 (delay8.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## reload#1 (delay8.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## response#1 (m_nosmooth.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_nosmooth_flab_response_1](plots/m_nosmooth_flab_response_1.svg)

data: `data/m_nosmooth_flab_response_1.csv`

## dc#1 (m_nosmooth.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |

## stability#1 (m_nosmooth.flab:14, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | 0 non-finite, peak 47900.195 | all finite, peak <= 16 |

## blocks#1 (m_nosmooth.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (m_nosmooth.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_nosmooth.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## zipper#1 (m_nosmooth.flab:18, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | sidebands at carrier +/- m*fs/512: -40.6 dB | <= -46 dB |

## glide#1 (m_nosmooth.flab:19, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | 63% rise 0.146 ms | 4.000 ms +/- 8% |

## response#1 (m_fixedsmooth.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=96000 Cutoff=50 Q=0.7071 | worst 0.00002 dB @1544 Hz, 0.0001 deg @1566 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=96000 Cutoff=50 Q=2 | worst 0.00002 dB @1500 Hz, 0.0002 deg @1566 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=96000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @23988 Hz, 0.0002 deg @21066 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=96000 Cutoff=1000 Q=2 | worst 0.00003 dB @22317 Hz, 0.0002 deg @22972 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_fixedsmooth_flab_response_1](plots/m_fixedsmooth_flab_response_1.svg)

data: `data/m_fixedsmooth_flab_response_1.csv`

## dc#1 (m_fixedsmooth.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |
| PASS | fs=96000  | zero input -6000.00 dBFS, multisine -226.94 dBFS | <= -100 dBFS |

## stability#1 (m_fixedsmooth.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.030 | all finite, peak <= 16 |
| PASS | fs=96000  | 0 non-finite, peak 1.816 | all finite, peak <= 16 |

## blocks#1 (m_fixedsmooth.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (m_fixedsmooth.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |
| PASS | fs=96000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_fixedsmooth.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |
| PASS | fs=96000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=96000  [bad blob] | no trap, finite output | no trap, finite output |

## glide#1 (m_fixedsmooth.flab:15, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 4.187 ms | 4.156 ms +/- 8% |
| FAIL | fs=96000  | 63% rise 2.093 ms | 4.156 ms +/- 8% |

## response#1 (m_blocksmooth.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_blocksmooth_flab_response_1](plots/m_blocksmooth_flab_response_1.svg)

data: `data/m_blocksmooth_flab_response_1.csv`

## dc#1 (m_blocksmooth.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |

## stability#1 (m_blocksmooth.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 1.903 | all finite, peak <= 16 |

## channels#1 (m_blocksmooth.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_blocksmooth.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## blocks#1 (m_blocksmooth.flab:14, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 f32  |  block 3 differs (max 0.00149); block 64 differs (max 0.0451); block 128 differs (max 0.0676); block 333 differs (max 0.116); block 512 differs (max 0.103); block 4096 differs (max 0.227); | bit-identical |
| FAIL | fs=48000 f64  |  block 3 differs (max 0.00149); block 64 differs (max 0.0451); block 128 differs (max 0.0676); block 333 differs (max 0.116); block 512 differs (max 0.103); block 4096 differs (max 0.227); | bit-identical |

## zipper#1 (m_blocksmooth.flab:15, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | sidebands at carrier +/- m*fs/512: -40.6 dB | <= -46 dB |

## response#1 (m_ratecache.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_ratecache_flab_response_1](plots/m_ratecache_flab_response_1.svg)

data: `data/m_ratecache_flab_response_1.csv`

## cutoff#1 (m_ratecache.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.983 Hz (-0.029 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |

## blocks#1 (m_ratecache.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## reload#1 (m_ratecache.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (m_ratecache.flab:13, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+2.748dB | within 0.1 dB |

## response#1 (m_savepartial.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_savepartial_flab_response_1](plots/m_savepartial_flab_response_1.svg)

data: `data/m_savepartial_flab_response_1.csv`

## cutoff#1 (m_savepartial.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.983 Hz (-0.029 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |

## dc#1 (m_savepartial.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |

## stability#1 (m_savepartial.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.031 | all finite, peak <= 16 |

## blocks#1 (m_savepartial.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (m_savepartial.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_savepartial.flab:14, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  [migrate] | differs, max 0.0817 | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## response#1 (m_sharedstate.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_sharedstate_flab_response_1](plots/m_sharedstate_flab_response_1.svg)

data: `data/m_sharedstate_flab_response_1.csv`

## cutoff#1 (m_sharedstate.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.983 Hz (-0.029 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |

## dc#1 (m_sharedstate.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -234.83 dBFS | <= -100 dBFS |

## reload#1 (m_sharedstate.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## channels#1 (m_sharedstate.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | differs (L 0.186, R 0.19) | bit-identical |

## response#1 (m_pathsplit.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00003 dB @1457 Hz, 0.0001 deg @1499 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00002 dB @1436 Hz, 0.0001 deg @1543 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00002 dB @15331 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @14895 Hz, 0.0002 deg @16718 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_pathsplit_flab_response_1](plots/m_pathsplit_flab_response_1.svg)

data: `data/m_pathsplit_flab_response_1.csv`

## cutoff#1 (m_pathsplit.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | -3dB at 999.983 Hz (-0.029 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |

## blocks#1 (m_pathsplit.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (m_pathsplit.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_pathsplit.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## precision#1 (m_pathsplit.flab:14, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | max diff 0.00789 (0.0425 of peak) | <= 2^-23 of peak |

## response#1 (m_dc.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Q=0.7071 | worst 0.00002 dB @1335 Hz, 0.0001 deg @1566 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=50 Q=2 | worst 0.00004 dB @1499 Hz, 0.0002 deg @1436 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=0.7071 | worst 0.00003 dB @16718 Hz, 0.0002 deg @16479 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |
| PASS | fs=48000 Cutoff=1000 Q=2 | worst 0.00002 dB @16242 Hz, 0.0002 deg @16961 Hz (nl -152 dB) | <= 0.001 dB, 0.01 deg vs rbj_lp |

![m_dc_flab_response_1](plots/m_dc_flab_response_1.svg)

data: `data/m_dc_flab_response_1.csv`

## stability#1 (m_dc.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.030 | all finite, peak <= 16 |

## blocks#1 (m_dc.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## reload#1 (m_dc.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## dc#1 (m_dc.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | zero input -60.00 dBFS, multisine -60.00 dBFS | <= -80 dBFS |

## response#1 (m_noprewarp.flab:10, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=1000 | worst 0.01241 dB @21371 Hz, 0.0409 deg @1000 Hz (nl -146 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |
| FAIL | fs=48000 Cutoff=8000 | worst 0.84112 dB @21371 Hz, 2.7985 deg @7668 Hz (nl -149 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |
| FAIL | fs=48000 Cutoff=15000 | worst 3.50244 dB @21371 Hz, 11.9901 deg @13463 Hz (nl -149 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |

![m_noprewarp_flab_response_1](plots/m_noprewarp_flab_response_1.svg)

data: `data/m_noprewarp_flab_response_1.csv`

## cutoff#1 (m_noprewarp.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=1000 | -3dB at 998.563 Hz (-2.489 cents) | 1000.000 Hz +/- 0.5 cents (set cutoff) |
| FAIL | fs=48000 Cutoff=8000 | -3dB at 7369.513 Hz (-142.117 cents) | 8000.000 Hz +/- 0.5 cents (set cutoff) |

## denormal#1 (m_noprewarp.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## dc#1 (m_noprewarp.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -221.57 dBFS | <= -100 dBFS |

## blocks#1 (m_noprewarp.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## reload#1 (m_noprewarp.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## response#1 (m_noflush.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 | worst 0.00002 dB @16961 Hz, 0.0002 deg @19316 Hz (nl -137 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |
| PASS | fs=48000 Cutoff=1000 | worst 0.00000 dB @21371 Hz, 0.0000 deg @20172 Hz (nl -145 dB) | <= 0.0005 dB, 0.005 deg vs onepole_lp |

![m_noflush_flab_response_1](plots/m_noflush_flab_response_1.svg)

data: `data/m_noflush_flab_response_1.csv`

## slope#1 (m_noflush.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 | -6.233 dB/oct over 1600..6400 Hz | -6.233 +/- 0.1 (onepole_lp) |

## dc#1 (m_noflush.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -208.49 dBFS | <= -100 dBFS |

## blocks#1 (m_noflush.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## channels#1 (m_noflush.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (m_noflush.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## denormal#1 (m_noflush.flab:15, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=20 | 144000 subnormal output samples in the last 3.0 s (first at 2.00 s) | 0 (FTZ off) |

## response#1 (m_latency0.flab:7, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | worst 0.00000 dB @88 Hz, 0.0000 deg @20172 Hz (nl -152 dB) | <= 0.0005 dB, 0.005 deg vs delay:8 |

![m_latency0_flab_response_1](plots/m_latency0_flab_response_1.svg)

data: `data/m_latency0_flab_response_1.csv`

## blocks#1 (m_latency0.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## reload#1 (m_latency0.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |

## latency#1 (m_latency0.flab:10, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000  | impulse delay 8 samples, get_latency 0 | agree within 1 sample |

## selfosc#1 (m_nosat_cascade.flab:10, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=500 | pitch 1.465 Hz (-10098.04 cents), level -3000.00 dBFS, steady within 0.000 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |

## compress#1 (m_nosat_cascade.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Cutoff=1000 Resonance=0.9 | peak gain 11.14 dB at -40 dBFS, 11.14 dB at -6 dBFS: falls 0.00 dB | falls at least 3 dB |

## response#1 (m_nosat_cascade.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.00007 dB @3724 Hz, 0.0001 deg @5266 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.00007 dB @3670 Hz, 0.0001 deg @4970 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |

![m_nosat_cascade_flab_response_1](plots/m_nosat_cascade_flab_response_1.svg)

data: `data/m_nosat_cascade_flab_response_1.csv`

## blocks#1 (m_nosat_cascade.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## contrast#1 (m_lateclip_howl.flab:9, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Mode=0 Cutoff=4000 Resonance=0.5 Drive=0.5 | a THD (dB) at levels -24..-6: -42.3 -30.8 -20.6 -12.9; b: -47.7 -52.2 -57.8 -63.7 | a rises >= 20 dB and reaches >= -30 dB; b <= -60 dB |

## response#1 (m_lateclip_howl.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Character=1 Cutoff=1000 Resonance=0 | worst 0.00002 dB @16479 Hz, 0.0001 deg @16479 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00082 dB @1015 Hz, 0.0030 deg @1888 Hz (nl -95 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![m_lateclip_howl_flab_response_1](plots/m_lateclip_howl_flab_response_1.svg)

data: `data/m_lateclip_howl_flab_response_1.csv`

## blocks#1 (m_lateclip_howl.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## response#1 (m_noos_howl.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Character=1 Cutoff=2000 Resonance=0.5 | worst 24.69193 dB @19039 Hz, 179.4369 deg @3514 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![m_noos_howl_flab_response_1](plots/m_noos_howl_flab_response_1.svg)

data: `data/m_noos_howl_flab_response_1.csv`

## alias#1 (m_noos_howl.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -20.1 dB below the total | <= -24 dB |

## latency#1 (m_noos_howl.flab:13, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Bypass=1 | impulse delay 0 samples, get_latency 35 | agree within 1 sample |

## blocks#1 (m_noos_howl.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## nonosc#1 (m_norfloor_prism.flab:9, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Resonance=1 Cutoff=500 | -60 dB after -1.0000 s (model T60 0.1100 s) | <= 2 x T60 = 0.2200 s, no growth |

## response#1 (m_norfloor_prism.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.00000 dB @8241 Hz, 0.0000 deg @7779 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @8858 Hz, 0.0000 deg @8858 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.8 | worst 0.00000 dB @8606 Hz, 0.0000 deg @8606 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![m_norfloor_prism_flab_response_1](plots/m_norfloor_prism_flab_response_1.svg)

data: `data/m_norfloor_prism_flab_response_1.csv`

## blocks#1 (m_norfloor_prism.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## response#1 (m_noprewarp_howl.flab:10, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.02481 dB @16479 Hz, 0.0819 deg @1000 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.02675 dB @1915 Hz, 0.1638 deg @1000 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| FAIL | fs=48000 Cutoff=8000 Resonance=0 | worst 1.68224 dB @21371 Hz, 5.5969 deg @7668 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| FAIL | fs=48000 Cutoff=8000 Resonance=0.5 | worst 1.82840 dB @12525 Hz, 11.1671 deg @7668 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![m_noprewarp_howl_flab_response_1](plots/m_noprewarp_howl_flab_response_1.svg)

data: `data/m_noprewarp_howl_flab_response_1.csv`

## cutoff#1 (m_noprewarp_howl.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Resonance=0 Cutoff=8000 | -3dB at 4966.102 Hz (-156.387 cents) | 5435.590 Hz +/- 5 cents (howl:tpt) |

## selfosc#1 (m_noprewarp_howl.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=0 Cutoff=5000 | pitch 4827.626 Hz (-60.74 cents), level -7.60 dBFS, steady within 0.001 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |

## blocks#1 (m_noprewarp_howl.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## nlref#1 (m_hotdrive_prism.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -71.5 dB (reference -151.3); peak 0.795 (reference 2.476, -67.9%); fundamental -2.68 dB (reference 7.19) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## alias#1 (m_hotdrive_prism.flab:13, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -36.3 dB below the total | <= -60 dB |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -71.5 dB below the total | <= -60 dB |

## response#1 (m_hotdrive_prism.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.00002 dB @15780 Hz, 0.0001 deg @15780 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @16479 Hz, 0.0001 deg @14681 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0 | worst 0.00001 dB @21064 Hz, 0.0001 deg @21371 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @21371 Hz, 0.0001 deg @20763 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![m_hotdrive_prism_flab_response_1](plots/m_hotdrive_prism_flab_response_1.svg)

data: `data/m_hotdrive_prism_flab_response_1.csv`

## blocks#1 (m_hotdrive_prism.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## nonosc#1 (m_longring_prism.flab:8, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Mode=0 Morph=0 Resonance=1 Cutoff=500 | -60 dB after -1.0000 s (model T60 0.1100 s) | <= 2 x T60 = 0.2200 s, no growth |
| FAIL | fs=48000 Mode=0 Morph=0 Resonance=1 Cutoff=3000 | -60 dB after 0.0958 s (model T60 0.0183 s) | <= 2 x T60 = 0.0367 s, no growth |

## blocks#1 (m_longring_prism.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## decay#1 (m_trapezoid_prism.flab:12, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.129) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 5.013) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 0.806) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak 22.7 dBFS (run peak 13.756) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 0.907) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak 29.7 dBFS (run peak 35.309) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 0.969) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak 43.1 dBFS (run peak 173.664) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.494) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 4.328) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak 17.5 dBFS (run peak 7.677) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak 20.7 dBFS (run peak 15.501) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 1.138) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak 27.7 dBFS (run peak 24.866) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 1.220) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=44100 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak 38.8 dBFS (run peak 152.775) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.334) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 3.370) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 1.584) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 5.308) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 1.540) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 6.185) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 1.883) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 6.674) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.486) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 2.532) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 2.021) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 4.134) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 2.258) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 5.122) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 2.514) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=44100 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 6.342) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.058) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 3.883) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 0.937) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak 16.9 dBFS (run peak 8.696) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 0.836) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak 21.3 dBFS (run peak 11.697) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 0.922) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak 31.9 dBFS (run peak 40.113) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.396) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 3.085) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 1.603) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak 14.9 dBFS (run peak 9.565) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak 19.3 dBFS (run peak 13.025) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak 19.3 dBFS (run peak 13.576) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 1.159) | <= -100 dBFS after 1.5 s of silence |
| FAIL | fs=48000 kick=4 Quality=0 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak 29.6 dBFS (run peak 31.709) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.222) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 2.937) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 1.544) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 4.668) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 1.586) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 5.563) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 1.642) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=0 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 6.313) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 1.330) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=12000 | last 0.25 s peak -6000.0 dBFS (run peak 2.202) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 1.861) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=16000 | last 0.25 s peak -6000.0 dBFS (run peak 3.568) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 2.086) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=18000 | last 0.25 s peak -6000.0 dBFS (run peak 4.384) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=1 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 2.303) | <= -100 dBFS after 1.5 s of silence |
| PASS | fs=48000 kick=4 Quality=1 Mode=0 Resonance=1 Drive=1 Cutoff=20000 | last 0.25 s peak -6000.0 dBFS (run peak 5.330) | <= -100 dBFS after 1.5 s of silence |

## nlref#1 (m_trapezoid_prism.flab:13, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=0 Mode=0 Cutoff=12000 Resonance=0.7 Drive=1 | non-harmonic -0.0 dB (reference -39.7); peak 16.157 (reference 2.477, +552.2%); fundamental -3.34 dB (reference 7.20) | non-harmonic <= -27.7 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#2 (m_trapezoid_prism.flab:14, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=1 Mode=0 Cutoff=13500 Resonance=0.6 Drive=1 | non-harmonic -5.8 dB (reference -234.4); peak 3.759 (reference 2.128, +76.7%); fundamental 7.77 dB (reference 6.56) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#3 (m_trapezoid_prism.flab:15, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=1 Mode=0 Cutoff=15000 Resonance=0.5 Drive=1 | non-harmonic -32.7 dB (reference -92.3); peak 2.525 (reference 2.138, +18.1%); fundamental 7.40 dB (reference 6.08) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## response#1 (m_trapezoid_prism.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.00002 dB @16479 Hz, 0.0001 deg @16479 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @16718 Hz, 0.0003 deg @16961 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0 | worst 0.00000 dB @20172 Hz, 0.0000 deg @21371 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @20763 Hz, 0.0001 deg @21371 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![m_trapezoid_prism_flab_response_1](plots/m_trapezoid_prism_flab_response_1.svg)

data: `data/m_trapezoid_prism_flab_response_1.csv`

## blocks#1 (m_trapezoid_prism.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## silence#1 (m_bracketfirst_prism.flab:11, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=0 Mode=0 Resonance=0.2 Cutoff=1000 Drive=1 | 96000 nonzero output samples after 2.0 s of silence (first at 2.00 s, largest 4.54e-13) | 0 (exact silence) |
| FAIL | fs=48000 Quality=1 Mode=0 Resonance=0.2 Cutoff=1000 Drive=1 | 96000 nonzero output samples after 2.0 s of silence (first at 2.00 s, largest 2.51e-14) | 0 (exact silence) |

## response#1 (m_bracketfirst_prism.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.00002 dB @15780 Hz, 0.0001 deg @15780 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @16479 Hz, 0.0001 deg @14681 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0 | worst 0.00001 dB @21064 Hz, 0.0001 deg @21371 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @21371 Hz, 0.0001 deg @20763 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![m_bracketfirst_prism_flab_response_1](plots/m_bracketfirst_prism_flab_response_1.svg)

data: `data/m_bracketfirst_prism_flab_response_1.csv`

## blocks#1 (m_bracketfirst_prism.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

## nonfinite#1 (m_noguard_cascade.flab:9, expected FAIL)

| | point | measured | target |
|---|---|---|---|
| FAIL | fs=48000 Quality=0 +inf f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=0 nan f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=0 1e39 f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=0 +inf f64 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=0 nan f64 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=1 +inf f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=1 nan f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=1 1e39 f32 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=1 +inf f64 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| FAIL | fs=48000 Quality=1 nan f64 | 33600 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state NOT finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |

## response#1 (m_noguard_cascade.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.00002 dB @5266 Hz, 0.0001 deg @5043 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @5266 Hz, 0.0000 deg @4557 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |

![m_noguard_cascade_flab_response_1](plots/m_noguard_cascade_flab_response_1.svg)

data: `data/m_noguard_cascade_flab_response_1.csv`

## blocks#1 (m_noguard_cascade.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |

