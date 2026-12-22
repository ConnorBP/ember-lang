# filter_lab report: /home/connor/ember-lang-plugin/examples/filters/howl.flab

- script: `/home/connor/ember-lang-plugin/examples/filters/howl.flab` ()
- tier: quick, FTZ: on (as the VST wrapper), seed 1

| check | file:line | expected | outcome | verdict |
|---|---|---|---|---|
| response#1 | howl.flab:11 | PASS | PASS | ok |
| response#2 | howl.flab:12 | PASS | PASS | ok |
| response#3 | howl.flab:13 | PASS | PASS | ok |
| response#4 | howl.flab:14 | PASS | PASS | ok |
| cutoff#1 | howl.flab:15 | PASS | PASS | ok |
| slope#1 | howl.flab:16 | PASS | PASS | ok |
| slope#2 | howl.flab:17 | PASS | PASS | ok |
| resonance#1 | howl.flab:18 | PASS | PASS | ok |
| dc#1 | howl.flab:19 | PASS | PASS | ok |
| stability#1 | howl.flab:20 | PASS | PASS | ok |
| denormal#1 | howl.flab:21 | PASS | PASS | ok |
| zipper#1 | howl.flab:22 | PASS | PASS | ok |
| blocks#1 | howl.flab:23 | PASS | PASS | ok |
| precision#1 | howl.flab:24 | PASS | PASS | ok |
| channels#1 | howl.flab:25 | PASS | PASS | ok |
| reload#1 | howl.flab:26 | PASS | PASS | ok |
| rate_change#1 | howl.flab:27 | PASS | PASS | ok |
| glide#1 | howl.flab:28 | PASS | PASS | ok |
| latency#1 | howl.flab:29 | PASS | PASS | ok |
| selfosc#1 | howl.flab:32 | PASS | PASS | ok |
| selfosc#2 | howl.flab:33 | PASS | PASS | ok |
| contrast#1 | howl.flab:34 | PASS | PASS | ok |
| compress#1 | howl.flab:35 | PASS | PASS | ok |
| thd#1 | howl.flab:36 | PASS | PASS | ok |
| thd#2 | howl.flab:37 | PASS | PASS | ok |
| thd#3 | howl.flab:38 | PASS | PASS | ok |
| thd#4 | howl.flab:39 | PASS | PASS | ok |
| thd#5 | howl.flab:40 | PASS | PASS | ok |
| thd#6 | howl.flab:41 | PASS | PASS | ok |
| alias#1 | howl.flab:43 | PASS | PASS | ok |
| nlref#1 | howl.flab:46 | PASS | PASS | ok |
| nlref#2 | howl.flab:47 | PASS | PASS | ok |
| nlref#3 | howl.flab:48 | PASS | PASS | ok |
| nlref#4 | howl.flab:49 | PASS | PASS | ok |
| nonfinite#1 | howl.flab:50 | PASS | PASS | ok |
| dc#2 | howl.flab:53 | PASS | PASS | ok |
| denormal#2 | howl.flab:54 | PASS | PASS | ok |
| blocks#2 | howl.flab:55 | PASS | PASS | ok |
| precision#2 | howl.flab:56 | PASS | PASS | ok |
| channels#2 | howl.flab:57 | PASS | PASS | ok |
| reload#2 | howl.flab:58 | PASS | PASS | ok |
| stability#2 | howl.flab:60 | PASS | PASS | ok |

RESULT: OK (42 checks, 0 unexpected)

