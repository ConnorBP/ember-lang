# filter_lab report: /home/connor/ember-lang-plugin/examples/filters/cascade.flab

- script: `/home/connor/ember-lang-plugin/examples/filters/cascade.flab` ()
- tier: quick, FTZ: on (as the VST wrapper), seed 1

| check | file:line | expected | outcome | verdict |
|---|---|---|---|---|
| response#1 | cascade.flab:9 | PASS | PASS | ok |
| response#2 | cascade.flab:10 | PASS | PASS | ok |
| response#3 | cascade.flab:11 | PASS | PASS | ok |
| response#4 | cascade.flab:12 | PASS | PASS | ok |
| cutoff#1 | cascade.flab:13 | PASS | PASS | ok |
| slope#1 | cascade.flab:14 | PASS | PASS | ok |
| slope#2 | cascade.flab:15 | PASS | PASS | ok |
| slope#3 | cascade.flab:16 | PASS | PASS | ok |
| slope#4 | cascade.flab:17 | PASS | PASS | ok |
| resonance#1 | cascade.flab:18 | PASS | PASS | ok |
| selfosc#1 | cascade.flab:19 | PASS | PASS | ok |
| selfosc#2 | cascade.flab:20 | PASS | PASS | ok |
| compress#1 | cascade.flab:21 | PASS | PASS | ok |
| thd#1 | cascade.flab:22 | PASS | PASS | ok |
| thd#2 | cascade.flab:23 | PASS | PASS | ok |
| thd#3 | cascade.flab:24 | PASS | PASS | ok |
| alias#1 | cascade.flab:25 | PASS | PASS | ok |
| nlref#1 | cascade.flab:27 | PASS | PASS | ok |
| nlref#2 | cascade.flab:29 | PASS | PASS | ok |
| nlref#3 | cascade.flab:30 | PASS | PASS | ok |
| nlref#4 | cascade.flab:31 | PASS | PASS | ok |
| nlref#5 | cascade.flab:32 | PASS | PASS | ok |
| nonfinite#1 | cascade.flab:33 | PASS | PASS | ok |
| dc#1 | cascade.flab:34 | PASS | PASS | ok |
| stability#1 | cascade.flab:35 | PASS | PASS | ok |
| denormal#1 | cascade.flab:36 | PASS | PASS | ok |
| zipper#1 | cascade.flab:37 | PASS | PASS | ok |
| blocks#1 | cascade.flab:38 | PASS | PASS | ok |
| precision#1 | cascade.flab:39 | PASS | PASS | ok |
| channels#1 | cascade.flab:40 | PASS | PASS | ok |
| reload#1 | cascade.flab:41 | PASS | PASS | ok |
| rate_change#1 | cascade.flab:42 | PASS | PASS | ok |
| glide#1 | cascade.flab:43 | PASS | PASS | ok |
| latency#1 | cascade.flab:44 | PASS | PASS | ok |
| dc#2 | cascade.flab:47 | PASS | PASS | ok |
| denormal#2 | cascade.flab:48 | PASS | PASS | ok |
| blocks#2 | cascade.flab:49 | PASS | PASS | ok |
| precision#2 | cascade.flab:50 | PASS | PASS | ok |
| channels#2 | cascade.flab:51 | PASS | PASS | ok |
| reload#2 | cascade.flab:52 | PASS | PASS | ok |
| stability#2 | cascade.flab:54 | PASS | PASS | ok |

RESULT: OK (41 checks, 0 unexpected)

