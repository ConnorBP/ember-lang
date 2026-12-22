# filter_lab report: /home/connor/ember-lang-plugin/examples/filters/prism.flab

- script: `/home/connor/ember-lang-plugin/examples/filters/prism.flab` ()
- tier: quick, FTZ: on (as the VST wrapper), seed 1

| check | file:line | expected | outcome | verdict |
|---|---|---|---|---|
| response#1 | prism.flab:9 | PASS | PASS | ok |
| response#2 | prism.flab:10 | PASS | PASS | ok |
| response#3 | prism.flab:11 | PASS | PASS | ok |
| response#4 | prism.flab:12 | PASS | PASS | ok |
| response#5 | prism.flab:13 | PASS | PASS | ok |
| response#6 | prism.flab:15 | PASS | PASS | ok |
| cutoff#1 | prism.flab:16 | PASS | PASS | ok |
| cutoff#2 | prism.flab:17 | PASS | PASS | ok |
| slope#1 | prism.flab:18 | PASS | PASS | ok |
| slope#2 | prism.flab:19 | PASS | PASS | ok |
| slope#3 | prism.flab:20 | PASS | PASS | ok |
| slope#4 | prism.flab:21 | PASS | PASS | ok |
| resonance#1 | prism.flab:22 | PASS | PASS | ok |
| nonosc#1 | prism.flab:23 | PASS | PASS | ok |
| compress#1 | prism.flab:24 | PASS | PASS | ok |
| thd#1 | prism.flab:25 | PASS | PASS | ok |
| alias#1 | prism.flab:28 | PASS | PASS | ok |
| nlref#1 | prism.flab:31 | PASS | PASS | ok |
| nlref#2 | prism.flab:32 | PASS | PASS | ok |
| nlref#3 | prism.flab:33 | PASS | PASS | ok |
| nlref#4 | prism.flab:34 | PASS | PASS | ok |
| nonfinite#1 | prism.flab:35 | PASS | PASS | ok |
| dc#1 | prism.flab:36 | PASS | PASS | ok |
| stability#1 | prism.flab:37 | PASS | PASS | ok |
| denormal#1 | prism.flab:38 | PASS | PASS | ok |
| zipper#1 | prism.flab:39 | PASS | PASS | ok |
| blocks#1 | prism.flab:40 | PASS | PASS | ok |
| precision#1 | prism.flab:41 | PASS | PASS | ok |
| channels#1 | prism.flab:42 | PASS | PASS | ok |
| reload#1 | prism.flab:43 | PASS | PASS | ok |
| rate_change#1 | prism.flab:44 | PASS | PASS | ok |
| glide#1 | prism.flab:45 | PASS | PASS | ok |
| latency#1 | prism.flab:46 | PASS | PASS | ok |
| dc#2 | prism.flab:49 | PASS | PASS | ok |
| denormal#2 | prism.flab:50 | PASS | PASS | ok |
| blocks#2 | prism.flab:51 | PASS | PASS | ok |
| precision#2 | prism.flab:52 | PASS | PASS | ok |
| channels#2 | prism.flab:53 | PASS | PASS | ok |
| reload#2 | prism.flab:54 | PASS | PASS | ok |
| stability#2 | prism.flab:56 | PASS | PASS | ok |

RESULT: OK (40 checks, 0 unexpected)