## response#1 (howl.flab:11, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Cutoff=50 Resonance=0 | worst 0.00001 dB @60 Hz, 0.0001 deg @62 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=50 Resonance=0.5 | worst 0.00003 dB @59 Hz, 0.0002 deg @62 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=50 Resonance=0.9 | worst 0.00065 dB @155 Hz, 0.0042 deg @159 Hz (nl -111 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0 | worst 0.00003 dB @45 Hz, 0.0001 deg @15331 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @45 Hz, 0.0001 deg @16479 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | worst 0.00021 dB @1030 Hz, 0.0006 deg @866 Hz (nl -98 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=5000 Resonance=0 | worst 0.00003 dB @45 Hz, 0.0001 deg @35 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=5000 Resonance=0.5 | worst 0.00003 dB @45 Hz, 0.0001 deg @62 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=5000 Resonance=0.9 | worst 0.00019 dB @4899 Hz, 0.0006 deg @5826 Hz (nl -100 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=15000 Resonance=0 | worst 0.00003 dB @45 Hz, 0.0001 deg @62 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=15000 Resonance=0.5 | worst 0.00003 dB @45 Hz, 0.0001 deg @62 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=15000 Resonance=0.9 | worst 0.00016 dB @14895 Hz, 0.0005 deg @14263 Hz (nl -103 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=50 Resonance=0 | worst 0.00002 dB @1395 Hz, 0.0001 deg @1375 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=50 Resonance=0.5 | worst 0.00003 dB @1436 Hz, 0.0001 deg @1189 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=50 Resonance=0.9 | worst 0.00028 dB @50 Hz, 0.0012 deg @56 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0 | worst 0.00001 dB @14681 Hz, 0.0001 deg @16718 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00002 dB @16718 Hz, 0.0001 deg @16718 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | worst 0.00005 dB @986 Hz, 0.0003 deg @16718 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=5000 Resonance=0 | worst 0.00001 dB @21371 Hz, 0.0001 deg @21371 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=5000 Resonance=0.5 | worst 0.00001 dB @20172 Hz, 0.0001 deg @20763 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=5000 Resonance=0.9 | worst 0.00004 dB @4970 Hz, 0.0001 deg @4557 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @20172 Hz, 0.0000 deg @19597 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @21064 Hz, 0.0000 deg @20172 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=15000 Resonance=0.9 | worst 0.00002 dB @15111 Hz, 0.0001 deg @14263 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=50 Resonance=0 | worst 0.00000 dB @4364 Hz, 0.0000 deg @64 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @59 Hz, 0.0001 deg @26 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=50 Resonance=0.9 | worst 0.00050 dB @50 Hz, 0.0021 deg @44 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=1000 Resonance=0 | worst 0.00000 dB @22 Hz, 0.0000 deg @43 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.00002 dB @45 Hz, 0.0001 deg @259 Hz (nl -122 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=1000 Resonance=0.9 | worst 0.00017 dB @1030 Hz, 0.0007 deg @866 Hz (nl -97 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=5000 Resonance=0 | worst 0.00000 dB @42 Hz, 0.0000 deg @45 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @45 Hz, 0.0001 deg @3086 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=5000 Resonance=0.9 | worst 0.00016 dB @4899 Hz, 0.0006 deg @4364 Hz (nl -99 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=15000 Resonance=0 | worst 0.00001 dB @28 Hz, 0.0000 deg @46 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=15000 Resonance=0.5 | worst 0.00003 dB @27 Hz, 0.0001 deg @52 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=15000 Resonance=0.9 | worst 0.00047 dB @52 Hz, 0.0019 deg @23 Hz (nl -99 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=50 Resonance=0 | worst 0.00000 dB @21 Hz, 0.0000 deg @45 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @48 Hz, 0.0000 deg @35 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=50 Resonance=0.9 | worst 0.00028 dB @50 Hz, 0.0012 deg @56 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=1000 Resonance=0 | worst 0.00000 dB @30 Hz, 0.0000 deg @62 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @21 Hz, 0.0000 deg @37 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=1000 Resonance=0.9 | worst 0.00005 dB @986 Hz, 0.0002 deg @905 Hz (nl -114 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=5000 Resonance=0 | worst 0.00000 dB @22 Hz, 0.0000 deg @37 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @21 Hz, 0.0000 deg @21 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=5000 Resonance=0.9 | worst 0.00004 dB @4970 Hz, 0.0001 deg @4557 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=15000 Resonance=0 | worst 0.00001 dB @35 Hz, 0.0001 deg @32 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=15000 Resonance=0.5 | worst 0.00001 dB @42 Hz, 0.0001 deg @36 Hz (nl -143 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=15000 Resonance=0.9 | worst 0.00002 dB @23 Hz, 0.0001 deg @26 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=50 Resonance=0 | worst 0.00002 dB @88 Hz, 0.0001 deg @83 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=50 Resonance=0.5 | worst 0.00006 dB @86 Hz, 0.0003 deg @91 Hz (nl -126 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=50 Resonance=0.9 | worst 0.00099 dB @148 Hz, 0.0068 deg @151 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0 | worst 0.00003 dB @21683 Hz, 0.0002 deg @23644 Hz (nl -122 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @83 Hz, 0.0002 deg @22972 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | worst 0.00016 dB @987 Hz, 0.0006 deg @1318 Hz (nl -102 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=5000 Resonance=0 | worst 0.00003 dB @83 Hz, 0.0001 deg @39765 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=5000 Resonance=0.5 | worst 0.00004 dB @42129 Hz, 0.0001 deg @41525 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=5000 Resonance=0.9 | worst 0.00018 dB @5041 Hz, 0.0006 deg @5498 Hz (nl -100 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=15000 Resonance=0 | worst 0.00003 dB @83 Hz, 0.0001 deg @79 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=15000 Resonance=0.5 | worst 0.00004 dB @83 Hz, 0.0001 deg @79 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=15000 Resonance=0.9 | worst 0.00018 dB @14899 Hz, 0.0008 deg @42741 Hz (nl -100 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=50 Resonance=0 | worst 0.00001 dB @1226 Hz, 0.0001 deg @1566 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @1280 Hz, 0.0002 deg @1544 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=50 Resonance=0.9 | worst 0.00020 dB @50 Hz, 0.0010 deg @62 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0 | worst 0.00004 dB @24337 Hz, 0.0001 deg @21372 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00003 dB @24337 Hz, 0.0001 deg @21683 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | worst 0.00006 dB @987 Hz, 0.0002 deg @23306 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=5000 Resonance=0 | worst 0.00003 dB @42129 Hz, 0.0001 deg @40931 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @42129 Hz, 0.0002 deg @40931 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=5000 Resonance=0.9 | worst 0.00004 dB @4969 Hz, 0.0001 deg @4490 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @42129 Hz, 0.0000 deg @40343 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=15000 Resonance=0.5 | worst 0.00000 dB @42741 Hz, 0.0000 deg @42741 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=15000 Resonance=0.9 | worst 0.00003 dB @15116 Hz, 0.0001 deg @16723 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=50 Resonance=0 | worst 0.00000 dB @149 Hz, 0.0000 deg @1299 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=50 Resonance=0.5 | worst 0.00001 dB @86 Hz, 0.0001 deg @28 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=50 Resonance=0.9 | worst 0.00041 dB @50 Hz, 0.0020 deg @148 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=1000 Resonance=0 | worst 0.00000 dB @31 Hz, 0.0000 deg @34 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.00002 dB @86 Hz, 0.0001 deg @81 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=1000 Resonance=0.9 | worst 0.00013 dB @987 Hz, 0.0006 deg @866 Hz (nl -102 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=5000 Resonance=0 | worst 0.00000 dB @21 Hz, 0.0000 deg @32 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=5000 Resonance=0.5 | worst 0.00002 dB @83 Hz, 0.0001 deg @81 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=5000 Resonance=0.9 | worst 0.00015 dB @5041 Hz, 0.0006 deg @4689 Hz (nl -99 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=15000 Resonance=0 | worst 0.00000 dB @34 Hz, 0.0000 deg @22 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=15000 Resonance=0.5 | worst 0.00002 dB @82 Hz, 0.0001 deg @76 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=15000 Resonance=0.9 | worst 0.00015 dB @14899 Hz, 0.0006 deg @13660 Hz (nl -98 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=50 Resonance=0 | worst 0.00000 dB @145 Hz, 0.0000 deg @905 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=50 Resonance=0.5 | worst 0.00000 dB @48 Hz, 0.0000 deg @110 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=50 Resonance=0.9 | worst 0.00020 dB @50 Hz, 0.0010 deg @62 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=1000 Resonance=0 | worst 0.00000 dB @54 Hz, 0.0000 deg @44 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00000 dB @1093 Hz, 0.0000 deg @148 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=1000 Resonance=0.9 | worst 0.00006 dB @987 Hz, 0.0002 deg @1061 Hz (nl -112 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=5000 Resonance=0 | worst 0.00000 dB @22 Hz, 0.0000 deg @25 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=5000 Resonance=0.5 | worst 0.00000 dB @63 Hz, 0.0000 deg @26 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=5000 Resonance=0.9 | worst 0.00004 dB @4969 Hz, 0.0001 deg @4490 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=15000 Resonance=0 | worst 0.00000 dB @47 Hz, 0.0000 deg @31 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=15000 Resonance=0.5 | worst 0.00001 dB @22 Hz, 0.0001 deg @22 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=15000 Resonance=0.9 | worst 0.00003 dB @15116 Hz, 0.0001 deg @16723 Hz (nl -116 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![howl_flab_response_1](plots/howl_flab_response_1.svg)