## response#1 (cascade.flab:9, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=50 Resonance=0 | worst 0.00001 dB @251 Hz, 0.0001 deg @255 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @47 Hz, 0.0001 deg @39 Hz (nl -141 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=50 Resonance=0.9 | worst 0.00011 dB @51 Hz, 0.0007 deg @48 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.00002 dB @5266 Hz, 0.0001 deg @5043 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @5266 Hz, 0.0000 deg @4557 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.9 | worst 0.00004 dB @986 Hz, 0.0003 deg @972 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0 | worst 0.00002 dB @16479 Hz, 0.0002 deg @16479 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @16479 Hz, 0.0000 deg @15331 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=5000 Resonance=0.9 | worst 0.00003 dB @4970 Hz, 0.0002 deg @4829 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=15000 Resonance=0 | worst 0.00001 dB @21064 Hz, 0.0000 deg @21371 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @20763 Hz, 0.0000 deg @21064 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Cutoff=15000 Resonance=0.9 | worst 0.00001 dB @14895 Hz, 0.0001 deg @14681 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=0 | worst 0.00001 dB @1189 Hz, 0.0001 deg @1375 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @1543 Hz, 0.0001 deg @1436 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=50 Resonance=0.9 | worst 0.00011 dB @51 Hz, 0.0007 deg @48 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.00002 dB @16961 Hz, 0.0002 deg @16242 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @16479 Hz, 0.0001 deg @16479 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0.9 | worst 0.00004 dB @986 Hz, 0.0003 deg @972 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=0 | worst 0.00001 dB @20763 Hz, 0.0000 deg @21371 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @20763 Hz, 0.0000 deg @21371 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=5000 Resonance=0.9 | worst 0.00003 dB @4970 Hz, 0.0002 deg @4829 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @19316 Hz, 0.0000 deg @21371 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @14895 Hz, 0.0000 deg @13857 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=1 Cutoff=15000 Resonance=0.9 | worst 0.00001 dB @14895 Hz, 0.0001 deg @14681 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=50 Resonance=0 | worst 0.00001 dB @2955 Hz, 0.0001 deg @2749 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=50 Resonance=0.5 | worst 0.00004 dB @3042 Hz, 0.0001 deg @2311 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=50 Resonance=0.9 | worst 0.00010 dB @51 Hz, 0.0007 deg @48 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=1000 Resonance=0 | worst 0.00003 dB @22 Hz, 0.0001 deg @21 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=1000 Resonance=0.5 | worst 0.00005 dB @31 Hz, 0.0002 deg @31 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=1000 Resonance=0.9 | worst 0.00024 dB @45 Hz, 0.0012 deg @42 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=5000 Resonance=0 | worst 0.00003 dB @82 Hz, 0.0001 deg @86 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=5000 Resonance=0.5 | worst 0.00004 dB @150 Hz, 0.0002 deg @170 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=5000 Resonance=0.9 | worst 0.00015 dB @194 Hz, 0.0006 deg @223 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=15000 Resonance=0 | worst 0.00002 dB @427 Hz, 0.0001 deg @404 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=15000 Resonance=0.5 | worst 0.00002 dB @795 Hz, 0.0001 deg @631 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=2 Cutoff=15000 Resonance=0.9 | worst 0.00006 dB @1000 Hz, 0.0003 deg @958 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=50 Resonance=0 | worst 0.00001 dB @21 Hz, 0.0003 deg @21 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=50 Resonance=0.5 | worst 0.00005 dB @21 Hz, 0.0003 deg @23 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=50 Resonance=0.9 | worst 0.00033 dB @22 Hz, 0.0023 deg @21 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=1000 Resonance=0 | worst 0.00057 dB @194 Hz, 0.0034 deg @191 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=1000 Resonance=0.5 | worst 0.00011 dB @233 Hz, 0.0013 deg @233 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=1000 Resonance=0.9 | worst 0.00040 dB @281 Hz, 0.0028 deg @277 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=5000 Resonance=0 | worst 0.00080 dB @944 Hz, 0.0048 deg @944 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=5000 Resonance=0.5 | worst 0.00013 dB @1207 Hz, 0.0010 deg @1207 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=5000 Resonance=0.9 | worst 0.00029 dB @1335 Hz, 0.0028 deg @1335 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=15000 Resonance=0 | worst 0.00068 dB @4179 Hz, 0.0038 deg @4119 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=15000 Resonance=0.5 | worst 0.00007 dB @5191 Hz, 0.0007 deg @5116 Hz (nl -136 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Cutoff=15000 Resonance=0.9 | worst 0.00029 dB @5743 Hz, 0.0028 deg @5743 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=50 Resonance=0 | worst 0.00001 dB @85 Hz, 0.0000 deg @274 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @141 Hz, 0.0001 deg @138 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=50 Resonance=0.9 | worst 0.00015 dB @243 Hz, 0.0010 deg @274 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.00001 dB @5265 Hz, 0.0002 deg @5188 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @5341 Hz, 0.0001 deg @5341 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.9 | worst 0.00005 dB @1002 Hz, 0.0003 deg @958 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=5000 Resonance=0 | worst 0.00003 dB @21372 Hz, 0.0001 deg @22317 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @20764 Hz, 0.0000 deg @19042 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=5000 Resonance=0.9 | worst 0.00003 dB @4969 Hz, 0.0002 deg @4827 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=15000 Resonance=0 | worst 0.00001 dB @35426 Hz, 0.0001 deg @37532 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=15000 Resonance=0.5 | worst 0.00001 dB @36464 Hz, 0.0000 deg @35941 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Cutoff=15000 Resonance=0.9 | worst 0.00002 dB @14899 Hz, 0.0002 deg @14474 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=0 | worst 0.00001 dB @1500 Hz, 0.0001 deg @1191 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @1077 Hz, 0.0001 deg @1141 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=50 Resonance=0.9 | worst 0.00009 dB @1261 Hz, 0.0010 deg @1500 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.00002 dB @22972 Hz, 0.0001 deg @23306 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.00001 dB @24337 Hz, 0.0001 deg @23988 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0.9 | worst 0.00005 dB @1002 Hz, 0.0003 deg @958 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=0 | worst 0.00001 dB @38632 Hz, 0.0002 deg @42129 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @41525 Hz, 0.0001 deg @41525 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=5000 Resonance=0.9 | worst 0.00003 dB @4969 Hz, 0.0002 deg @4827 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @39765 Hz, 0.0000 deg @39765 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @41525 Hz, 0.0000 deg @12346 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=1 Cutoff=15000 Resonance=0.9 | worst 0.00002 dB @14899 Hz, 0.0002 deg @14474 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=50 Resonance=0 | worst 0.00001 dB @3042 Hz, 0.0001 deg @2914 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=50 Resonance=0.5 | worst 0.00002 dB @2956 Hz, 0.0001 deg @2789 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=50 Resonance=0.9 | worst 0.00008 dB @146 Hz, 0.0005 deg @48 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=1000 Resonance=0 | worst 0.00001 dB @21 Hz, 0.0001 deg @33923 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @29 Hz, 0.0001 deg @42 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=1000 Resonance=0.9 | worst 0.00018 dB @35 Hz, 0.0006 deg @47 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=5000 Resonance=0 | worst 0.00003 dB @86 Hz, 0.0001 deg @89 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=5000 Resonance=0.5 | worst 0.00005 dB @144 Hz, 0.0002 deg @161 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=5000 Resonance=0.9 | worst 0.00022 dB @185 Hz, 0.0009 deg @190 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=15000 Resonance=0 | worst 0.00003 dB @278 Hz, 0.0001 deg @283 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=15000 Resonance=0.5 | worst 0.00004 dB @453 Hz, 0.0001 deg @480 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=2 Cutoff=15000 Resonance=0.9 | worst 0.00011 dB @561 Hz, 0.0004 deg @570 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=50 Resonance=0 | worst 0.00001 dB @21 Hz, 0.0004 deg @21 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=50 Resonance=0.5 | worst 0.00005 dB @23 Hz, 0.0002 deg @31 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=50 Resonance=0.9 | worst 0.00028 dB @21 Hz, 0.0018 deg @23 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=1000 Resonance=0 | worst 0.00080 dB @182 Hz, 0.0057 deg @182 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=1000 Resonance=0.5 | worst 0.00016 dB @256 Hz, 0.0009 deg @234 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=1000 Resonance=0.9 | worst 0.00045 dB @261 Hz, 0.0040 deg @300 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=5000 Resonance=0 | worst 0.00063 dB @932 Hz, 0.0031 deg @918 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=5000 Resonance=0.5 | worst 0.00017 dB @1191 Hz, 0.0010 deg @1191 Hz (nl -139 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=5000 Resonance=0.9 | worst 0.00023 dB @1356 Hz, 0.0034 deg @1337 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=15000 Resonance=0 | worst 0.00051 dB @3042 Hz, 0.0039 deg @2956 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=15000 Resonance=0.5 | worst 0.00011 dB @3776 Hz, 0.0008 deg @3776 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Cutoff=15000 Resonance=0.9 | worst 0.00025 dB @4178 Hz, 0.0019 deg @4238 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |

![cascade_flab_response_1](plots/cascade_flab_response_1.svg)

data: `data/cascade_flab_response_1.csv`

## response#2 (cascade.flab:10, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Comp=0.5 Cutoff=500 Resonance=0.7 | worst 0.00003 dB @479 Hz, 0.0003 deg @453 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=0 Comp=1 Cutoff=500 Resonance=0.7 | worst 0.00008 dB @479 Hz, 0.0006 deg @453 Hz (nl -109 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Comp=0.5 Cutoff=500 Resonance=0.7 | worst 0.00356 dB @103 Hz, 0.0165 deg @117 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Mode=3 Comp=1 Cutoff=500 Resonance=0.7 | worst 0.01111 dB @91 Hz, 0.0479 deg @97 Hz (nl -112 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Comp=0.5 Cutoff=500 Resonance=0.7 | worst 0.00005 dB @488 Hz, 0.0004 deg @458 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=0 Comp=1 Cutoff=500 Resonance=0.7 | worst 0.00013 dB @488 Hz, 0.0009 deg @458 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Comp=0.5 Cutoff=500 Resonance=0.7 | worst 0.00603 dB @103 Hz, 0.0269 deg @110 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Mode=3 Comp=1 Cutoff=500 Resonance=0.7 | worst 0.02141 dB @89 Hz, 0.1804 deg @92 Hz (nl -110 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |

![cascade_flab_response_2](plots/cascade_flab_response_2.svg)

data: `data/cascade_flab_response_2.csv`

## response#3 (cascade.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=200 Resonance=0 | worst 0.00007 dB @1044 Hz, 0.0001 deg @1015 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @1075 Hz, 0.0002 deg @185 Hz (nl -122 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=2000 Resonance=0 | worst 0.00014 dB @9943 Hz, 0.0001 deg @9521 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.8 | worst 0.00014 dB @8606 Hz, 0.0001 deg @1861 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @19039 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8483 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=200 Resonance=0 | worst 0.00011 dB @6084 Hz, 0.0001 deg @5500 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=200 Resonance=0.8 | worst 0.00010 dB @6173 Hz, 0.0002 deg @185 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @18232 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @1861 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @7892 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @8483 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=200 Resonance=0 | worst 0.00020 dB @11158 Hz, 0.0001 deg @11321 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=200 Resonance=0.8 | worst 0.00022 dB @11321 Hz, 0.0003 deg @11822 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0002 deg @32 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0002 deg @81 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0001 deg @166 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0002 deg @320 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0088 deg @37 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0103 deg @51 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0031 deg @370 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0017 deg @516 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0035 deg @1707 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0013 deg @2379 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=200 Resonance=0 | worst 0.00003 dB @1061 Hz, 0.0002 deg @1093 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @205 Hz, 0.0003 deg @182 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=2000 Resonance=0 | worst 0.00007 dB @7447 Hz, 0.0001 deg @9940 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.8 | worst 0.00007 dB @7235 Hz, 0.0001 deg @10686 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=9000 Resonance=0 | worst 0.00108 dB @36995 Hz, 0.0002 deg @36464 Hz (nl -142 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8358 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=200 Resonance=0 | worst 0.00006 dB @2345 Hz, 0.0001 deg @5909 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=200 Resonance=0.8 | worst 0.00006 dB @205 Hz, 0.0003 deg @182 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=2000 Resonance=0 | worst 0.00104 dB @36995 Hz, 0.0001 deg @31560 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0001 deg @37532 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @32484 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @8358 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=200 Resonance=0 | worst 0.00009 dB @11823 Hz, 0.0001 deg @11653 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=200 Resonance=0.8 | worst 0.00011 dB @12346 Hz, 0.0003 deg @182 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0001 deg @53 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0006 deg @67 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0002 deg @146 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0004 deg @349 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=200 Resonance=0 | worst 0.00118 dB @37 Hz, 0.0049 deg @37 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0049 deg @51 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0042 deg @376 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0017 deg @517 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0036 deg @1708 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0015 deg @2521 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs cascade:tpt |