## response#1 (prism.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=50 Resonance=0 | worst 0.00002 dB @1566 Hz, 0.0001 deg @1521 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=50 Resonance=0.5 | worst 0.00003 dB @1355 Hz, 0.0001 deg @1457 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=50 Resonance=1 | worst 0.00009 dB @1242 Hz, 0.0005 deg @1415 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0 | worst 0.00002 dB @16479 Hz, 0.0001 deg @16479 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @16718 Hz, 0.0003 deg @16961 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=1 | worst 0.00005 dB @16961 Hz, 0.0004 deg @16479 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=5000 Resonance=0 | worst 0.00000 dB @20172 Hz, 0.0000 deg @21371 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @20763 Hz, 0.0001 deg @21371 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=5000 Resonance=1 | worst 0.00002 dB @21064 Hz, 0.0001 deg @21064 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=15000 Resonance=0 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21064 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @21064 Hz, 0.0000 deg @19597 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=15000 Resonance=1 | worst 0.00000 dB @15111 Hz, 0.0000 deg @14895 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=50 Resonance=0 | worst 0.00000 dB @26 Hz, 0.0000 deg @50 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @44 Hz, 0.0000 deg @51 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=50 Resonance=1 | worst 0.00003 dB @47 Hz, 0.0003 deg @50 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=1000 Resonance=0 | worst 0.00002 dB @32 Hz, 0.0001 deg @33 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @34 Hz, 0.0002 deg @43 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=1000 Resonance=1 | worst 0.00014 dB @44 Hz, 0.0008 deg @59 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=5000 Resonance=0 | worst 0.00001 dB @182 Hz, 0.0001 deg @206 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @182 Hz, 0.0002 deg @170 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=5000 Resonance=1 | worst 0.00007 dB @182 Hz, 0.0005 deg @172 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @958 Hz, 0.0000 deg @866 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=15000 Resonance=0.5 | worst 0.00003 dB @729 Hz, 0.0001 deg @739 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=15000 Resonance=1 | worst 0.00004 dB @958 Hz, 0.0003 deg @772 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=50 Resonance=0 | worst 0.00001 dB @1226 Hz, 0.0001 deg @1244 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=50 Resonance=0.5 | worst 0.00003 dB @1544 Hz, 0.0003 deg @1544 Hz (nl -153 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=50 Resonance=1 | worst 0.00110 dB @987 Hz, 0.0112 deg @1500 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0 | worst 0.00004 dB @22972 Hz, 0.0002 deg @22972 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.5 | worst 0.00004 dB @22642 Hz, 0.0002 deg @23644 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=1 | worst 0.00007 dB @22642 Hz, 0.0004 deg @22317 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=5000 Resonance=0 | worst 0.00002 dB @40931 Hz, 0.0001 deg @42129 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @40931 Hz, 0.0001 deg @40343 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=5000 Resonance=1 | worst 0.00004 dB @40931 Hz, 0.0005 deg @42129 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=15000 Resonance=0 | worst 0.00000 dB @42129 Hz, 0.0000 deg @42741 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @42741 Hz, 0.0000 deg @42129 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=15000 Resonance=1 | worst 0.00001 dB @42741 Hz, 0.0001 deg @14899 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=50 Resonance=0 | worst 0.00000 dB @53 Hz, 0.0000 deg @31 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @40 Hz, 0.0000 deg @50 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=50 Resonance=1 | worst 0.00047 dB @21 Hz, 0.0017 deg @31 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=1000 Resonance=0 | worst 0.00001 dB @35 Hz, 0.0001 deg @37 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=1000 Resonance=0.5 | worst 0.00002 dB @35 Hz, 0.0001 deg @40 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=1000 Resonance=1 | worst 0.00006 dB @32 Hz, 0.0003 deg @32 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=5000 Resonance=0 | worst 0.00002 dB @193 Hz, 0.0001 deg @161 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=5000 Resonance=0.5 | worst 0.00003 dB @185 Hz, 0.0002 deg @161 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=5000 Resonance=1 | worst 0.00008 dB @211 Hz, 0.0005 deg @211 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=15000 Resonance=0 | worst 0.00001 dB @579 Hz, 0.0001 deg @524 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=15000 Resonance=0.5 | worst 0.00003 dB @596 Hz, 0.0002 deg @524 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=15000 Resonance=1 | worst 0.00011 dB @554 Hz, 0.0004 deg @524 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![prism_flab_response_1](plots/prism_flab_response_1.svg)

data: `data/prism_flab_response_1.csv`

