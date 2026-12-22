# filter_lab report: /home/connor/ember-lang-plugin/examples/filters/squelch.flab

- script: `/home/connor/ember-lang-plugin/examples/filters/squelch.flab` ()
- tier: quick, FTZ: on (as the VST wrapper), seed 1

| check | file:line | expected | outcome | verdict |
|---|---|---|---|---|
| response#1 | squelch.flab:8 | PASS | PASS | ok |
| response#2 | squelch.flab:11 | PASS | PASS | ok |
| response#3 | squelch.flab:12 | PASS | PASS | ok |
| response#4 | squelch.flab:13 | PASS | PASS | ok |
| response#5 | squelch.flab:14 | PASS | PASS | ok |
| cutoff#1 | squelch.flab:15 | PASS | PASS | ok |
| slope#1 | squelch.flab:16 | PASS | PASS | ok |
| slope#2 | squelch.flab:17 | PASS | PASS | ok |
| resonance#1 | squelch.flab:18 | PASS | PASS | ok |
| selfosc#1 | squelch.flab:19 | PASS | PASS | ok |
| selfosc#2 | squelch.flab:20 | PASS | PASS | ok |
| compress#1 | squelch.flab:21 | PASS | PASS | ok |
| thd#1 | squelch.flab:22 | PASS | PASS | ok |
| thd#2 | squelch.flab:23 | PASS | PASS | ok |
| thd#3 | squelch.flab:24 | PASS | PASS | ok |
| alias#1 | squelch.flab:25 | PASS | PASS | ok |
| nlref#1 | squelch.flab:27 | PASS | PASS | ok |
| nlref#2 | squelch.flab:28 | PASS | PASS | ok |
| nlref#3 | squelch.flab:29 | PASS | PASS | ok |
| nonfinite#1 | squelch.flab:30 | PASS | PASS | ok |
| dc#1 | squelch.flab:31 | PASS | PASS | ok |
| stability#1 | squelch.flab:32 | PASS | PASS | ok |
| denormal#1 | squelch.flab:33 | PASS | PASS | ok |
| zipper#1 | squelch.flab:34 | PASS | PASS | ok |
| blocks#1 | squelch.flab:35 | PASS | PASS | ok |
| precision#1 | squelch.flab:36 | PASS | PASS | ok |
| channels#1 | squelch.flab:37 | PASS | PASS | ok |
| reload#1 | squelch.flab:38 | PASS | PASS | ok |
| rate_change#1 | squelch.flab:39 | PASS | PASS | ok |
| glide#1 | squelch.flab:40 | PASS | PASS | ok |
| latency#1 | squelch.flab:41 | PASS | PASS | ok |
| dc#2 | squelch.flab:44 | PASS | PASS | ok |
| denormal#2 | squelch.flab:45 | PASS | PASS | ok |
| blocks#2 | squelch.flab:46 | PASS | PASS | ok |
| precision#2 | squelch.flab:47 | PASS | PASS | ok |
| channels#2 | squelch.flab:48 | PASS | PASS | ok |
| reload#2 | squelch.flab:49 | PASS | PASS | ok |
| stability#2 | squelch.flab:51 | PASS | PASS | ok |

RESULT: OK (38 checks, 0 unexpected)

## response#1 (squelch.flab:8, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Resonance=0 | worst 0.00000 dB @203 Hz, 0.0000 deg @200 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @209 Hz, 0.0000 deg @212 Hz (nl -153 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=50 Resonance=0.9 | worst 0.00000 dB @49 Hz, 0.0000 deg @48 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.00002 dB @3724 Hz, 0.0001 deg @4119 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @4179 Hz, 0.0000 deg @4240 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.9 | worst 0.00000 dB @4060 Hz, 0.0000 deg @958 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0 | worst 0.00002 dB @14895 Hz, 0.0001 deg @14681 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @14263 Hz, 0.0000 deg @12708 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0.9 | worst 0.00000 dB @14263 Hz, 0.0000 deg @13659 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=15000 Resonance=0 | worst 0.00002 dB @21371 Hz, 0.0001 deg @21371 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21371 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=15000 Resonance=0.9 | worst 0.00000 dB @14895 Hz, 0.0000 deg @14681 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0 | worst 0.00000 dB @196 Hz, 0.0000 deg @211 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @205 Hz, 0.0000 deg @211 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0.9 | worst 0.00018 dB @220 Hz, 0.0011 deg @217 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0 | worst 0.00002 dB @4178 Hz, 0.0001 deg @4059 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @4059 Hz, 0.0000 deg @4362 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0.9 | worst 0.00000 dB @3565 Hz, 0.0000 deg @958 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0 | worst 0.00002 dB @18500 Hz, 0.0001 deg @19042 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @15558 Hz, 0.0000 deg @18500 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0.9 | worst 0.00000 dB @18500 Hz, 0.0000 deg @17974 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=15000 Resonance=0 | worst 0.00004 dB @35426 Hz, 0.0001 deg @34417 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @33437 Hz, 0.0000 deg @35426 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=15000 Resonance=0.9 | worst 0.00000 dB @14685 Hz, 0.0000 deg @14474 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |

![squelch_flab_response_1](plots/squelch_flab_response_1.svg)

data: `data/squelch_flab_response_1.csv`

## response#2 (squelch.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=50 Resonance=0 Thin=0.5 | worst 0.00000 dB @203 Hz, 0.0000 deg @200 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=50 Resonance=0.5 Thin=0.5 | worst 0.00000 dB @182 Hz, 0.0000 deg @218 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=50 Resonance=0.9 Thin=0.5 | worst 0.00000 dB @188 Hz, 0.0000 deg @200 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0 Thin=0.5 | worst 0.00002 dB @3724 Hz, 0.0001 deg @4119 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 Thin=0.5 | worst 0.00001 dB @4302 Hz, 0.0000 deg @4240 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=1000 Resonance=0.9 Thin=0.5 | worst 0.00000 dB @4302 Hz, 0.0000 deg @4302 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0 Thin=0.5 | worst 0.00002 dB @14895 Hz, 0.0001 deg @14681 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0.5 Thin=0.5 | worst 0.00002 dB @14470 Hz, 0.0001 deg @14470 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=5000 Resonance=0.9 Thin=0.5 | worst 0.00002 dB @14895 Hz, 0.0001 deg @14681 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0 Thin=0.5 | worst 0.00000 dB @196 Hz, 0.0000 deg @211 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0.5 Thin=0.5 | worst 0.00000 dB @217 Hz, 0.0000 deg @220 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=50 Resonance=0.9 Thin=0.5 | worst 0.00003 dB @220 Hz, 0.0002 deg @217 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0 Thin=0.5 | worst 0.00002 dB @4178 Hz, 0.0001 deg @4059 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0.5 Thin=0.5 | worst 0.00001 dB @4118 Hz, 0.0000 deg @4238 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=1000 Resonance=0.9 Thin=0.5 | worst 0.00001 dB @4299 Hz, 0.0000 deg @4238 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0 Thin=0.5 | worst 0.00002 dB @18500 Hz, 0.0001 deg @19042 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0.5 Thin=0.5 | worst 0.00001 dB @18769 Hz, 0.0001 deg @17212 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=5000 Resonance=0.9 Thin=0.5 | worst 0.00001 dB @17716 Hz, 0.0001 deg @16966 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |

![squelch_flab_response_2](plots/squelch_flab_response_2.svg)

data: `data/squelch_flab_response_2.csv`

## response#3 (squelch.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=500 Resonance=0.7 Comp=0.5 | worst 0.00002 dB @3617 Hz, 0.0001 deg @3365 Hz (nl -141 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Cutoff=500 Resonance=0.7 Comp=1 | worst 0.00003 dB @4240 Hz, 0.0002 deg @4119 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=500 Resonance=0.7 Comp=0.5 | worst 0.00002 dB @3669 Hz, 0.0001 deg @3271 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Cutoff=500 Resonance=0.7 Comp=1 | worst 0.00002 dB @4178 Hz, 0.0005 deg @4362 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |

![squelch_flab_response_3](plots/squelch_flab_response_3.svg)

data: `data/squelch_flab_response_3.csv`

## response#4 (squelch.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=200 Resonance=0 | worst 0.00005 dB @806 Hz, 0.0001 deg @879 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Quality=1 Cutoff=200 Resonance=0.8 | worst 0.00004 dB @866 Hz, 0.0000 deg @879 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Quality=1 Cutoff=2000 Resonance=0 | worst 0.00013 dB @8606 Hz, 0.0001 deg @7449 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Quality=1 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @8606 Hz, 0.0000 deg @8606 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Quality=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @16242 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=48000 Quality=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8241 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=200 Resonance=0 | worst 0.00002 dB @21 Hz, 0.0001 deg @831 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=200 Resonance=0.8 | worst 0.00002 dB @23 Hz, 0.0000 deg @879 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=2000 Resonance=0 | worst 0.00008 dB @7556 Hz, 0.0001 deg @8238 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=2000 Resonance=0.8 | worst 0.00007 dB @7447 Hz, 0.0000 deg @7890 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=9000 Resonance=0 | worst 0.00071 dB @34917 Hz, 0.0001 deg @35426 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |
| PASS | fs=96000 Quality=1 Cutoff=9000 Resonance=0.8 | worst 0.00071 dB @34917 Hz, 0.0000 deg @33923 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs squelch:tpt |

