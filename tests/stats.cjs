'use strict';
const assert=require('node:assert/strict'), B=require('../tools/bench/stats.js');
assert.equal(B.quantile([],0.95),null);
assert.equal(B.median([1,3,2,4]),2.5);
assert.equal(B.median([14,20,12]),14);
assert.equal(B.median([14,null]),null);
const base={kind:'corsairlink-lan',schema:1,method:'http-pulse-1',simulation:true,id:'1111111111111111',
 profile:'balanced',channel:149,mode:'mixed',rate:4,
 idle:{elapsed:6000,probes:Array.from({length:120},(_,k)=>[1,k===10?240:4])},
 load:{elapsed:20000,probes:Array.from({length:400},(_,i)=>[2,i+1]),uploads:Array.from({length:200},()=>[4,8])}
};
for(const rate of [3,4,8]){
 const s=B.summarize({...base,rate});
 assert.equal(s.bytes,rate*2500000);assert.equal(s.mbps,rate);assert(s.suitable);
 assert.equal(s.idle.p99,4);assert.equal(s.idle.max,240);
 assert.equal(s.load.p50,200);assert.equal(s.load.p95,380);assert.equal(s.load.p99,396);
 assert.equal(s.load.max,400);assert.equal(s.load.over50,350);assert.equal(s.load.over100,300);
 assert.equal(s.load.over200,200);assert.equal(s.load.fromScheduleP95,382);
 assert.equal(s.delta,376);assert.equal(B.payload(rate,0),B.payload(rate,1)*3.5)
}
console.log('PASS sampled percentiles and 3/4/8 Mbps pulse accounting');
const clone=()=>JSON.parse(JSON.stringify(base));
for(const key of ['timerSkipped','busy','timeouts','errors']){
 const code=-1-['timerSkipped','busy','timeouts','errors'].indexOf(key);
 const r=clone();r.load.probes[120][1]=code;r.load.uploads[0][1]=code;
 const s=B.summarize(r);assert.equal(s.load[key],1);assert.equal(s.uploads[key],1);
 assert.equal(s.bytes,9860000);assert.equal(s.load.ok,399);
 assert(!s.suitable)
}
const none=clone();none.load.probes.fill([99,-2]);
const s=B.summarize(none);assert.equal(s.load.p95,null);assert.equal(s.delta,null);assert(!s.suitable);
for(const key of ['idle','load']){
 const r=clone();r[key].probes.fill([20,3]);assert(!B.summarize(r).suitable)
}
const slow=clone();slow.load.elapsed=25000;assert(!B.summarize(slow).suitable);
const partial=clone();partial.load.uploads.pop();assert(!B.validate(partial));
const odd=clone();odd.load.probes[11]=[0,-5];assert(!B.validate(odd));
const out=clone();out.profile='other';assert(!B.validate(out));out.mode='external';assert(B.validate(out));
console.log('PASS incomplete, under-load, busy, timer-late, timeout and malformed report handling')

for (const rate of [3,4,8]) {
 for(const method of ['http-steady-1','http-pair-1','http-pair-2','http-pulse-1']){
  const s=B.summarize({...base,method,rate});
  assert.equal(s.bytes,rate*2500000);assert.equal(s.mbps,rate);
  if(method.startsWith('http-pair-')){
   assert.equal(s.control.scheduled,20);assert.equal(s.firstSecond.scheduled,200);assert.equal(s.pairSecond.scheduled,200);
   assert.equal(B.payload(rate,10,method),35000*rate);assert.equal(B.payload(rate,12,method),35000*rate);
   assert.equal(B.payload(rate,11,method),10000*rate)
  }
 }
}
console.log('PASS matched payload totals, paired-burst timing, sub-windows, reverse probes')

assert(B.widthLabel(base).includes('未记录'));
for(const [mode,width] of [['mixed',20],['ac',20],['legacy',20],['ht40',40]]){
 const r={...base,schema:2,mode,width};
 const pace={...r,profile:'pace'};assert(B.validate(pace));assert(B.label(pace).includes('低延迟'));
 const sprint={...r,profile:'sprint'};assert(B.validate(sprint));assert(B.label(sprint).includes('冲刺'));
 assert(B.validate(r));assert(B.label(r).includes(width+' MHz'));
 for(const bad of [width===20?40:20,undefined,null,false,0,80,String(width)])assert(!B.validate({...r,width:bad}));
 assert(!B.validate({...r,schema:1}))
}
for(const width of [0,20,40,80,160])assert(B.validate({...base,schema:2,mode:'external',profile:'ax3000',width}));
assert(!B.validate({...base,schema:2,mode:'external',profile:'ax3000',channel:165,width:80}));
assert(!B.validate({...base,mode:'ht40'}));
assert(!B.validate({...base,mode:'ac'}));
console.log('PASS old unknown bandwidth, v2 width + mode validation, external-router tags')