## response#2 (prism.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=50 Resonance=0 | worst 0.00000 dB @89 Hz, 0.0000 deg @82 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @85 Hz, 0.0000 deg @75 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=50 Resonance=1 | worst 0.00004 dB @53 Hz, 0.0003 deg @50 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=0 | worst 0.00000 dB @1835 Hz, 0.0000 deg @1783 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @1683 Hz, 0.0000 deg @1757 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=1 | worst 0.00002 dB @1757 Hz, 0.0002 deg @1000 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=0 | worst 0.00000 dB @8361 Hz, 0.0000 deg @8361 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @8007 Hz, 0.0000 deg @8007 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=1 | worst 0.00002 dB @8241 Hz, 0.0001 deg @4970 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=0 | worst 0.00000 dB @18232 Hz, 0.0000 deg @17713 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @18497 Hz, 0.0000 deg @18497 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=1 | worst 0.00001 dB @18497 Hz, 0.0000 deg @14895 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=50 Resonance=0 | worst 0.00000 dB @52 Hz, 0.0000 deg @51 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=50 Resonance=0.5 | worst 0.00010 dB @50 Hz, 0.0001 deg @50 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=50 Resonance=1 | worst 0.00026 dB @50 Hz, 0.0002 deg @51 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0 | worst 0.00000 dB @1075 Hz, 0.0000 deg @1060 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @986 Hz, 0.0000 deg @986 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=1 | worst 0.00101 dB @1000 Hz, 0.0001 deg @1015 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0 | worst 0.00000 dB @5191 Hz, 0.0000 deg @4899 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @4970 Hz, 0.0000 deg @4970 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=1 | worst 0.00005 dB @4970 Hz, 0.0001 deg @4970 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=0 | worst 0.00000 dB @14681 Hz, 0.0000 deg @13463 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @14895 Hz, 0.0000 deg @14895 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=1 | worst 0.00001 dB @14895 Hz, 0.0000 deg @14895 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=50 Resonance=0 | worst 0.00000 dB @28 Hz, 0.0000 deg @28 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @29 Hz, 0.0000 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=50 Resonance=1 | worst 0.00013 dB @29 Hz, 0.0009 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=0 | worst 0.00000 dB @562 Hz, 0.0000 deg @554 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @562 Hz, 0.0000 deg @562 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=1 | worst 0.00002 dB @587 Hz, 0.0002 deg @1000 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=0 | worst 0.00000 dB @2829 Hz, 0.0000 deg @2448 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @2998 Hz, 0.0000 deg @3042 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=1 | worst 0.00002 dB @2998 Hz, 0.0001 deg @4970 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=0 | worst 0.00000 dB @10533 Hz, 0.0000 deg @11158 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @10999 Hz, 0.0000 deg @10999 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=1 | worst 0.00001 dB @10999 Hz, 0.0000 deg @14895 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=50 Resonance=0 | worst 0.00000 dB @83 Hz, 0.0000 deg @83 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=50 Resonance=0.5 | worst 0.00003 dB @88 Hz, 0.0001 deg @88 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=50 Resonance=1 | worst 0.00241 dB @88 Hz, 0.0225 deg @88 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=0 | worst 0.00000 dB @1783 Hz, 0.0000 deg @1683 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @1758 Hz, 0.0000 deg @1783 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=1000 Resonance=1 | worst 0.00003 dB @1708 Hz, 0.0002 deg @1002 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=0 | worst 0.00000 dB @8120 Hz, 0.0000 deg @8855 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @8238 Hz, 0.0000 deg @8358 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=5000 Resonance=1 | worst 0.00002 dB @8358 Hz, 0.0001 deg @4969 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=0 | worst 0.00000 dB @23644 Hz, 0.0000 deg @23306 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @23306 Hz, 0.0000 deg @23306 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.25 Cutoff=15000 Resonance=1 | worst 0.00001 dB @23306 Hz, 0.0001 deg @14899 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=50 Resonance=0 | worst 0.00000 dB @48 Hz, 0.0000 deg @48 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=50 Resonance=0.5 | worst 0.00009 dB @50 Hz, 0.0001 deg @50 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=50 Resonance=1 | worst 0.00081 dB @50 Hz, 0.0006 deg @50 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0 | worst 0.00000 dB @932 Hz, 0.0000 deg @1077 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @987 Hz, 0.0000 deg @958 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=1 | worst 0.00032 dB @1002 Hz, 0.0001 deg @987 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0 | worst 0.00000 dB @5114 Hz, 0.0000 deg @4897 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @4969 Hz, 0.0000 deg @4969 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=1 | worst 0.00005 dB @4969 Hz, 0.0001 deg @4969 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=0 | worst 0.00000 dB @14266 Hz, 0.0000 deg @15784 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @14899 Hz, 0.0000 deg @14899 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=15000 Resonance=1 | worst 0.00003 dB @14899 Hz, 0.0001 deg @14899 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=50 Resonance=0 | worst 0.00000 dB @28 Hz, 0.0000 deg @28 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @29 Hz, 0.0002 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=50 Resonance=1 | worst 0.00329 dB @29 Hz, 0.0378 deg @29 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=0 | worst 0.00000 dB @605 Hz, 0.0000 deg @596 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @587 Hz, 0.0000 deg @587 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=1000 Resonance=1 | worst 0.00004 dB @587 Hz, 0.0002 deg @1002 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=0 | worst 0.00000 dB @3042 Hz, 0.0000 deg @3042 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @2956 Hz, 0.0000 deg @2956 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=5000 Resonance=1 | worst 0.00002 dB @2956 Hz, 0.0001 deg @4969 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=0 | worst 0.00000 dB @8855 Hz, 0.0000 deg @8728 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @8984 Hz, 0.0000 deg @8728 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.75 Cutoff=15000 Resonance=1 | worst 0.00001 dB @8984 Hz, 0.0001 deg @14899 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![prism_flab_response_2](plots/prism_flab_response_2.svg)