![squelch_flab_response_4](plots/squelch_flab_response_4.svg)

data: `data/squelch_flab_response_4.csv`

## response#5 (squelch.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=100 Resonance=0 | worst 0.00632 dB @398 Hz, 0.0134 deg @398 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=48000 Cutoff=100 Resonance=0.5 | worst 0.00633 dB @398 Hz, 0.0128 deg @398 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=48000 Cutoff=1000 Resonance=0 | worst 0.63208 dB @3945 Hz, 1.3288 deg @3945 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=48000 Cutoff=1000 Resonance=0.5 | worst 0.63227 dB @3945 Hz, 1.2757 deg @3945 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=96000 Cutoff=100 Resonance=0 | worst 0.00160 dB @400 Hz, 0.0034 deg @400 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=96000 Cutoff=100 Resonance=0.5 | worst 0.00160 dB @400 Hz, 0.0032 deg @400 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=96000 Cutoff=1000 Resonance=0 | worst 0.15561 dB @3943 Hz, 0.3294 deg @3943 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |
| PASS | fs=96000 Cutoff=1000 Resonance=0.5 | worst 0.15568 dB @3943 Hz, 0.3159 deg @3943 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs squelch:analog |

![squelch_flab_response_5](plots/squelch_flab_response_5.svg)

data: `data/squelch_flab_response_5.csv`

## cutoff#1 (squelch.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=0 Cutoff=50 | -3dB at 6.684 Hz (+0.000 cents) | 6.684 Hz +/- 5 cents (squelch:tpt) |
| PASS | fs=48000 Resonance=0 Cutoff=1000 | -3dB at 105.840 Hz (-0.000 cents) | 105.840 Hz +/- 5 cents (squelch:tpt) |
| PASS | fs=48000 Resonance=0 Cutoff=8000 | -3dB at 930.475 Hz (+0.000 cents) | 930.475 Hz +/- 5 cents (squelch:tpt) |
| PASS | fs=96000 Resonance=0 Cutoff=50 | -3dB at 8.061 Hz (-0.000 cents) | 8.061 Hz +/- 5 cents (squelch:tpt) |
| PASS | fs=96000 Resonance=0 Cutoff=1000 | -3dB at 105.835 Hz (-0.000 cents) | 105.835 Hz +/- 5 cents (squelch:tpt) |
| PASS | fs=96000 Resonance=0 Cutoff=8000 | -3dB at 864.518 Hz (-0.000 cents) | 864.518 Hz +/- 5 cents (squelch:tpt) |

## slope#1 (squelch.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=0 Cutoff=100 | -16.202 dB/oct over 100..400 Hz | -16.202 +/- 0.5 (squelch:tpt) |
| PASS | fs=96000 Resonance=0 Cutoff=100 | -16.206 dB/oct over 100..400 Hz | -16.206 +/- 0.5 (squelch:tpt) |

## slope#2 (squelch.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=0 Cutoff=50 | -23.808 dB/oct over 400..1600 Hz | -23.808 +/- 0.3 (squelch:tpt) |
| PASS | fs=96000 Resonance=0 Cutoff=50 | -23.769 dB/oct over 400..1600 Hz | -23.770 +/- 0.3 (squelch:tpt) |

## resonance#1 (squelch.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0.7 | peak -8.399 dB @872.45 Hz Q=5.1449 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak -8.399 dB @872.45 Hz Q=5.1449 (squelch:tpt) |
| PASS | fs=48000 Cutoff=1000 Resonance=0.9 | peak 0.391 dB @962.19 Hz Q=18.3883 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 0.391 dB @962.19 Hz Q=18.3883 (squelch:tpt) |
| PASS | fs=48000 Cutoff=1000 Resonance=0.97 | peak 10.016 dB @987.82 Hz Q=63.5628 (+0.000 dB, +0.00 cents, dQ 0.00%) | peak 10.016 dB @987.82 Hz Q=63.5629 (squelch:tpt) |
| PASS | fs=96000 Cutoff=1000 Resonance=0.7 | peak -8.399 dB @872.23 Hz Q=5.1357 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak -8.399 dB @872.23 Hz Q=5.1357 (squelch:tpt) |
| PASS | fs=96000 Cutoff=1000 Resonance=0.9 | peak 0.394 dB @962.12 Hz Q=18.3746 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 0.394 dB @962.12 Hz Q=18.3746 (squelch:tpt) |
| PASS | fs=96000 Cutoff=1000 Resonance=0.97 | peak 10.454 dB @988.13 Hz Q=71.4630 (+0.000 dB, +0.00 cents, dQ 0.00%) | peak 10.454 dB @988.13 Hz Q=71.4629 (squelch:tpt) |