![cascade_flab_response_3](plots/cascade_flab_response_3.svg)

data: `data/cascade_flab_response_3.csv`

## response#4 (cascade.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=100 Resonance=0 | worst 0.00692 dB @398 Hz, 0.0115 deg @398 Hz (nl -145 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=0 Cutoff=100 Resonance=0.5 | worst 0.00690 dB @398 Hz, 0.0112 deg @398 Hz (nl -136 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.69112 dB @3945 Hz, 1.1435 deg @3945 Hz (nl -142 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.68941 dB @3945 Hz, 1.1127 deg @3945 Hz (nl -143 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=1 Cutoff=100 Resonance=0 | worst 0.00346 dB @398 Hz, 0.0057 deg @398 Hz (nl -145 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=1 Cutoff=100 Resonance=0.5 | worst 0.00344 dB @398 Hz, 0.0054 deg @398 Hz (nl -135 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.34556 dB @3945 Hz, 0.5718 deg @3945 Hz (nl -144 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=48000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.34386 dB @3945 Hz, 0.5409 deg @3945 Hz (nl -142 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=0 Cutoff=100 Resonance=0 | worst 0.00175 dB @400 Hz, 0.0029 deg @400 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=0 Cutoff=100 Resonance=0.5 | worst 0.00175 dB @400 Hz, 0.0028 deg @400 Hz (nl -150 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0 | worst 0.17031 dB @3943 Hz, 0.2841 deg @3943 Hz (nl -143 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.5 | worst 0.16990 dB @3943 Hz, 0.2763 deg @3943 Hz (nl -144 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=1 Cutoff=100 Resonance=0 | worst 0.00088 dB @400 Hz, 0.0014 deg @400 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=1 Cutoff=100 Resonance=0.5 | worst 0.00087 dB @400 Hz, 0.0014 deg @400 Hz (nl -145 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0 | worst 0.08516 dB @3943 Hz, 0.1421 deg @3943 Hz (nl -145 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |
| PASS | fs=96000 Mode=1 Cutoff=1000 Resonance=0.5 | worst 0.08474 dB @3943 Hz, 0.1342 deg @3943 Hz (nl -143 dB) | <= 1 dB, 1e+09 deg vs cascade:analog |

![cascade_flab_response_4](plots/cascade_flab_response_4.svg)

data: `data/cascade_flab_response_4.csv`

## cutoff#1 (cascade.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Resonance=0 Cutoff=50 | -3dB at 21.992 Hz (-0.000 cents) | 21.992 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=48000 Mode=0 Resonance=0 Cutoff=1000 | -3dB at 435.476 Hz (-0.000 cents) | 435.476 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=48000 Mode=0 Resonance=0 Cutoff=8000 | -3dB at 3759.162 Hz (-0.000 cents) | 3759.162 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=48000 Mode=1 Resonance=0 Cutoff=50 | -3dB at 32.374 Hz (-0.000 cents) | 32.374 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=48000 Mode=1 Resonance=0 Cutoff=1000 | -3dB at 644.118 Hz (-0.000 cents) | 644.118 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=48000 Mode=1 Resonance=0 Cutoff=8000 | -3dB at 5435.589 Hz (-0.000 cents) | 5435.590 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=0 Resonance=0 Cutoff=50 | -3dB at 22.295 Hz (-0.000 cents) | 22.295 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=0 Resonance=0 Cutoff=1000 | -3dB at 435.133 Hz (+0.000 cents) | 435.133 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=0 Resonance=0 Cutoff=8000 | -3dB at 3545.433 Hz (-0.000 cents) | 3545.434 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0 Cutoff=50 | -3dB at 32.623 Hz (-0.000 cents) | 32.623 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0 Cutoff=1000 | -3dB at 643.731 Hz (+0.000 cents) | 643.731 Hz +/- 5 cents (cascade:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0 Cutoff=8000 | -3dB at 5218.181 Hz (-0.000 cents) | 5218.182 Hz +/- 5 cents (cascade:tpt) |