data: `data/prism_flab_response_2.csv`

## response#3 (prism.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=0 | worst 0.00001 dB @21371 Hz, 0.0001 deg @21371 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @10999 Hz, 0.0001 deg @10841 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=1 | worst 0.00003 dB @53 Hz, 0.0003 deg @50 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.00000 dB @21371 Hz, 0.0000 deg @21064 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @35 Hz, 0.0000 deg @19882 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=1 | worst 0.00002 dB @1030 Hz, 0.0002 deg @1000 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=0 | worst 0.00000 dB @33 Hz, 0.0000 deg @21 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @23 Hz, 0.0000 deg @23 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=1 | worst 0.00001 dB @4899 Hz, 0.0001 deg @4970 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=0 | worst 0.00001 dB @41 Hz, 0.0000 deg @47 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=0.5 | worst 0.00001 dB @91 Hz, 0.0000 deg @130 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=1 | worst 0.00000 dB @15111 Hz, 0.0000 deg @14895 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=0 | worst 0.00002 dB @38632 Hz, 0.0001 deg @38079 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @12892 Hz, 0.0001 deg @11486 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=1 | worst 0.00022 dB @151 Hz, 0.0014 deg @145 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.00000 dB @38632 Hz, 0.0000 deg @38079 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @42741 Hz, 0.0000 deg @42741 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=1 | worst 0.00002 dB @1031 Hz, 0.0002 deg @1002 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=0 | worst 0.00000 dB @35 Hz, 0.0000 deg @21 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @22 Hz, 0.0000 deg @22 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=1 | worst 0.00001 dB @4897 Hz, 0.0001 deg @4969 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @32 Hz, 0.0000 deg @25 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=0.5 | worst 0.00001 dB @75 Hz, 0.0000 deg @59 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=1 | worst 0.00001 dB @14685 Hz, 0.0001 deg @14899 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![prism_flab_response_3](plots/prism_flab_response_3.svg)

