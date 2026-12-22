'use strict';
// Deterministic fake time + DOM. Exercises the actual page, embedded stats.js,
// client-side scheduler and POST bodies without network, ports or a real board.
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const assert=require('node:assert/strict'),{webcrypto}=require('node:crypto');
const root=path.join(__dirname,'../tools/bench');
const load=name=>fs.readFileSync(path.join(root,name),'utf8');
const html=load('sweep.html'),Bench=require(path.join(root,'stats.js'));
assert.equal(html.split('/*@STATS*/').length,2);
const script=new vm.Script(html.split('<script>')[1].split('</script>')[0]
 .replace('/*@STATS*/',load('stats.js')).replace('/*@LOCAL*/false','true'));
const storage=()=>{const m=new Map();return {
 getItem:k=>m.get(k)||null,setItem:(k,v)=>m.set(k,v),removeItem:k=>m.delete(k)
}};
function task(i,plan){
 const mode=plan==='current'?'ac':['mixed','legacy','ht40'][Math.floor(i/(plan==='diagnose'?2:3))%3];
 return {id:(i+1).toString(16).padStart(16,'0'),profile:plan==='current'?'pace':plan==='full'?['balanced','stock','burst'][Math.floor(i/9)]:'balanced',
  mode,width:mode==='ht40'?40:20,method:plan==='diagnose'&&i%2===0?'http-steady-1':'http-pair-2',channel:149,rate:4}
}
function fake(){
 const s={phase:'idle',completed:0,total:0,verified:0,plan:null,job:null,last:null,restored:null,message:'同步'};
 const calls=[],saved=new Map(),events=[],attempts=[],faults={};
 let client=null,stopped=false;
 const reply=(text,status=200)=>({status,ok:status===200,text:async()=>text});
 return {s,calls,saved,events,attempts,faults,sessionStorage:storage(),localStorage:storage(),async fetch(url,req){
  assert.equal(req.method,'POST');assert.equal(req.headers['X-CL-Lab'],'pulse');assert(!('Origin'in req.headers));
  if(url==='pulse'||url==='load'){
   const n=req.body.byteLength;
   assert(url==='pulse'?n===1:[32000,40000,140000,50000].includes(n));
   events.push([url,n]);
   if(faults.interrupt>0){faults.interrupt--;throw Error('offline')}
   return reply(String(n))
  }
  assert(['control','result'].includes(url));
  const j=JSON.parse(req.body),op=url==='result'?'result':j.op;
  assert.match(j.client,/^[0-9a-f]{16}$/);
  if(!client)client=j.client;assert.equal(j.client,client);
  calls.push(op);
  if(faults.offline>0){faults.offline--;throw Error('offline')}
  if(faults.http){const n=faults.http;faults.http=null;return reply('',n)}
  if(faults.busy)return reply(JSON.stringify({...s,phase:'busy'}));
  if(op==='start'){
   assert(['idle','stopped','done','error'].includes(s.phase));
   s.plan=j.plan;s.total={quick:9,current:3,diagnose:6,full:27}[s.plan];
   s.completed=s.verified=0;s.phase='waiting';stopped=false;s.restored=s.last=null;
   if(faults.startLost){faults.startLost=false;throw Error('lost start response')}
  }else if(op==='stop'){
   stopped=true;s.phase='restoring';s.job=null
  }else if(op==='status'){
   if(s.phase==='waiting')s.phase='ready';
   else if(s.phase==='ready'){s.phase='measuring';s.job=task(s.completed,s.plan)}
   else if(s.phase==='restoring'){s.phase=stopped?'stopped':'done';s.restored=true}
  }else if(op==='retry'){
   assert.equal(j.id,s.job.id);s.job=null;s.phase='waiting'
  }else{
   assert.equal(op,'result');const d=j.data;attempts.push(req.body);
   assert(d.simulation&&d.schema===2&&Bench.validate(d));
   if(!saved.has(d.id)){
    assert.equal(s.phase,'measuring');for(const [k,v] of Object.entries(s.job))assert.equal(d[k],v);
    const metrics=Bench.summarize(d);assert.equal(metrics.bytes,10000000);
    saved.set(d.id,d);s.completed++;s.verified++;
    s.last={verified:true,p95:metrics.load.p95,over100:0,missing:0};
    s.job=null;s.phase=s.completed===s.total?'restoring':'waiting';
    if(faults.drop){faults.drop=false;throw Error('lost ack')}
   }
  }
  if(faults.bad&&s.job)return reply(JSON.stringify({...s,job:{...s.job,width:80}}));
  return reply(JSON.stringify(s))
 }}
}
function page(server){
 let now=1000,seq=0,fatal;
 const q=new Map(),nodes={},listeners={};
 const element=()=>({hidden:true,classList:{toggle(){}},style:{},dataset:{},value:'',textContent:'',children:[],
   append(){},prepend(a){this.children.unshift(a)},replaceChildren(){this.children=[]},
   get firstChild(){return this.children[0]},get lastChild(){return {remove:()=>this.children.pop()}}});
 for(const m of html.matchAll(/id="([^"]+)"/g))nodes[m[1]]=element();
 nodes.plan.value='quick';
 const listen=(k,fn)=>listeners[k]=fn;
 const document={hidden:false,addEventListener:listen,getElementById:k=>nodes[k],createElement:element};
 const set=(fn,ms=0,repeat=0)=>{q.set(++seq,{fn,at:now+ms,repeat});return seq};
 script.runInNewContext({crypto:webcrypto,location:{pathname:'/simulated/'},Date:{now:()=>now},
  sessionStorage:server.sessionStorage,localStorage:server.localStorage,performance:{now:()=>now},
  window:{addEventListener:listen},document,AbortController,
  setTimeout:set,setInterval:(fn,ms)=>set(fn,ms,ms),clearTimeout:id=>q.delete(id),
  fetch:async(...args)=>{try{return await server.fetch(...args)}catch(e){if(e.code==='ERR_ASSERTION')fatal=e;throw e}}
 });
 async function tick(){
  const [id,item]=[...q].sort((a,b)=>a[1].at-b[1].at)[0];q.delete(id);now=item.at;
  if(item.repeat)set(item.fn,item.repeat,item.repeat);
  item.fn();await new Promise(resolve=>setImmediate(resolve));if(fatal)throw fatal
 }
 async function until(done,n=24000){
  while(!done()&&--n)await tick();
  assert(n,'timeout: '+[nodes.status.textContent,nodes.message.textContent,nodes.err.textContent,server.calls.slice(-5)].join(' / '))
 }
 return {nodes,tick,until,start(plan='quick'){assert(!nodes.config.hidden);nodes.plan.value=plan;nodes.start.onclick()},
  hide(hidden){document.hidden=hidden;listeners.visibilitychange()},emit:name=>listeners[name]()}
}
function checkReport(){
 const body=load('compare.html').split('<script>')[1].split('</script>')[0].replace('/*@STATS*/',load('stats.js'));
 const rendered=[];
 const elem=()=>({appendChild(node){if(node.textContent)rendered.push(node.textContent)},addEventListener(){}});
 const ctx={document:{getElementById:elem,createElement:elem}};
 new vm.Script(body).runInNewContext(ctx);
 const ap={schema:3,kind:'corsairlink-ap',shared:true,simulation:true,profile:'realtime',channel:149,
  boot:3,up:62000,ap:412,dhcp:420,two:4000,paired:4600,drops:0,markers:0,minHeap:42000,maxLag:3,events:[],points:[]};
 const clip={at:28000,why:'retry',id:0,value:1,before:6,after:4,errors:0,peer:1,weak:-55,heap:48,late:1,complete:true};
 const tx={pre:{retry:3,ms:12000},post:{retry:2,ms:8000},partial:true};
 const clips=[{...clip,tx},{...clip,why:'heap'},{...clip,why:'txerr'}];
 const trip={trip:2,up:60000,channel:149,profile:'turbo',width:40,secondary:153,legacy:true,ht40:true,markers:0,drops:0,clips};
 const full={...ap,legacy:true,ht40:false,width:20,secondary:0,clips,history:[trip]};
 assert(ctx.checkAP(full)&&ctx.checkAP({...ap,profile:'turbo',clips:[{...clip,why:'mark'}]}));
 for(const invalid of [{clips:[{...clip,why:'other'}]},{profile:'other'},{history:[{...trip,width:80}]}]){
  assert(!ctx.checkAP({...full,...invalid}))
 }
 assert.equal(ctx.txLabel({pre:{ms:123,retry:-1},post:{ms:0,retry:23}}),'');
 const ac={...full,profile:'sprint',legacy:false,ac:true,protocols:52};
 assert(ctx.checkAP(ac));assert(!ctx.checkAP({...ac,ac:1}));
 assert(!ctx.checkAP({...ac,legacy:true}));
 assert(!ctx.checkAP({...ac,ht40:true}));
 assert(ctx.radioLabel(ac).includes('AC')&&!ctx.radioLabel(ac).includes('混合'));
 const pace={...ac,profile:'pace'};assert(ctx.checkAP(pace));ctx.drawAP(pace);
 ctx.drawAP(ac);
 ctx.drawAP(full);
 for(const label of ['AC a/n/ac','低延迟','冲刺','实时','极速','回读 40 MHz','副信道 153','重试增量 3','重试增量 2','部分采样','发送异常','内存压力']){
  assert(rendered.some(s=>String(s).includes(label)),label)
 }
 console.log('PASS board comparison of pace, sprint, previous and realtime reports, radio history, retry/error/heap clips and partial deltas')
}
async function main(){
 checkReport();
 for(const [plan,n] of Object.entries({quick:9,diagnose:6,current:3,full:27})){
  const f=fake(),p=page(f);await p.tick();assert.deepEqual(f.calls,['status']);
  p.start(plan);p.nodes.start.onclick();await p.until(()=>f.s.phase==='done');
  assert.equal(f.calls.filter(x=>x==='start').length,1);assert.equal(f.saved.size,n);
  if(plan==='current')assert([...f.saved.values()].every(x=>x.profile==='pace'&&x.mode==='ac'&&x.width===20));
  assert.equal(p.nodes.count.textContent,n+' / '+n);assert(!p.nodes.finish.hidden&&p.nodes.stop.hidden);
  assert.equal(f.events.filter(x=>x[0]==='pulse').length,521*n);
  assert.equal(f.events.filter(x=>x[1]===140000).length,20*(plan==='diagnose'?3:n));
  assert.equal(f.events.filter(x=>x[1]===50000).length,200*(plan==='diagnose'?3:0));
  console.log('PASS',plan,n,'automatic jobs including 6+20s waves, equal-size probes and restore')
 }
 {
  const f=fake(),p=page(f);await p.tick();
  f.faults.startLost=true;p.start('current');await p.tick();
  f.faults.offline=16;await p.until(()=>p.nodes.err.textContent.includes('扫码'));
  await p.until(()=>f.events.length>10);p.hide(true);await p.tick();
  assert(!f.saved.size);p.hide(false);await p.until(()=>f.calls.includes('retry'));
  await p.until(()=>f.events.length>32);p.nodes.stop.onclick();await p.until(()=>f.s.phase==='stopped');
  assert.equal(f.calls.filter(x=>x==='start').length,1);assert(!f.saved.size);
  console.log('PASS start ack lost, long disconnected hint, hidden/foreground retry and stop without partial results')
 }
 {
  const f=fake(),p=page(f);await p.tick();p.start('current');
  f.faults.drop=true;
  await p.until(()=>f.attempts.length===1);
  assert.equal(f.saved.size,1);
  const duplicate=page(f);await duplicate.tick();assert(duplicate.nodes.status.textContent.includes('其他页面'));
  p.emit('pagehide');const reloaded=page(f);
  await reloaded.until(()=>f.s.phase==='done');
  assert.equal(f.saved.size,3);assert.equal(f.attempts.length,4);assert.equal(f.attempts[0],f.attempts[1]);
  console.log('PASS duplicated tab blocked and completed result replayed unchanged after reload')
 }
 {
  const f=fake(),p=page(f);await p.tick();p.start('current');
  await p.until(()=>f.events.length>10);f.faults.http=503;
  await p.until(()=>f.calls.filter(x=>x==='result').length===2);
  assert.equal(f.saved.size,1);assert(p.nodes.resume.hidden);
  await p.until(()=>f.events.length>750);f.faults.http=400;
  await p.until(()=>!p.nodes.resume.hidden);assert(p.nodes.err.textContent.includes('400'));
  assert.equal(f.saved.size,1);
  // During a long disconnect the server may have closed the job already.
  f.s.phase='error';f.s.job=null;f.s.restored=false;
  p.nodes.resume.onclick();await p.until(()=>!p.nodes.finish.hidden);
  assert.equal(f.saved.size,1);assert(p.nodes.finish.textContent.includes('尚未确认'));
  console.log('PASS 503 retries result; 400 explicit pause and stale job recovery, no invented restore')
 }
 {
  const f=fake(),p=page(f);f.faults.busy=true;await p.tick();assert(p.nodes.config.hidden&&p.nodes.stop.hidden);
  f.faults.busy=false;f.faults.http=403;await p.until(()=>!p.nodes.resume.hidden);
  assert(p.nodes.err.textContent.includes('403'));p.nodes.resume.onclick();await p.until(()=>!p.nodes.config.hidden);
  f.faults.bad=true;p.start();await p.until(()=>!p.nodes.resume.hidden);
  assert.equal(f.events.length,0);assert.equal(f.saved.size,0);
  f.faults.bad=false;p.nodes.resume.onclick();await p.until(()=>f.events.length>24);
  f.faults.interrupt=6;await p.until(()=>f.calls.includes('retry'));assert(!f.saved.size);
  console.log('PASS busy, HTTP 403, malformed width and interrupted round cannot become a result')
 }
}
main().catch(e=>{console.error(e);process.exitCode=1});