## slope#1 (cascade.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Resonance=0 Cutoff=100 | -23.694 dB/oct over 400..1600 Hz | -23.694 +/- 0.3 (cascade:tpt) |
| PASS | fs=96000 Mode=0 Resonance=0 Cutoff=100 | -23.656 dB/oct over 400..1600 Hz | -23.656 +/- 0.3 (cascade:tpt) |

## slope#2 (cascade.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Resonance=0 Cutoff=100 | -11.847 dB/oct over 400..1600 Hz | -11.847 +/- 0.3 (cascade:tpt) |
| PASS | fs=96000 Mode=1 Resonance=0 Cutoff=100 | -11.828 dB/oct over 400..1600 Hz | -11.828 +/- 0.3 (cascade:tpt) |

## slope#3 (cascade.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=3 Resonance=0 Cutoff=8000 | 23.828 dB/oct over 500..2000 Hz | 23.800 +/- 0.3 (cascade:tpt) |
| PASS | fs=96000 Mode=3 Resonance=0 Cutoff=8000 | 23.703 dB/oct over 500..2000 Hz | 23.684 +/- 0.3 (cascade:tpt) |

## slope#4 (cascade.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=2 Resonance=0 Cutoff=4000 | 11.633 dB/oct over 250..1000 Hz | 11.633 +/- 0.3 (cascade:tpt) |
| PASS | fs=96000 Mode=2 Resonance=0 Cutoff=4000 | 11.606 dB/oct over 250..1000 Hz | 11.606 +/- 0.3 (cascade:tpt) |

## resonance#1 (cascade.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.6 | peak -0.165 dB @868.13 Hz Q=3.5134 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak -0.165 dB @868.13 Hz Q=3.5134 (cascade:tpt) |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.9 | peak 11.135 dB @973.15 Hz Q=18.7632 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 11.135 dB @973.15 Hz Q=18.7632 (cascade:tpt) |
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.97 | peak 19.652 dB @991.43 Hz Q=43.2680 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 19.652 dB @991.43 Hz Q=43.2677 (cascade:tpt) |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.6 | peak -0.165 dB @867.91 Hz Q=3.5081 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak -0.165 dB @867.91 Hz Q=3.5081 (cascade:tpt) |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.9 | peak 11.141 dB @973.14 Hz Q=18.7647 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 11.141 dB @973.15 Hz Q=18.7648 (cascade:tpt) |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.97 | peak 20.136 dB @990.66 Hz Q=47.9407 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 20.136 dB @990.66 Hz Q=47.9404 (cascade:tpt) |

## selfosc#1 (cascade.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=50 | pitch 49.439 Hz (-19.55 cents), level -12.13 dBFS, steady within 0.057 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Cutoff=50 onset | Resonance 0.970: -273.2 dBFS after 4 s; Resonance 1.030: -14.2 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=48000 Quality=1 Cutoff=500 | pitch 494.387 Hz (-19.54 cents), level -12.13 dBFS, steady within 0.000 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Cutoff=5000 | pitch 4944.973 Hz (-19.16 cents), level -12.13 dBFS, steady within 0.001 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=50 | pitch 49.434 Hz (-19.71 cents), level -12.14 dBFS, steady within 0.039 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=50 onset | Resonance 0.970: -279.3 dBFS after 4 s; Resonance 1.030: -14.2 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=96000 Quality=1 Cutoff=500 | pitch 494.386 Hz (-19.55 cents), level -12.13 dBFS, steady within 0.009 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=5000 | pitch 4944.159 Hz (-19.44 cents), level -12.13 dBFS, steady within 0.001 dB | +/- 20 cents, level -15..-3 dBFS, steady <= 0.5 dB |