data: `data/prism_flab_response_3.csv`

## response#4 (prism.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=200 Resonance=0 | worst 0.00006 dB @1225 Hz, 0.0000 deg @1888 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @1123 Hz, 0.0001 deg @200 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=2000 Resonance=0 | worst 0.00072 dB @17459 Hz, 0.0000 deg @16961 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=2000 Resonance=0.8 | worst 0.00072 dB @17459 Hz, 0.0000 deg @17713 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @18766 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8987 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @206 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @203 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @1943 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @2030 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @9385 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=0.5 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @9117 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @24 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @200 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @229 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @233 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @1000 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Morph=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @972 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @16718 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @1189 Hz, 0.0001 deg @200 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=2000 Resonance=0.8 | worst 0.00048 dB @16009 Hz, 0.0000 deg @2000 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @64 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8987 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @16718 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @1189 Hz, 0.0001 deg @200 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=2000 Resonance=0.8 | worst 0.00048 dB @16009 Hz, 0.0000 deg @2000 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @64 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=0.5 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8987 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @16718 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @1189 Hz, 0.0001 deg @200 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @29 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=2000 Resonance=0.8 | worst 0.00048 dB @16009 Hz, 0.0000 deg @2000 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @64 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Morph=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8987 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=200 Resonance=0 | worst 0.00005 dB @1916 Hz, 0.0000 deg @1758 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=200 Resonance=0.8 | worst 0.00005 dB @1835 Hz, 0.0001 deg @199 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=2000 Resonance=0 | worst 0.00014 dB @17462 Hz, 0.0000 deg @17716 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @17462 Hz, 0.0000 deg @17212 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @30223 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8984 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=200 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @205 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0001 deg @199 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @1944 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @2030 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8728 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=0.5 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @9114 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=200 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @26 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0001 deg @199 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @234 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @2001 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @1141 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Morph=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @945 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=200 Resonance=0 | worst 0.00071 dB @34917 Hz, 0.0000 deg @30662 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=200 Resonance=0.8 | worst 0.00004 dB @1758 Hz, 0.0001 deg @199 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @23 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @17212 Hz, 0.0000 deg @2001 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @75 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8984 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=200 Resonance=0 | worst 0.00071 dB @34917 Hz, 0.0000 deg @30662 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=200 Resonance=0.8 | worst 0.00004 dB @1758 Hz, 0.0001 deg @199 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @23 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @17212 Hz, 0.0000 deg @2001 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @75 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=0.5 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8984 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=200 Resonance=0 | worst 0.00071 dB @34917 Hz, 0.0000 deg @30662 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=200 Resonance=0.8 | worst 0.00004 dB @1758 Hz, 0.0001 deg @199 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @23 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @17212 Hz, 0.0000 deg @2001 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @75 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Morph=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8984 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![prism_flab_response_4](plots/prism_flab_response_4.svg)

data: `data/prism_flab_response_4.csv`

