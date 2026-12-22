'use strict';
const Bench = (() => {
 const titles = {balanced:'C5 · 均衡',stock:'C5 · 基准',burst:'C5 · 大缓冲',turbo:'C5 · 极速',realtime:'C5 · 实时',sprint:'C5 · 冲刺',pace:'C5 · 低延迟',ax3000:'GL.iNet AX3000',other:'其他热点'};
 const channels = [0,36,40,44,48,149,153,157,161,165];
 const modes = {mixed:'混合',ac:'AC a/n/ac',legacy:'兼容 a/n',ht40:'高吞吐 a/n HT40',external:'外部'};
 const c5Widths={mixed:20,ac:20,legacy:20,ht40:40};
 const externalWidths=[0,20,40,80,160];
 const widthLabel=r=>r.width?r.width+' MHz':'带宽未记录';
 const rateOK = n => [3,4,8].includes(n);
 const paired=(i)=>i%20===10||i%20===12;
 const patterns={'http-pulse-1':'周期突发','http-pair-1':'双击突发','http-pair-2':'双击突发 · 等长探测','http-steady-1':'均匀负载'};
 const payload = (mbps,i,method) => mbps*(method==='http-steady-1'?12500:
   (['http-pair-1','http-pair-2'].includes(method)?paired(i):i%10===0)?35000:10000);
 const round = (n,places=1) => Number(n.toFixed(places));
 function count(a,fn){return a.reduce((n,x)=>n+Number(fn(x)),0)}
 function quantile(arr,p){
  if(!arr.length)return null;
  const a=[...arr].sort((x,y)=>x-y);
  return a[Math.ceil(a.length*p)-1]
 }
 function median(arr){
  if(!arr.length||arr.some(x=>!Number.isFinite(x)))return null;
  const a=[...arr].sort((x,y)=>x-y),i=Math.floor(a.length/2);
  return a.length%2?a[i]:round((a[i]+a[i-1])/2,2)
 }
 function samples(a){
  const ok=a.filter(x=>x[1]>=0),rtt=ok.map(x=>x[1]),late=a.map(x=>x[0]);
  return {scheduled:a.length,ok:rtt.length,missing:a.length-rtt.length,
   timerSkipped:count(a,x=>x[1]===-1),busy:count(a,x=>x[1]===-2),
   timeouts:count(a,x=>x[1]===-3),errors:count(a,x=>x[1]===-4),
   p50:quantile(rtt,.50),p95:quantile(rtt,.95),p99:quantile(rtt,.99),max:quantile(rtt,1),
   over50:count(rtt,x=>x>50),over100:count(rtt,x=>x>100),over200:count(rtt,x=>x>200),
   lateP95:quantile(late,.95),lateMax:quantile(late,1),
   fromScheduleP95:quantile(ok.map(x=>round(x[0]+x[1])),.95)}
 }
 function validate(r){
  const num=(v,max)=>Number.isFinite(v)&&v>=0&&v<=max;
  const rows=(a,n)=>Array.isArray(a)&&a.length===n&&a.every(x=>Array.isArray(x)&&x.length===2&&
    num(x[0],120000)&&(num(x[1],120000)||[-1,-2,-3,-4].includes(x[1])));
  const has=(o,k)=>typeof k==='string'&&Object.prototype.hasOwnProperty.call(o,k);
  const external=r&&['ax3000','other'].includes(r.profile);
  if(!r||!has(modes,r.mode))return false;
  if(r.schema===1){
   // Legacy tests cannot prove either channel width. Keep them separate.
   if('width' in r||r.mode==='ht40'||r.mode==='ac')return false;
  }else if(r.schema===2){
   if(external){
    if(!externalWidths.includes(r.width)||(r.channel===165&&r.width>20))return false;
   }else if(!has(c5Widths,r.mode)||r.width!==c5Widths[r.mode])return false;
  }else return false;
  return !!(r.kind==='corsairlink-lan'&&has(patterns,r.method)&&typeof r.simulation==='boolean'&&
    typeof r.id==='string'&&/^[0-9a-f]{16}$/.test(r.id)&&has(titles,r.profile)&&channels.includes(r.channel)&&
    external===(r.mode==='external')&&(external||[149,153,157,161].includes(r.channel))&&
    rateOK(r.rate)&&r.idle&&r.load&&rows(r.idle.probes,120)&&rows(r.load.probes,400)&&rows(r.load.uploads,200)&&
    num(r.idle.elapsed,120000)&&r.idle.elapsed>=6000&&num(r.load.elapsed,120000)&&r.load.elapsed>=20000)
 }
 function summarize(r){
  if(!validate(r))throw Error('报告不是完整的双端测试数据。');
  const idle=samples(r.idle.probes),load=samples(r.load.probes),uploads=samples(r.load.uploads);
  const bytes=r.load.uploads.reduce((n,x,i)=>n+(x[1]>=0?payload(r.rate,i,r.method):0),0);
  const mbps=round(bytes*8/r.load.elapsed/1000,3);
  const delta=load.p95===null||idle.p95===null?null:round(load.p95-idle.p95);
  const windows=!['http-pair-1','http-pair-2'].includes(r.method)?{}:{
    firstSecond:samples(r.load.probes.filter((x,i)=>i%40<20)),
    pairSecond:samples(r.load.probes.filter((x,i)=>i%40>=20)),
    control:samples(r.load.probes.filter((x,i)=>i%40===20||i%40===24))};
  return {idle,load,uploads,bytes,mbps,delta,...windows,
    suitable:idle.missing===0&&load.missing===0&&uploads.missing===0&&
     mbps>=r.rate*.98&&idle.lateP95<20&&load.lateP95<20&&uploads.lateP95<20}
 }
 const label=r=>patterns[r.method]+' · '+titles[r.profile]+' · '+(r.channel?'CH '+r.channel:'信道未记')+' · '+modes[r.mode]+' · '+widthLabel(r)+' · '+r.rate+' Mbps';
 const fmt=n=>Number.isFinite(n)?n.toFixed(1):'—';
 return {paired,patterns,titles,channels,modes,c5Widths,externalWidths,widthLabel,payload,round,median,quantile,samples,validate,summarize,label,fmt}
})();
if(typeof module!=='undefined')module.exports=Bench;