## selfosc#2 (cascade.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=10000 | pitch 9895.587 Hz (-18.17 cents), level -12.10 dBFS, steady within 0.000 dB | +/- 50 cents, level -15..-3 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Cutoff=10000 | pitch 9889.945 Hz (-19.16 cents), level -12.13 dBFS, steady within 0.001 dB | +/- 50 cents, level -15..-3 dBFS, steady <= 0.5 dB |

## compress#1 (cascade.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Cutoff=1000 Resonance=0.9 | peak gain 11.13 dB at -40 dBFS, 7.86 dB at -6 dBFS: falls 3.27 dB | falls at least 3 dB |
| PASS | fs=96000 Mode=0 Cutoff=1000 Resonance=0.9 | peak gain 11.14 dB at -40 dBFS, 7.50 dB at -6 dBFS: falls 3.63 dB | falls at least 3 dB |

## thd#1 (cascade.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Resonance=0 Cutoff=1000 | THD -87.83 dB; H2=-184.0 H3=-87.8 H4=-183.8 H5=-168.1 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Resonance=0 Cutoff=1000 | THD -87.76 dB; H2=-187.2 H3=-87.8 H4=-185.1 H5=-167.3 | THD in [-1e+09, -60] dB |

## thd#2 (cascade.flab:23, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -39.75 dB; H2=-185.5 H3=-39.8 H4=-188.6 H5=-72.1 odd/even 140.0 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=-12.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -16.60 dB; H2=-183.0 H3=-17.0 H4=-187.6 H5=-27.7 odd/even 162.2 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -11.31 dB; H2=-184.8 H3=-12.4 H4=-185.3 H5=-19.2 odd/even 166.3 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -39.69 dB; H2=-185.8 H3=-39.7 H4=-185.5 H5=-72.0 odd/even 139.5 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-12.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -16.59 dB; H2=-186.8 H3=-17.0 H4=-187.8 H5=-27.7 odd/even 164.0 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -11.34 dB; H2=-180.3 H3=-12.4 H4=-185.2 H5=-19.3 odd/even 164.9 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |

## thd#3 (cascade.flab:24, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -11.31 dB; H2=-184.8 H3=-12.4 H4=-185.3 H5=-19.2 | THD in [-30, -10] dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Drive=1 Resonance=0 Cutoff=1000 | THD -11.34 dB; H2=-180.3 H3=-12.4 H4=-185.2 H5=-19.3 | THD in [-30, -10] dB |

## alias#1 (cascade.flab:25, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -46.8 dB below the total | printed only |
| PASS | fs=48000 Quality=1 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -97.3 dB below the total | <= -50 dB |
| PASS | fs=96000 Quality=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -97.4 dB below the total | printed only |
| PASS | fs=96000 Quality=1 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -129.9 dB below the total | <= -50 dB |

## nlref#1 (cascade.flab:27, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -97.3 dB (reference -165.2); peak 0.649 (reference 0.639, +1.6%); fundamental -3.84 dB (reference -4.00) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -129.9 dB (reference -172.1); peak 0.642 (reference 0.639, +0.4%); fundamental -3.95 dB (reference -3.99) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#2 (cascade.flab:29, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -46.8 dB (reference -80.3); peak 0.678 (reference 0.639, +6.1%); fundamental -3.39 dB (reference -4.00) | non-harmonic <= -40.0 dB (max of reference + 12 and -40), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=0 Mode=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -97.4 dB (reference -141.2); peak 0.649 (reference 0.639, +1.6%); fundamental -3.83 dB (reference -3.99) | non-harmonic <= -40.0 dB (max of reference + 12 and -40), peak within 15%, fundamental within 1 dB |