## response#5 (prism.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=100 Resonance=0 | worst 0.00346 dB @398 Hz, 0.0057 deg @398 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=100 Resonance=0.5 | worst 0.00391 dB @398 Hz, 0.0010 deg @398 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0 | worst 0.34555 dB @3945 Hz, 0.5718 deg @3945 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.5 | worst 0.39077 dB @3945 Hz, 0.1034 deg @3945 Hz (nl -151 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=100 Resonance=0 | worst 0.00023 dB @21 Hz, 0.0057 deg @398 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=100 Resonance=0.5 | worst 0.00025 dB @22 Hz, 0.0010 deg @398 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=1000 Resonance=0 | worst 0.02479 dB @32 Hz, 0.5718 deg @3945 Hz (nl -146 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=48000 Mode=0 Morph=1 Cutoff=1000 Resonance=0.5 | worst 0.02485 dB @34 Hz, 0.1034 deg @3945 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=100 Resonance=0 | worst 0.00087 dB @400 Hz, 0.0014 deg @400 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=100 Resonance=0.5 | worst 0.00099 dB @400 Hz, 0.0003 deg @394 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0 | worst 0.08516 dB @3943 Hz, 0.1421 deg @3943 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.5 | worst 0.09650 dB @3943 Hz, 0.0258 deg @3943 Hz (nl -151 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=100 Resonance=0 | worst 0.00006 dB @21 Hz, 0.0014 deg @400 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=100 Resonance=0.5 | worst 0.00006 dB @28 Hz, 0.0003 deg @400 Hz (nl -149 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=1000 Resonance=0 | worst 0.00619 dB @32 Hz, 0.1421 deg @3943 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs prism:analog |
| PASS | fs=96000 Mode=0 Morph=1 Cutoff=1000 Resonance=0.5 | worst 0.00622 dB @35 Hz, 0.0258 deg @3943 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs prism:analog |

![prism_flab_response_5](plots/prism_flab_response_5.svg)

data: `data/prism_flab_response_5.csv`

## response#6 (prism.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0.2 | worst 0.00006 dB @1000 Hz, 0.0002 deg @1000 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=48000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0.2 | worst 0.00000 dB @4970 Hz, 0.0000 deg @4970 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=1000 Resonance=0.2 | worst 0.00002 dB @1002 Hz, 0.0000 deg @1002 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |
| PASS | fs=96000 Mode=0 Morph=0.5 Cutoff=5000 Resonance=0.2 | worst 0.00000 dB @4969 Hz, 0.0000 deg @4969 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs prism:tpt |

![prism_flab_response_6](plots/prism_flab_response_6.svg)

data: `data/prism_flab_response_6.csv`

## cutoff#1 (prism.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=100 | -3dB at 99.999 Hz (-0.017 cents) | 100.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=48000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=1000 | -3dB at 1000.025 Hz (+0.043 cents) | 1000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=48000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=8000 | -3dB at 8000.081 Hz (+0.017 cents) | 8000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=100 | -3dB at 99.999 Hz (-0.017 cents) | 100.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=1000 | -3dB at 1000.007 Hz (+0.012 cents) | 1000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=8000 | -3dB at 8000.185 Hz (+0.040 cents) | 8000.000 Hz +/- 5 cents (set cutoff) |

## cutoff#2 (prism.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=100 | -3dB at 100.001 Hz (+0.018 cents) | 100.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=48000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=1000 | -3dB at 999.976 Hz (-0.042 cents) | 1000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=48000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=8000 | -3dB at 7999.348 Hz (-0.141 cents) | 8000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=100 | -3dB at 100.001 Hz (+0.018 cents) | 100.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=1000 | -3dB at 999.993 Hz (-0.012 cents) | 1000.000 Hz +/- 5 cents (set cutoff) |
| PASS | fs=96000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=8000 | -3dB at 7999.787 Hz (-0.046 cents) | 8000.000 Hz +/- 5 cents (set cutoff) |

## slope#1 (prism.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=100 | -12.062 dB/oct over 400..1600 Hz | -12.062 +/- 0.3 (prism:tpt) |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=0.0886 Cutoff=100 | -12.042 dB/oct over 400..1600 Hz | -12.042 +/- 0.3 (prism:tpt) |

## slope#2 (prism.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=8000 | 12.078 dB/oct over 500..2000 Hz | 12.078 +/- 0.3 (prism:tpt) |
| PASS | fs=96000 Mode=0 Morph=1 Resonance=0.0886 Cutoff=8000 | 12.046 dB/oct over 500..2000 Hz | 12.046 +/- 0.3 (prism:tpt) |

## slope#3 (prism.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Resonance=0.0886 Cutoff=100 | -6.028 dB/oct over 400..1600 Hz | -6.028 +/- 0.3 (prism:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0.0886 Cutoff=100 | -6.018 dB/oct over 400..1600 Hz | -6.018 +/- 0.3 (prism:tpt) |