## selfosc#1 (squelch.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=50 | pitch 49.656 Hz (-11.96 cents), level -12.35 dBFS, steady within 0.019 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Cutoff=50 onset | Resonance 0.970: -284.0 dBFS after 4 s; Resonance 1.030: -14.4 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=48000 Quality=1 Cutoff=500 | pitch 496.578 Hz (-11.89 cents), level -12.34 dBFS, steady within 0.000 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Cutoff=5000 | pitch 4966.569 Hz (-11.61 cents), level -12.35 dBFS, steady within 0.000 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=50 | pitch 49.655 Hz (-11.97 cents), level -12.35 dBFS, steady within 0.006 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=50 onset | Resonance 0.970: -290.1 dBFS after 4 s; Resonance 1.030: -14.4 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=96000 Quality=1 Cutoff=500 | pitch 496.577 Hz (-11.89 cents), level -12.34 dBFS, steady within 0.015 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=5000 | pitch 4965.990 Hz (-11.82 cents), level -12.34 dBFS, steady within 0.000 dB | +/- 25 cents, level -15..-3 dBFS, steady <= 0.5 dB |

## selfosc#2 (squelch.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=10000 | pitch 9937.060 Hz (-10.93 cents), level -12.34 dBFS, steady within 0.000 dB | +/- 50 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=10000 | pitch 9933.139 Hz (-11.61 cents), level -12.35 dBFS, steady within 0.001 dB | +/- 50 cents, level -15..-3 dBFS, steady <= 0.5 dB |

## compress#1 (squelch.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=1000 Resonance=0.9 Comp=0.5 | peak gain 19.12 dB at -40 dBFS, 11.06 dB at -6 dBFS: falls 8.06 dB | falls at least 3 dB |
| PASS | fs=96000 Cutoff=1000 Resonance=0.9 Comp=0.5 | peak gain 19.12 dB at -40 dBFS, 9.84 dB at -6 dBFS: falls 9.28 dB | falls at least 3 dB |

## thd#1 (squelch.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Resonance=0 Cutoff=1000 | THD -116.48 dB; H2=-182.3 H3=-116.5 H4=-186.8 H5=-188.9 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Resonance=0 Cutoff=1000 | THD -116.54 dB; H2=-187.7 H3=-116.5 H4=-186.2 H5=-192.9 | THD in [-1e+09, -60] dB |

## thd#2 (squelch.flab:23, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -68.50 dB; H2=-179.8 H3=-68.5 H4=-181.0 H5=-132.1 odd/even 107.6 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=-12.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -44.75 dB; H2=-182.3 H3=-44.8 H4=-182.3 H5=-84.6 odd/even 132.8 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -24.13 dB; H2=-184.8 H3=-24.2 H4=-188.8 H5=-43.3 odd/even 156.8 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -68.56 dB; H2=-186.2 H3=-68.6 H4=-187.1 H5=-132.2 odd/even 109.1 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-12.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -44.81 dB; H2=-186.9 H3=-44.8 H4=-183.9 H5=-84.7 odd/even 133.1 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -24.19 dB; H2=-189.9 H3=-24.2 H4=-183.4 H5=-43.4 odd/even 154.7 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |

## thd#3 (squelch.flab:24, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -24.13 dB; H2=-184.8 H3=-24.2 H4=-188.8 H5=-43.3 | THD in [-30, -10] dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -24.19 dB; H2=-189.9 H3=-24.2 H4=-183.4 H5=-43.4 | THD in [-30, -10] dB |

## alias#1 (squelch.flab:25, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -150.6 dB below the total | printed only |
| PASS | fs=48000 Quality=1 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -150.7 dB below the total | <= -50 dB |
| PASS | fs=96000 Quality=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -151.6 dB below the total | printed only |
| PASS | fs=96000 Quality=1 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -151.6 dB below the total | <= -50 dB |