data: `data/howl_flab_response_1.csv`

## response#2 (howl.flab:12, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @40 Hz, 0.0001 deg @11994 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00009 dB @91 Hz, 0.0004 deg @76 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00000 dB @10841 Hz, 0.0000 deg @11822 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00003 dB @44 Hz, 0.0002 deg @1030 Hz (nl -114 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00004 dB @12168 Hz, 0.0001 deg @659 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00011 dB @459 Hz, 0.0005 deg @277 Hz (nl -104 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @11994 Hz, 0.0000 deg @10999 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00003 dB @44 Hz, 0.0001 deg @1030 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00002 dB @38 Hz, 0.0000 deg @42 Hz (nl -122 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00009 dB @89 Hz, 0.0004 deg @76 Hz (nl -109 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @76 Hz, 0.0000 deg @34 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00006 dB @64 Hz, 0.0003 deg @53 Hz (nl -112 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00005 dB @5191 Hz, 0.0002 deg @6263 Hz (nl -111 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00010 dB @4759 Hz, 0.0004 deg @76 Hz (nl -103 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00003 dB @4899 Hz, 0.0001 deg @58 Hz (nl -118 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00012 dB @76 Hz, 0.0009 deg @59 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @11822 Hz, 0.0001 deg @11994 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00003 dB @11158 Hz, 0.0001 deg @9117 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00000 dB @10233 Hz, 0.0000 deg @10686 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00001 dB @10087 Hz, 0.0000 deg @11321 Hz (nl -140 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00002 dB @11158 Hz, 0.0002 deg @12168 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00004 dB @11994 Hz, 0.0003 deg @11994 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @11486 Hz, 0.0000 deg @12168 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00001 dB @11994 Hz, 0.0001 deg @12168 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @21371 Hz, 0.0001 deg @21371 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00002 dB @88 Hz, 0.0001 deg @76 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00000 dB @21371 Hz, 0.0000 deg @20172 Hz (nl -149 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00000 dB @1457 Hz, 0.0001 deg @21371 Hz (nl -137 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @21371 Hz, 0.0001 deg @21371 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00002 dB @88 Hz, 0.0001 deg @76 Hz (nl -127 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @32 Hz, 0.0001 deg @57 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00002 dB @62 Hz, 0.0001 deg @48 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00002 dB @13270 Hz, 0.0002 deg @14474 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00010 dB @81 Hz, 0.0004 deg @28 Hz (nl -110 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00000 dB @12892 Hz, 0.0000 deg @12346 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00003 dB @1500 Hz, 0.0002 deg @1226 Hz (nl -113 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00006 dB @546 Hz, 0.0003 deg @1522 Hz (nl -110 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00014 dB @466 Hz, 0.0009 deg @458 Hz (nl -101 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @14266 Hz, 0.0001 deg @14266 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00003 dB @1500 Hz, 0.0002 deg @1226 Hz (nl -115 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00004 dB @42129 Hz, 0.0001 deg @41525 Hz (nl -122 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00010 dB @81 Hz, 0.0004 deg @28 Hz (nl -111 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @39195 Hz, 0.0000 deg @39765 Hz (nl -135 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00004 dB @67 Hz, 0.0002 deg @104 Hz (nl -110 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00005 dB @4758 Hz, 0.0002 deg @6171 Hz (nl -111 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00010 dB @81 Hz, 0.0004 deg @28 Hz (nl -103 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00002 dB @4969 Hz, 0.0001 deg @122 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=0 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00008 dB @4969 Hz, 0.0007 deg @123 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @13463 Hz, 0.0001 deg @14474 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00003 dB @13463 Hz, 0.0002 deg @13080 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @13859 Hz, 0.0000 deg @13463 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00000 dB @12892 Hz, 0.0000 deg @12346 Hz (nl -141 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00003 dB @14266 Hz, 0.0001 deg @13270 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00003 dB @11486 Hz, 0.0002 deg @11653 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @13463 Hz, 0.0000 deg @13270 Hz (nl -144 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=500 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00001 dB @11823 Hz, 0.0001 deg @13660 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @42129 Hz, 0.0001 deg @40931 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=80 HPPeak=0.7 | worst 0.00002 dB @41525 Hz, 0.0001 deg @38079 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @41525 Hz, 0.0001 deg @41525 Hz (nl -150 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.3 HPCutoff=1500 HPPeak=0.7 | worst 0.00001 dB @39765 Hz, 0.0001 deg @42129 Hz (nl -138 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0 | worst 0.00001 dB @42129 Hz, 0.0001 deg @40931 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=80 HPPeak=0.7 | worst 0.00004 dB @41525 Hz, 0.0002 deg @40343 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0 | worst 0.00001 dB @39765 Hz, 0.0001 deg @39765 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Mode=2 Character=1 Cutoff=5000 Resonance=0.8 HPCutoff=1500 HPPeak=0.7 | worst 0.00002 dB @40931 Hz, 0.0003 deg @40343 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![howl_flab_response_2](plots/howl_flab_response_2.svg)