## slope#4 (prism.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Resonance=0.0886 Cutoff=8000 | 6.037 dB/oct over 500..2000 Hz | 6.037 +/- 0.3 (prism:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0.0886 Cutoff=8000 | 6.020 dB/oct over 500..2000 Hz | 6.020 +/- 0.3 (prism:tpt) |

## resonance#1 (prism.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.6 | peak 14.406 dB @990.67 Hz Q=5.1445 (+0.000 dB, -0.00 cents, dQ 0.00%) | peak 14.406 dB @990.67 Hz Q=5.1445 (prism:tpt) |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.8 | peak 21.171 dB @998.01 Hz Q=11.4230 (+0.000 dB, -0.00 cents, dQ 0.00%) | peak 21.171 dB @998.01 Hz Q=11.4230 (prism:tpt) |
| PASS | fs=48000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.95 | peak 26.262 dB @999.36 Hz Q=20.6660 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 26.262 dB @999.36 Hz Q=20.6660 (prism:tpt) |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.6 | peak 14.406 dB @990.61 Hz Q=5.1336 (+0.000 dB, -0.00 cents, dQ 0.00%) | peak 14.406 dB @990.61 Hz Q=5.1336 (prism:tpt) |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.8 | peak 21.170 dB @998.06 Hz Q=11.3957 (+0.000 dB, -0.00 cents, dQ 0.00%) | peak 21.170 dB @998.06 Hz Q=11.3957 (prism:tpt) |
| PASS | fs=96000 Mode=0 Morph=0 Cutoff=1000 Resonance=0.95 | peak 26.251 dB @999.54 Hz Q=20.5592 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 26.251 dB @999.54 Hz Q=20.5592 (prism:tpt) |

## nonosc#1 (prism.flab:23, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Morph=0 Resonance=1 Cutoff=500 | -60 dB after 0.1189 s (model T60 0.1100 s) | <= 2 x T60 = 0.2200 s, no growth |
| PASS | fs=48000 Mode=0 Morph=0 Resonance=1 Cutoff=3000 | -60 dB after 0.0213 s (model T60 0.0183 s) | <= 2 x T60 = 0.0367 s, no growth |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=1 Cutoff=500 | -60 dB after 0.1190 s (model T60 0.1100 s) | <= 2 x T60 = 0.2200 s, no growth |
| PASS | fs=96000 Mode=0 Morph=0 Resonance=1 Cutoff=3000 | -60 dB after 0.0213 s (model T60 0.0183 s) | <= 2 x T60 = 0.0367 s, no growth |

## compress#1 (prism.flab:24, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=1 | peak gain -0.00 dB at -40 dBFS, -10.96 dB at -6 dBFS: falls 10.96 dB | falls at least 3 dB |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=1 | peak gain -0.02 dB at -40 dBFS, -15.09 dB at -6 dBFS: falls 15.06 dB | falls at least 3 dB |

## thd#1 (prism.flab:25, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Resonance=0.2 Cutoff=1000 | THD -124.19 dB; H2=-177.4 H3=-124.2 H4=-178.6 H5=-183.0 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Resonance=0.2 Cutoff=1000 | THD -123.84 dB; H2=-188.5 H3=-123.8 H4=-184.3 H5=-183.1 | THD in [-1e+09, -60] dB |

## alias#1 (prism.flab:28, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -123.6 dB below the total | <= -60 dB |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -93.9 dB below the total | <= -60 dB |
| PASS | fs=96000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -90.4 dB below the total | <= -60 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -134.7 dB below the total | <= -60 dB |