## nlref#1 (squelch.flab:27, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -150.6 dB (reference -157.4); peak 0.386 (reference 0.398, -2.9%); fundamental -8.32 dB (reference -8.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -150.7 dB (reference -242.3); peak 0.395 (reference 0.398, -0.8%); fundamental -8.15 dB (reference -8.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -151.5 dB (reference -269.7); peak 0.395 (reference 0.398, -0.8%); fundamental -8.15 dB (reference -8.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -151.6 dB (reference -277.2); peak 0.397 (reference 0.398, -0.2%); fundamental -8.11 dB (reference -8.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#2 (squelch.flab:28, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -150.0 dB (reference -290.7); peak 0.261 (reference 0.261, -0.0%); fundamental -11.68 dB (reference -11.68) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -151.5 dB (reference -290.0); peak 0.261 (reference 0.261, -0.0%); fundamental -11.69 dB (reference -11.69) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#3 (squelch.flab:29, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.9 Thin=1 Comp=0 Drive=1 | non-harmonic -151.6 dB (reference -289.6); peak 0.208 (reference 0.208, +0.1%); fundamental -13.63 dB (reference -13.64) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.9 Thin=1 Comp=0 Drive=1 | non-harmonic -152.6 dB (reference -284.1); peak 0.209 (reference 0.209, +0.0%); fundamental -13.61 dB (reference -13.61) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nonfinite#1 (squelch.flab:30, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 +inf f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 nan f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 1e39 f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 +inf f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 nan f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=0 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 +inf f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 nan f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 1e39 f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 +inf f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 nan f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=48000 Quality=1 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 +inf f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 nan f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 1e39 f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 +inf f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 nan f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=0 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 +inf f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 nan f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 1e39 f32 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 +inf f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 nan f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |
| PASS | fs=96000 Quality=1 1e39 f64 | 0 non-finite output samples; 0 of the clean level apart 0.50 s after the kick; reloaded state finite | 0 non-finite samples, back within 0.1% of the clean run, reloaded state finite |

## dc#1 (squelch.flab:31, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -196.51 dBFS | <= -80 dBFS |
| PASS | fs=96000  | zero input -6000.00 dBFS, multisine -199.90 dBFS | <= -80 dBFS |

## stability#1 (squelch.flab:32, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.745 | all finite, peak <= 48 |
| PASS | fs=96000  | 0 non-finite, peak 2.295 | all finite, peak <= 48 |

## denormal#1 (squelch.flab:33, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## zipper#1 (squelch.flab:34, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | sidebands at carrier +/- m*fs/512: -47.6 dB | <= -46 dB |
| PASS | fs=96000  | sidebands at carrier +/- m*fs/512: -53.1 dB | <= -46 dB |

## blocks#1 (squelch.flab:35, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (squelch.flab:36, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 1.86e-09 (5.36e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000  | max diff 9.31e-10 (4.24e-08 of peak) | <= 2^-23 of peak |

## channels#1 (squelch.flab:37, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |
| PASS | fs=96000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (squelch.flab:38, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |
| PASS | fs=96000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=96000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (squelch.flab:39, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+0.000dB 44100Hz:+0.000dB | within 0.1 dB |

## glide#1 (squelch.flab:40, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 5.051 ms | 5.000 ms +/- 10% |
| PASS | fs=96000  | 63% rise 5.026 ms | 5.000 ms +/- 10% |

## latency#1 (squelch.flab:41, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |
| PASS | fs=96000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |

## dc#2 (squelch.flab:44, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | zero input -6000.00 dBFS, multisine -196.71 dBFS | <= -80 dBFS |
| PASS | fs=96000 Quality=1 | zero input -6000.00 dBFS, multisine -199.88 dBFS | <= -80 dBFS |

## denormal#2 (squelch.flab:45, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## blocks#2 (squelch.flab:46, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32 Quality=1 | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64 Quality=1 | bit-identical across blocks | bit-identical |

## precision#2 (squelch.flab:47, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | max diff 1.83e-09 (5.28e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000 Quality=1 | max diff 9.29e-10 (4.24e-08 of peak) | <= 2^-23 of peak |

## channels#2 (squelch.flab:48, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | stereo equals two mono runs bit for bit | bit-identical |

## reload#2 (squelch.flab:49, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000 Quality=1 [bad blob] | no trap, finite output | no trap, finite output |

## stability#2 (squelch.flab:51, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=0 Comp=1 | 0 non-finite, peak 2.686 | all finite, peak <= 48 |
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=1 Comp=1 | 0 non-finite, peak 2.620 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=0 Comp=1 | 0 non-finite, peak 2.844 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=1 Comp=1 | 0 non-finite, peak 2.800 | all finite, peak <= 48 |