data: `data/howl_flab_response_2.csv`

## response#3 (howl.flab:13, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=200 Resonance=0 | worst 0.00010 dB @6173 Hz, 0.0001 deg @5997 Hz (nl -125 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=200 Resonance=0.8 | worst 0.00012 dB @220 Hz, 0.0006 deg @453 Hz (nl -105 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=2000 Resonance=0 | worst 0.00105 dB @18497 Hz, 0.0001 deg @35 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=2000 Resonance=0.8 | worst 0.00105 dB @18497 Hz, 0.0003 deg @2594 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=9000 Resonance=0 | worst 0.00105 dB @18497 Hz, 0.0001 deg @62 Hz (nl -117 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=9000 Resonance=0.8 | worst 0.00104 dB @18497 Hz, 0.0002 deg @11822 Hz (nl -107 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=200 Resonance=0 | worst 0.00011 dB @6173 Hz, 0.0001 deg @5661 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=200 Resonance=0.8 | worst 0.00010 dB @6173 Hz, 0.0003 deg @6084 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @19039 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @1415 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @18766 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @10533 Hz (nl -132 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @39 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0005 deg @177 Hz (nl -107 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @28 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0002 deg @1635 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @24 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0002 deg @6929 Hz (nl -105 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=200 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @74 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @177 Hz (nl -123 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @26 Hz (nl -146 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0000 deg @1415 Hz (nl -130 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @18497 Hz, 0.0000 deg @27 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @18497 Hz, 0.0001 deg @44 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=200 Resonance=0 | worst 0.00006 dB @2278 Hz, 0.0001 deg @79 Hz (nl -128 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=200 Resonance=0.8 | worst 0.00017 dB @188 Hz, 0.0010 deg @554 Hz (nl -109 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=2000 Resonance=0 | worst 0.00105 dB @36995 Hz, 0.0001 deg @79 Hz (nl -121 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=2000 Resonance=0.8 | worst 0.00107 dB @36995 Hz, 0.0002 deg @1299 Hz (nl -108 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=9000 Resonance=0 | worst 0.00105 dB @36995 Hz, 0.0001 deg @79 Hz (nl -119 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=9000 Resonance=0.8 | worst 0.00104 dB @36995 Hz, 0.0002 deg @11486 Hz (nl -107 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=200 Resonance=0 | worst 0.00006 dB @2379 Hz, 0.0002 deg @5041 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=200 Resonance=0.8 | worst 0.00007 dB @190 Hz, 0.0002 deg @149 Hz (nl -124 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=2000 Resonance=0 | worst 0.00107 dB @36995 Hz, 0.0001 deg @35941 Hz (nl -152 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0001 deg @35426 Hz (nl -134 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @32484 Hz (nl -151 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @12168 Hz (nl -133 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=200 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @149 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0005 deg @161 Hz (nl -109 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @28 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0003 deg @1299 Hz (nl -109 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @26 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0002 deg @6729 Hz (nl -106 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=200 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @21 Hz (nl -148 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=200 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0002 deg @149 Hz (nl -120 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @23 Hz (nl -147 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @1733 Hz (nl -131 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=9000 Resonance=0 | worst 0.00106 dB @36995 Hz, 0.0000 deg @29 Hz (nl -145 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=9000 Resonance=0.8 | worst 0.00106 dB @36995 Hz, 0.0000 deg @21 Hz (nl -129 dB) | <= 0.05 dB, 0.5 deg vs howl:tpt |

![howl_flab_response_3](plots/howl_flab_response_3.svg)

data: `data/howl_flab_response_3.csv`

## response#4 (howl.flab:14, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Cutoff=100 Resonance=0 | worst 0.00334 dB @398 Hz, 0.0062 deg @398 Hz (nl -129 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=100 Resonance=0.5 | worst 0.00374 dB @398 Hz, 0.0039 deg @392 Hz (nl -119 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0 | worst 0.33351 dB @3945 Hz, 0.6174 deg @3945 Hz (nl -119 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.37346 dB @3945 Hz, 0.3910 deg @3945 Hz (nl -115 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=100 Resonance=0 | worst 0.00346 dB @398 Hz, 0.0057 deg @398 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=100 Resonance=0.5 | worst 0.00378 dB @398 Hz, 0.0034 deg @398 Hz (nl -140 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0 | worst 0.34555 dB @3945 Hz, 0.5718 deg @3945 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.37803 dB @3945 Hz, 0.3432 deg @3945 Hz (nl -150 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=100 Resonance=0 | worst 0.00015 dB @398 Hz, 0.0025 deg @398 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=100 Resonance=0.5 | worst 0.00025 dB @398 Hz, 0.0009 deg @188 Hz (nl -127 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=1000 Resonance=0 | worst 0.01532 dB @3945 Hz, 0.2530 deg @3945 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.02463 dB @3945 Hz, 0.0857 deg @1861 Hz (nl -122 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=100 Resonance=0 | worst 0.00011 dB @21 Hz, 0.0029 deg @398 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=100 Resonance=0.5 | worst 0.00022 dB @398 Hz, 0.0009 deg @182 Hz (nl -138 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=1000 Resonance=0 | worst 0.01240 dB @21 Hz, 0.2859 deg @3945 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=48000 Mode=1 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.02161 dB @3945 Hz, 0.0916 deg @1835 Hz (nl -145 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=100 Resonance=0 | worst 0.00085 dB @400 Hz, 0.0016 deg @400 Hz (nl -130 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=100 Resonance=0.5 | worst 0.00095 dB @400 Hz, 0.0010 deg @400 Hz (nl -126 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0 | worst 0.08216 dB @3943 Hz, 0.1532 deg @3943 Hz (nl -122 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.09215 dB @3943 Hz, 0.0974 deg @3943 Hz (nl -117 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=100 Resonance=0 | worst 0.00088 dB @400 Hz, 0.0014 deg @400 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=100 Resonance=0.5 | worst 0.00096 dB @400 Hz, 0.0009 deg @400 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0 | worst 0.08516 dB @3943 Hz, 0.1421 deg @3943 Hz (nl -152 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.09329 dB @3943 Hz, 0.0855 deg @3943 Hz (nl -150 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=100 Resonance=0 | worst 0.00004 dB @400 Hz, 0.0006 deg @400 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=100 Resonance=0.5 | worst 0.00006 dB @400 Hz, 0.0002 deg @164 Hz (nl -137 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=1000 Resonance=0 | worst 0.00383 dB @3943 Hz, 0.0628 deg @3943 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=0 Cutoff=1000 Resonance=0.5 | worst 0.00616 dB @3943 Hz, 0.0214 deg @1862 Hz (nl -123 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=100 Resonance=0 | worst 0.00003 dB @21 Hz, 0.0007 deg @400 Hz (nl -148 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=100 Resonance=0.5 | worst 0.00005 dB @394 Hz, 0.0002 deg @182 Hz (nl -142 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=1000 Resonance=0 | worst 0.00310 dB @21 Hz, 0.0710 deg @3943 Hz (nl -147 dB) | <= 1 dB, 1e+09 deg vs howl:analog |
| PASS | fs=96000 Mode=1 Character=1 Cutoff=1000 Resonance=0.5 | worst 0.00541 dB @3943 Hz, 0.0229 deg @1835 Hz (nl -146 dB) | <= 1 dB, 1e+09 deg vs howl:analog |