## nlref#1 (prism.flab:31, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -93.9 dB (reference -151.3); peak 2.537 (reference 2.476, +2.5%); fundamental 7.41 dB (reference 7.19) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -134.7 dB (reference -171.5); peak 2.493 (reference 2.478, +0.6%); fundamental 7.25 dB (reference 7.20) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#2 (prism.flab:32, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Cutoff=3000 Resonance=0.7 Drive=1 | non-harmonic -90.4 dB (reference -139.9); peak 2.539 (reference 2.478, +2.5%); fundamental 7.42 dB (reference 7.20) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=0 Mode=0 Cutoff=3000 Resonance=0.7 Drive=1 | non-harmonic -133.3 dB (reference -162.0); peak 2.490 (reference 2.475, +0.6%); fundamental 7.24 dB (reference 7.19) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#3 (prism.flab:33, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -149.6 dB (reference -287.6); peak 1.337 (reference 1.337, -0.0%); fundamental 2.59 dB (reference 2.59) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -151.3 dB (reference -287.4); peak 1.336 (reference 1.336, -0.0%); fundamental 2.58 dB (reference 2.58) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#4 (prism.flab:34, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -145.4 dB (reference -281.0); peak 0.101 (reference 0.102, -0.2%); fundamental -20.10 dB (reference -20.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -147.6 dB (reference -266.2); peak 0.102 (reference 0.102, -0.0%); fundamental -20.06 dB (reference -20.05) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nonfinite#1 (prism.flab:35, expected PASS)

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

## dc#1 (prism.flab:36, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -153.29 dBFS | <= -80 dBFS |
| PASS | fs=96000  | zero input -6000.00 dBFS, multisine -161.20 dBFS | <= -80 dBFS |

## stability#1 (prism.flab:37, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 1.550 | all finite, peak <= 48 |
| PASS | fs=96000  | 0 non-finite, peak 1.281 | all finite, peak <= 48 |

## denormal#1 (prism.flab:38, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## zipper#1 (prism.flab:39, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | sidebands at carrier +/- m*fs/512: -50.3 dB | <= -46 dB |
| PASS | fs=96000  | sidebands at carrier +/- m*fs/512: -56.0 dB | <= -46 dB |

## blocks#1 (prism.flab:40, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (prism.flab:41, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 7.45e-09 (3.23e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000  | max diff 7.37e-09 (4.61e-08 of peak) | <= 2^-23 of peak |

## channels#1 (prism.flab:42, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |
| PASS | fs=96000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (prism.flab:43, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |
| PASS | fs=96000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=96000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (prism.flab:44, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+0.000dB 44100Hz:+0.000dB | within 0.1 dB |

## glide#1 (prism.flab:45, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 5.170 ms | 5.000 ms +/- 10% |
| PASS | fs=96000  | 63% rise 5.139 ms | 5.000 ms +/- 10% |

## latency#1 (prism.flab:46, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |
| PASS | fs=96000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |

## dc#2 (prism.flab:49, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | zero input -6000.00 dBFS, multisine -153.79 dBFS | <= -80 dBFS |
| PASS | fs=96000 Quality=1 | zero input -6000.00 dBFS, multisine -160.50 dBFS | <= -80 dBFS |

## denormal#2 (prism.flab:50, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## blocks#2 (prism.flab:51, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32 Quality=1 | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64 Quality=1 | bit-identical across blocks | bit-identical |

## precision#2 (prism.flab:52, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | max diff 7.44e-09 (3.23e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000 Quality=1 | max diff 7.34e-09 (4.6e-08 of peak) | <= 2^-23 of peak |

## channels#2 (prism.flab:53, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | stereo equals two mono runs bit for bit | bit-identical |

## reload#2 (prism.flab:54, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000 Quality=1 [bad blob] | no trap, finite output | no trap, finite output |

## stability#2 (prism.flab:56, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=0 | 0 non-finite, peak 1.268 | all finite, peak <= 48 |
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=1 | 0 non-finite, peak 0.935 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=0 | 0 non-finite, peak 0.812 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=1 | 0 non-finite, peak 0.791 | all finite, peak <= 48 |

