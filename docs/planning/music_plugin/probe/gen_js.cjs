const fs=require('fs'),vm=require('vm');const src=fs.readFileSync(process.argv[2],'utf8');const w={EP:{}};vm.runInNewContext(src,{window:w,Math,RangeError,Error,isFinite});const M=w.EP.Music;
const bars=[1,2,4,8];let x=12345;const r=n=>{x=(x*1103515245+12345)&0x7fffffff;return (x>>8)%n;};
const G=[[0,5,6,4,1,10,0,1],[0,0,0,1,42,5,1,1],[0,9,7,8,777,10,1,0],[0,2,3,2,123456,16,0,0],[1,4,2,4,777,7,1,0],[1,9,5,8,31337,7,1,1],[1,1,1,1,9,16,0,1],[1,11,4,2,2024,7,1,0],[2,7,4,4,5,6,1,1],[2,0,0,8,64,6,1,1],[2,6,6,2,999999,5,0,1],[2,3,5,1,0,6,1,0],[3,2,1,4,11,10,1,1],[3,9,5,8,808,10,0,1],[3,8,7,2,3,10,1,0],[3,4,2,1,65535,10,0,0],
[0,5,6,4,1,10,0,1],[3,2,1,4,1,10,1,1],[2,7,4,4,1,6,1,1],[1,4,2,4,1,7,1,0],[3,9,5,8,1,9,0,1],[2,0,0,8,1,7,1,1]];
const N=+process.argv[3];const out=[];
for(let i=0;i<N;i++){let p;if(i<G.length){const g=G[i];p={mood:g[0],key:g[1],mode:g[2],bars:g[3],seed:g[4],tps:g[5],drums:!!g[6],arp:!!g[7],rolls:[0,0,0,0,0]};}
else p={mood:r(4),key:r(12),mode:r(8),bars:bars[r(4)],seed:r(1000000),tps:5+r(12),drums:!!r(2),arp:!!r(2),rolls:[r(1000),r(1000),r(1000),r(1000),r(1000)]};
const raw=M.generate(Object.assign({fit:false},p)),t=M.generate(p);
out.push([p.mood,p.mode,p.bars,p.seed,...p.rolls,+p.drums,+p.arp,p.tps].join(' ')+' '+[t.lead,t.bass,t.arp,t.drums,t.chords,raw.arp===t.arp&&raw.drums===t.drums?'0':'1'].join(' '));}
fs.writeFileSync('expect.txt',out.join('\n')+'\n');