![howl_flab_response_4](plots/howl_flab_response_4.svg)

data: `data/howl_flab_response_4.csv`

## cutoff#1 (howl.flab:15, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Resonance=0 Cutoff=50 | -3dB at 26.240 Hz (+0.003 cents) | 26.240 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=0 Resonance=0 Cutoff=1000 | -3dB at 519.456 Hz (+0.002 cents) | 519.456 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=0 Resonance=0 Cutoff=8000 | -3dB at 4447.328 Hz (+0.002 cents) | 4447.322 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Resonance=0 Cutoff=50 | -3dB at 32.374 Hz (-0.000 cents) | 32.374 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Resonance=0 Cutoff=1000 | -3dB at 644.118 Hz (+0.000 cents) | 644.118 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Resonance=0 Cutoff=8000 | -3dB at 5435.590 Hz (+0.000 cents) | 5435.590 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Resonance=0 Cutoff=50 | -3dB at 26.619 Hz (-0.005 cents) | 26.619 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Resonance=0 Cutoff=1000 | -3dB at 519.073 Hz (+0.002 cents) | 519.072 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Resonance=0 Cutoff=8000 | -3dB at 4221.671 Hz (+0.003 cents) | 4221.663 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Resonance=0 Cutoff=50 | -3dB at 32.623 Hz (-0.000 cents) | 32.623 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Resonance=0 Cutoff=1000 | -3dB at 643.731 Hz (-0.000 cents) | 643.731 Hz +/- 5 cents (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Resonance=0 Cutoff=8000 | -3dB at 5218.182 Hz (-0.000 cents) | 5218.182 Hz +/- 5 cents (howl:tpt) |

## slope#1 (howl.flab:16, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Resonance=0 Cutoff=100 | -11.704 dB/oct over 400..1600 Hz | -11.704 +/- 0.3 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Resonance=0 Cutoff=100 | -11.847 dB/oct over 400..1600 Hz | -11.847 +/- 0.3 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Resonance=0 Cutoff=100 | -11.686 dB/oct over 400..1600 Hz | -11.686 +/- 0.3 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Resonance=0 Cutoff=100 | -11.828 dB/oct over 400..1600 Hz | -11.828 +/- 0.3 (howl:tpt) |

## slope#2 (howl.flab:17, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=1 Character=0 Resonance=0 Cutoff=8000 | 5.791 dB/oct over 500..2000 Hz | 5.791 +/- 0.3 (howl:tpt) |
| PASS | fs=48000 Mode=1 Character=1 Resonance=0 Cutoff=8000 | 5.950 dB/oct over 500..2000 Hz | 5.950 +/- 0.3 (howl:tpt) |
| PASS | fs=96000 Mode=1 Character=0 Resonance=0 Cutoff=8000 | 5.740 dB/oct over 500..2000 Hz | 5.740 +/- 0.3 (howl:tpt) |
| PASS | fs=96000 Mode=1 Character=1 Resonance=0 Cutoff=8000 | 5.921 dB/oct over 500..2000 Hz | 5.921 +/- 0.3 (howl:tpt) |

## resonance#1 (howl.flab:18, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.6 | peak 1.666 dB @751.61 Hz Q=0.6435 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 1.666 dB @751.61 Hz Q=0.6435 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | peak 12.700 dB @986.12 Hz Q=4.1780 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 12.700 dB @986.13 Hz Q=4.1781 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.97 | peak 23.102 dB @998.70 Hz Q=14.2844 (-0.002 dB, -0.00 cents, dQ 0.02%) | peak 23.103 dB @998.70 Hz Q=14.2870 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.6 | peak 2.695 dB @824.92 Hz Q=0.7004 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 2.695 dB @824.92 Hz Q=0.7004 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | peak 14.022 dB @989.79 Hz Q=4.9109 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 14.022 dB @989.79 Hz Q=4.9110 (howl:tpt) |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.97 | peak 24.440 dB @999.04 Hz Q=16.6820 (-0.001 dB, -0.00 cents, dQ 0.01%) | peak 24.441 dB @999.04 Hz Q=16.6833 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.6 | peak 1.666 dB @751.26 Hz Q=0.6429 (-0.000 dB, -0.03 cents, dQ 0.00%) | peak 1.666 dB @751.28 Hz Q=0.6430 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | peak 12.700 dB @986.10 Hz Q=4.1695 (-0.000 dB, +0.00 cents, dQ 0.00%) | peak 12.700 dB @986.10 Hz Q=4.1696 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.97 | peak 23.098 dB @998.79 Hz Q=14.2431 (-0.002 dB, -0.00 cents, dQ 0.02%) | peak 23.100 dB @998.79 Hz Q=14.2460 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.6 | peak 2.695 dB @824.67 Hz Q=0.6999 (-0.000 dB, +0.00 cents, dQ 0.00%) | peak 2.695 dB @824.67 Hz Q=0.6999 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | peak 14.022 dB @989.74 Hz Q=4.9011 (-0.000 dB, -0.00 cents, dQ 0.00%) | peak 14.023 dB @989.74 Hz Q=4.9011 (howl:tpt) |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.97 | peak 24.434 dB @999.16 Hz Q=16.6345 (-0.001 dB, -0.00 cents, dQ 0.01%) | peak 24.435 dB @999.16 Hz Q=16.6359 (howl:tpt) |