## nlref#3 (cascade.flab:30, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -152.6 dB (reference -292.9); peak 0.865 (reference 0.865, +0.0%); fundamental -1.09 dB (reference -1.09) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -153.1 dB (reference -292.6); peak 0.866 (reference 0.866, +0.0%); fundamental -1.07 dB (reference -1.07) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#4 (cascade.flab:31, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.9 Comp=1 Drive=1 | non-harmonic -150.5 dB (reference -191.5); peak 1.090 (reference 1.089, +0.1%); fundamental 1.15 dB (reference 1.14) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Cutoff=2000 Resonance=0.9 Comp=1 Drive=1 | non-harmonic -151.9 dB (reference -278.6); peak 1.091 (reference 1.090, +0.0%); fundamental 1.16 dB (reference 1.16) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#5 (cascade.flab:32, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -138.9 dB (reference -207.0); peak 0.465 (reference 0.464, +0.1%); fundamental -7.10 dB (reference -7.13) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=2 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -138.5 dB (reference -201.1); peak 0.958 (reference 0.956, +0.3%); fundamental -1.09 dB (reference -1.12) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=3 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -130.2 dB (reference -130.2); peak 0.945 (reference 0.966, -2.1%); fundamental -5.06 dB (reference -4.98) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -137.5 dB (reference -143.2); peak 0.464 (reference 0.464, +0.0%); fundamental -7.13 dB (reference -7.14) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=2 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -135.1 dB (reference -137.3); peak 0.956 (reference 0.955, +0.1%); fundamental -1.11 dB (reference -1.12) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=3 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -77.9 dB (reference -77.9); peak 0.993 (reference 0.998, -0.6%); fundamental -5.00 dB (reference -4.98) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nonfinite#1 (cascade.flab:33, expected PASS)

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

## dc#1 (cascade.flab:34, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -158.42 dBFS | <= -80 dBFS |
| PASS | fs=96000  | zero input -6000.00 dBFS, multisine -157.04 dBFS | <= -80 dBFS |

## stability#1 (cascade.flab:35, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 3.407 | all finite, peak <= 48 |
| PASS | fs=96000  | 0 non-finite, peak 2.642 | all finite, peak <= 48 |

## denormal#1 (cascade.flab:36, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## zipper#1 (cascade.flab:37, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | sidebands at carrier +/- m*fs/512: -47.2 dB | <= -46 dB |
| PASS | fs=96000  | sidebands at carrier +/- m*fs/512: -52.8 dB | <= -46 dB |

## blocks#1 (cascade.flab:38, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (cascade.flab:39, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 3.72e-09 (3.69e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000  | max diff 3.58e-09 (5.44e-08 of peak) | <= 2^-23 of peak |

## channels#1 (cascade.flab:40, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |
| PASS | fs=96000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (cascade.flab:41, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |
| PASS | fs=96000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=96000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (cascade.flab:42, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+0.000dB 44100Hz:+0.000dB | within 0.1 dB |

## glide#1 (cascade.flab:43, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 5.115 ms | 5.000 ms +/- 10% |
| PASS | fs=96000  | 63% rise 5.070 ms | 5.000 ms +/- 10% |

## latency#1 (cascade.flab:44, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |
| PASS | fs=96000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |

## dc#2 (cascade.flab:47, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | zero input -6000.00 dBFS, multisine -158.51 dBFS | <= -80 dBFS |
| PASS | fs=96000 Quality=1 | zero input -6000.00 dBFS, multisine -157.05 dBFS | <= -80 dBFS |

## denormal#2 (cascade.flab:48, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## blocks#2 (cascade.flab:49, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32 Quality=1 | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64 Quality=1 | bit-identical across blocks | bit-identical |

## precision#2 (cascade.flab:50, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | max diff 3.72e-09 (3.68e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000 Quality=1 | max diff 3.46e-09 (5.26e-08 of peak) | <= 2^-23 of peak |

## channels#2 (cascade.flab:51, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | stereo equals two mono runs bit for bit | bit-identical |

## reload#2 (cascade.flab:52, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000 Quality=1 [bad blob] | no trap, finite output | no trap, finite output |

## stability#2 (cascade.flab:54, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=0 Comp=1 | 0 non-finite, peak 1.974 | all finite, peak <= 48 |
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=1 Comp=1 | 0 non-finite, peak 2.009 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=0 Comp=1 | 0 non-finite, peak 1.699 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=1 Comp=1 | 0 non-finite, peak 1.383 | all finite, peak <= 48 |