## dc#1 (howl.flab:19, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | zero input -6000.00 dBFS, multisine -114.33 dBFS | <= -80 dBFS |
| PASS | fs=96000  | zero input -6000.00 dBFS, multisine -122.97 dBFS | <= -80 dBFS |

## stability#1 (howl.flab:20, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 0 non-finite, peak 2.832 | all finite, peak <= 48 |
| PASS | fs=96000  | 0 non-finite, peak 2.518 | all finite, peak <= 48 |

## denormal#1 (howl.flab:21, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## zipper#1 (howl.flab:22, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | sidebands at carrier +/- m*fs/512: -53.4 dB | <= -46 dB |
| PASS | fs=96000  | sidebands at carrier +/- m*fs/512: -59.0 dB | <= -46 dB |

## blocks#1 (howl.flab:23, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f32  | bit-identical across blocks | bit-identical |
| PASS | fs=96000 f64  | bit-identical across blocks | bit-identical |

## precision#1 (howl.flab:24, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | max diff 7.4e-09 (4.58e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000  | max diff 3.73e-09 (3.6e-08 of peak) | <= 2^-23 of peak |

## channels#1 (howl.flab:25, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | stereo equals two mono runs bit for bit | bit-identical |
| PASS | fs=96000  | stereo equals two mono runs bit for bit | bit-identical |

## reload#1 (howl.flab:26, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000  [bad blob] | no trap, finite output | no trap, finite output |
| PASS | fs=96000  [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=96000  [bad blob] | no trap, finite output | no trap, finite output |

## rate_change#1 (howl.flab:27, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | 48k->96k->44.1k | continued vs fresh instance: 48000Hz:+0.000dB 96000Hz:+0.000dB 44100Hz:+0.000dB | within 0.1 dB |

## glide#1 (howl.flab:28, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000  | 63% rise 5.172 ms | 5.000 ms +/- 10% |
| PASS | fs=96000  | 63% rise 5.146 ms | 5.000 ms +/- 10% |

## latency#1 (howl.flab:29, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |
| PASS | fs=96000 Quality=1 Bypass=1 | impulse delay 35 samples, get_latency 35 | agree within 1 sample |

## selfosc#1 (howl.flab:32, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=50 | pitch 49.962 Hz (-1.31 cents), level -11.78 dBFS, steady within 0.015 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=50 onset | Resonance 0.970: -3000.0 dBFS after 4 s; Resonance 1.030: -13.9 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=500 | pitch 499.601 Hz (-1.38 cents), level -11.79 dBFS, steady within 0.000 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=5000 | pitch 4994.971 Hz (-1.74 cents), level -11.81 dBFS, steady within 0.000 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=50 | pitch 49.973 Hz (-0.92 cents), level -7.52 dBFS, steady within 0.015 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=500 | pitch 499.714 Hz (-0.99 cents), level -7.53 dBFS, steady within 0.003 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=5000 | pitch 4996.389 Hz (-1.25 cents), level -7.54 dBFS, steady within 0.000 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=50 | pitch 49.963 Hz (-1.30 cents), level -11.78 dBFS, steady within 0.007 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=50 onset | Resonance 0.970: -3000.0 dBFS after 4 s; Resonance 1.030: -13.9 dBFS | decays below -60 dBFS under onset lo, oscillates above -40 dBFS over hi |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=500 | pitch 499.602 Hz (-1.38 cents), level -11.79 dBFS, steady within 0.010 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=5000 | pitch 4995.732 Hz (-1.48 cents), level -11.80 dBFS, steady within 0.001 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=50 | pitch 49.974 Hz (-0.90 cents), level -7.51 dBFS, steady within 0.014 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=500 | pitch 499.715 Hz (-0.99 cents), level -7.53 dBFS, steady within 0.015 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=5000 | pitch 4996.932 Hz (-1.06 cents), level -7.53 dBFS, steady within 0.001 dB | +/- 25 cents, level -12..-1 dBFS, steady <= 0.5 dB |

## selfosc#2 (howl.flab:33, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=10000 | pitch 9986.751 Hz (-2.30 cents), level -11.89 dBFS, steady within 0.000 dB | +/- 50 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=10000 | pitch 9990.512 Hz (-1.64 cents), level -7.61 dBFS, steady within 0.000 dB | +/- 50 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=10000 | pitch 9989.942 Hz (-1.74 cents), level -11.81 dBFS, steady within 0.000 dB | +/- 50 cents, level -12..-1 dBFS, steady <= 0.5 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=10000 | pitch 9992.777 Hz (-1.25 cents), level -7.54 dBFS, steady within 0.000 dB | +/- 50 cents, level -12..-1 dBFS, steady <= 0.5 dB |

## contrast#1 (howl.flab:34, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Cutoff=4000 Resonance=0.5 Drive=0.5 | a THD (dB) at levels -24..-6: -42.3 -30.8 -20.6 -12.9; b: -122.9 -110.9 -98.9 -86.9 | a rises >= 20 dB and reaches >= -30 dB; b <= -60 dB |
| PASS | fs=96000 Quality=0 Mode=0 Cutoff=4000 Resonance=0.5 Drive=0.5 | a THD (dB) at levels -24..-6: -42.3 -30.8 -20.6 -12.9; b: -122.5 -110.5 -98.6 -86.6 | a rises >= 20 dB and reaches >= -30 dB; b <= -60 dB |

## compress#1 (howl.flab:35, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | peak gain 12.68 dB at -40 dBFS, 4.40 dB at -6 dBFS: falls 8.28 dB | falls at least 3 dB |
| PASS | fs=48000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | peak gain 14.02 dB at -40 dBFS, 10.26 dB at -6 dBFS: falls 3.76 dB | falls at least 3 dB |
| PASS | fs=96000 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 | peak gain 12.68 dB at -40 dBFS, 5.41 dB at -6 dBFS: falls 7.27 dB | falls at least 3 dB |
| PASS | fs=96000 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 | peak gain 14.02 dB at -40 dBFS, 10.12 dB at -6 dBFS: falls 3.90 dB | falls at least 3 dB |

## thd#1 (howl.flab:36, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -177.30 dB; H2=-188.8 H3=-186.0 H4=-188.8 H5=-188.4 | THD in [-1e+09, -60] dB |
| PASS | fs=48000 f=124.5 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -175.35 dB; H2=-184.5 H3=-184.2 H4=-185.5 H5=-187.3 | THD in [-1e+09, -60] dB |
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -175.90 dB; H2=-185.2 H3=-181.8 H4=-185.5 H5=-192.7 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -176.35 dB; H2=-185.2 H3=-186.0 H4=-184.8 H5=-189.9 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -176.65 dB; H2=-190.5 H3=-187.0 H4=-186.6 H5=-185.1 | THD in [-1e+09, -60] dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0 Cutoff=1000 | THD -174.80 dB; H2=-183.8 H3=-179.7 H4=-185.4 H5=-185.2 | THD in [-1e+09, -60] dB |

## thd#2 (howl.flab:37, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Mode=0 Character=0 Drive=0 Resonance=0 Cutoff=1000 | THD -67.19 dB; H2=-187.0 H3=-67.2 H4=-186.6 H5=-133.4 | THD in [-1e+09, -40] dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Mode=0 Character=0 Drive=0 Resonance=0 Cutoff=1000 | THD -67.20 dB; H2=-189.6 H3=-67.2 H4=-186.2 H5=-133.4 | THD in [-1e+09, -40] dB |

## thd#3 (howl.flab:38, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=-24.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -21.31 dB; H2=-187.3 H3=-21.4 H4=-184.6 H5=-41.3 odd/even 157.5 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=-12.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -9.43 dB; H2=-189.3 H3=-10.6 H4=-180.7 H5=-17.0 odd/even 166.9 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -7.52 dB; H2=-174.8 H3=-9.6 H4=-176.3 H5=-14.2 odd/even 163.3 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-24.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -21.32 dB; H2=-181.5 H3=-21.4 H4=-185.1 H5=-41.4 odd/even 155.2 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=-12.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -9.44 dB; H2=-194.6 H3=-10.6 H4=-192.9 H5=-17.0 odd/even 176.7 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -7.52 dB; H2=-198.9 H3=-9.6 H4=-198.5 H5=-14.2 odd/even 183.3 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |

## thd#4 (howl.flab:39, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=124.5 level=0.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -7.52 dB; H2=-174.8 H3=-9.6 H4=-176.3 H5=-14.2 | THD in [-30, -6] dB |
| PASS | fs=96000 f=126.0 level=0.0 Quality=1 Mode=0 Character=0 Drive=1 Resonance=0 Cutoff=1000 | THD -7.52 dB; H2=-198.9 H3=-9.6 H4=-198.5 H5=-14.2 | THD in [-30, -6] dB |

## thd#5 (howl.flab:40, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=499.5 level=0.0 Quality=1 Mode=0 Character=1 Drive=1 Resonance=0.7 Cutoff=1000 | THD -39.09 dB; H2=-193.1 H3=-39.3 H4=-183.4 H5=-52.2 | THD in [-40, 1e+09] dB |
| PASS | fs=96000 f=501.0 level=0.0 Quality=1 Mode=0 Character=1 Drive=1 Resonance=0.7 Cutoff=1000 | THD -39.12 dB; H2=-189.1 H3=-39.4 H4=-187.8 H5=-52.2 | THD in [-40, 1e+09] dB |

## thd#6 (howl.flab:41, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f=499.5 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0.7 Cutoff=1000 | THD -65.58 dB; H2=-186.5 H3=-65.6 H4=-185.7 H5=-121.1 odd/even 111.0 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=499.5 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0.5 Resonance=0.7 Cutoff=1000 | THD -43.52 dB; H2=-180.9 H3=-43.5 H4=-185.4 H5=-76.3 odd/even 133.8 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=48000 f=499.5 level=-12.0 Quality=1 Mode=0 Character=1 Drive=1 Resonance=0.7 Cutoff=1000 | THD -33.17 dB; H2=-180.9 H3=-33.2 H4=-184.5 H5=-51.3 odd/even 143.0 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=501.0 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0 Resonance=0.7 Cutoff=1000 | THD -65.54 dB; H2=-181.3 H3=-65.5 H4=-183.8 H5=-121.0 odd/even 111.9 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=501.0 level=-12.0 Quality=1 Mode=0 Character=1 Drive=0.5 Resonance=0.7 Cutoff=1000 | THD -43.49 dB; H2=-181.6 H3=-43.5 H4=-188.0 H5=-76.3 odd/even 135.5 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |
| PASS | fs=96000 f=501.0 level=-12.0 Quality=1 Mode=0 Character=1 Drive=1 Resonance=0.7 Cutoff=1000 | THD -33.18 dB; H2=-181.5 H3=-33.2 H4=-184.2 H5=-51.3 odd/even 143.4 dB | THD in [-1e+09, 1e+09] dB and non-decreasing with level and odd/even >= 30 dB |

## alias#1 (howl.flab:43, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -17.2 dB below the total | printed only |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -32.2 dB below the total | <= -30 dB |
| PASS | fs=96000 Quality=0 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -25.5 dB below the total | printed only |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | alias energy -54.0 dB below the total | <= -30 dB |

## nlref#1 (howl.flab:46, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=0 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -17.2 dB (reference -17.7); peak 0.201 (reference 0.201, +0.0%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -5.7 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=0 Mode=0 Character=1 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -59.4 dB (reference -73.7); peak 3.987 (reference 3.975, +0.3%); fundamental 11.91 dB (reference 11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -32.2 dB (reference -32.6); peak 0.229 (reference 0.229, -0.1%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -20.6 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -93.1 dB (reference -123.3); peak 3.979 (reference 3.975, +0.1%); fundamental 11.87 dB (reference 11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=0 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -25.5 dB (reference -25.7); peak 0.201 (reference 0.201, +0.0%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -13.7 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=0 Mode=0 Character=1 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -92.9 dB (reference -102.4); peak 3.980 (reference 3.975, +0.1%); fundamental 11.87 dB (reference 11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -54.0 dB (reference -53.5); peak 0.223 (reference 0.223, -0.1%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -41.5 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=6000 Resonance=0.7 Drive=1 | non-harmonic -139.4 dB (reference -134.8); peak 3.977 (reference 3.975, +0.0%); fundamental 11.86 dB (reference 11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#2 (howl.flab:47, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -77.6 dB (reference -77.4); peak 0.201 (reference 0.201, -0.0%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -151.7 dB (reference -251.1); peak 4.220 (reference 4.220, +0.0%); fundamental 12.20 dB (reference 12.20) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=0 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -124.0 dB (reference -123.6); peak 0.201 (reference 0.201, -0.0%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=0 Character=1 Cutoff=1000 Resonance=0.9 Drive=1 | non-harmonic -152.2 dB (reference -282.2); peak 4.220 (reference 4.220, -0.0%); fundamental 12.20 dB (reference 12.20) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#3 (howl.flab:48, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -59.1 dB (reference -59.2); peak 2.233 (reference 2.235, -0.1%); fundamental 2.99 dB (reference 3.00) | non-harmonic <= -47.2 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -141.0 dB (reference -148.0); peak 0.987 (reference 0.989, -0.1%); fundamental 0.12 dB (reference 0.13) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=1 Character=0 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -84.8 dB (reference -85.1); peak 2.263 (reference 2.264, -0.0%); fundamental 3.02 dB (reference 3.03) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=1 Character=1 Cutoff=2000 Resonance=0.5 Drive=1 | non-harmonic -142.2 dB (reference -187.2); peak 0.991 (reference 0.991, -0.0%); fundamental 0.15 dB (reference 0.16) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nlref#4 (howl.flab:49, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Mode=2 Character=0 Cutoff=3000 Resonance=0.5 HPCutoff=300 HPPeak=0.5 Drive=1 | non-harmonic -46.1 dB (reference -46.1); peak 0.222 (reference 0.222, -0.1%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -34.1 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=48000 Quality=1 Mode=2 Character=1 Cutoff=3000 Resonance=0.5 HPCutoff=300 HPPeak=0.5 Drive=1 | non-harmonic -135.9 dB (reference -131.4); peak 4.062 (reference 4.061, +0.0%); fundamental 11.96 dB (reference 11.96) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=2 Character=0 Cutoff=3000 Resonance=0.5 HPCutoff=300 HPPeak=0.5 Drive=1 | non-harmonic -57.4 dB (reference -57.3); peak 0.203 (reference 0.203, -0.1%); fundamental -11.85 dB (reference -11.85) | non-harmonic <= -45.3 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |
| PASS | fs=96000 Quality=1 Mode=2 Character=1 Cutoff=3000 Resonance=0.5 HPCutoff=300 HPPeak=0.5 Drive=1 | non-harmonic -152.2 dB (reference -183.8); peak 4.062 (reference 4.062, +0.0%); fundamental 11.96 dB (reference 11.96) | non-harmonic <= -50.0 dB (max of reference + 12 and -50), peak within 15%, fundamental within 1 dB |

## nonfinite#1 (howl.flab:50, expected PASS)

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

## dc#2 (howl.flab:53, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | zero input -6000.00 dBFS, multisine -114.33 dBFS | <= -80 dBFS |
| PASS | fs=96000 Quality=1 | zero input -6000.00 dBFS, multisine -122.97 dBFS | <= -80 dBFS |

## denormal#2 (howl.flab:54, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |
| PASS | fs=96000 Quality=1 Cutoff=20 Resonance=0.5 | 0 subnormal output samples in the last 3.0 s | 0 (FTZ off) |

## blocks#2 (howl.flab:55, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 f32 Quality=1 | bit-identical across blocks | bit-identical |
| PASS | fs=48000 f64 Quality=1 | bit-identical across blocks | bit-identical |

## precision#2 (howl.flab:56, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | max diff 7.39e-09 (4.58e-08 of peak) | <= 2^-23 of peak |
| PASS | fs=96000 Quality=1 | max diff 3.73e-09 (3.6e-08 of peak) | <= 2^-23 of peak |

## channels#2 (howl.flab:57, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 | stereo equals two mono runs bit for bit | bit-identical |

## reload#2 (howl.flab:58, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Quality=1 [migrate] | bit-identical to the uninterrupted run | bit-identical |
| PASS | fs=48000 Quality=1 [bad blob] | no trap, finite output | no trap, finite output |

## stability#2 (howl.flab:60, expected PASS)

| | point | measured | target |
|---|---|---|---|
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=0 | 0 non-finite, peak 5.822 | all finite, peak <= 48 |
| PASS | fs=48000 Resonance=1.1 Drive=1 Quality=1 | 0 non-finite, peak 5.198 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=0 | 0 non-finite, peak 4.441 | all finite, peak <= 48 |
| PASS | fs=96000 Resonance=1.1 Drive=1 Quality=1 | 0 non-finite, peak 4.290 | all finite, peak <= 48 |

