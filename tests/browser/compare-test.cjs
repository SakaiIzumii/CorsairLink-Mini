const fs=require('node:fs'), path=require('node:path'), {pathToFileURL}=require('node:url'), assert=require('node:assert/strict'), pw=require('playwright');
const browserName=process.argv[2]||'chromium', t=browserName==='chromium'?'ch':'wk';
const url=pathToFileURL(path.resolve('served/compare.html')).href;
const report=JSON.parse(fs.readFileSync(t+'-lan-result.json'));
const ap=JSON.parse(fs.readFileSync('checks/shared.json'));
const raw=JSON.parse(fs.readFileSync('checks/state.json'));
const f=(report,i)=>({name:'local'+i+'.json',mimeType:'application/json',buffer:Buffer.from(JSON.stringify(report))});
(async()=>{
 const b=await pw[browserName].launch({headless:true,...(t==='ch'?{...(process.env.CL_BROWSER_CHANNEL?{channel:process.env.CL_BROWSER_CHANNEL}:{})}:{})});
 try{
 const p=await b.newPage({viewport:{width:1030,height:900}});p.setDefaultTimeout(5000);
 const errors=[];
 p.on('pageerror',e=>errors.push(e.message));p.on('request',r=>{if(r.url()!==url)errors.push('unexpected request')});
 const shot=async n=>p.screenshot({path:t+'-compare-'+n+'.png',fullPage:true});
 const title=async id=>await p.textContent('#'+id);
 const inject=async data=>{await p.setInputFiles('#files',data.map(f));await p.waitForFunction(()=>!document.getElementById('files').value)};
 await p.goto(url);await p.click('#example');
 assert((await title('status')).includes('6 轮'));assert((await title('results')).includes('中位数最低'));
 await shot('sample');
 const invalid=structuredClone(report);invalid.load.probes.pop();
 const external={...report,simulation:false,profile:'other',channel:0,mode:'external'};
 const extra={...report,simulation:false,id:'dddddddddddddddd',channel:153,rate:8};
 await inject([report,report,ap,ap,raw,invalid,{a:42},external,extra]);
 assert.equal(await p.locator('#results section').count(),4,await title('status'));
 assert((await title('status')).includes('3 轮 · 板端 1 份'));
 assert((await title('results')).includes('标记 #180'));assert((await title('results')).includes('断电记录'));
 assert(!(await title('results')).includes('中位数最低'));
 assert((await title('results')).includes('演示或回环'));
 await p.click('#clear');assert.equal(await p.locator('#results section').count(),0);
 console.log('PASS real loopback import, AP shared import, incomplete rejection, dedup and simulation/rate/channel separation');
 const v2={...report,mode:'legacy',width:20,id:'0000000000000101'};
 const old={...v2,schema:1,id:'0000000000000102'};delete old.width;
 const steady={...v2,method:'http-steady-1',id:'0000000000000103'};
 const broken={...v2,width:40,id:'0000000000000104'};
 const h={...ap,legacy:true,ht40:true,width:40,secondary:153};
 await inject([report,v2,steady,old,broken,h]);
 assert.equal(await p.locator('#results section').count(),5,await title('status'));
 assert((await title('status')).includes('4 轮 · 板端 1 份'));
 const list=await title('results');
 for(const tag of ['20 MHz','40 MHz','带宽未记录','双击突发','均匀负载','副信道 153','AP 回读 40 MHz','不参与合并排名'])assert(list.includes(tag),tag);
 await p.click('#clear');
 console.log('PASS v1 unknown width, v2 HT40, AP read-back, channel, width and load pattern separation');
 const sampleQ={retry:130,success:200,waitAck:8,waitCts:4,collision:2,meanUs:14};
 const testPeak={mask:6,at:15000,ms:500,be:sampleQ,vi:{...sampleQ,retry:2,meanUs:null}};
 const loaded={...ap,profile:'sprint',ac:true,ht40:false,legacy:false,protocols:52,radioPeak:testPeak,history:[{...ap.history[0],radioPeak:testPeak}]};
 loaded.clips=[{...loaded.clips[0],at:16400,why:'mark',value:17}];
 await inject([loaded]);
 const peakText=await title('results');
 for(const word of ['C5 · 冲刺','AC a/n/ac','BE　重试 130','VI　重试 2','14 μs','标记 #17','前 1.40 秒结束'])assert(peakText.includes(word),word);
 assert.equal((peakText.match(/双端重试峰值窗口/g)||[]).length,2);
 assert(!peakText.includes('null μs'));
 await p.click('#clear');
 console.log('PASS sprint + AC mode, live and saved peak, nearest mark, BE/VI and null time');
 const configs=[0,1,2,3,4,5].map((i)=>{
  const r=structuredClone(report);r.id=i.toString(16).padStart(16,'0');r.simulation=true;
  r.profile=i>2?'burst':'balanced';r.load.elapsed=20000;
  for(const a of [r.idle.probes,r.load.probes,r.load.uploads])a.forEach(row=>{row[0]=1;row[1]=8+i*5});
  r.summary={load:{p95:-123}};return r;
 });
 await inject(configs);
 assert((await title('results')).includes('中位数最低：C5 · 均衡'));
 assert((await title('results')).includes('13.0 ms')&&!(await title('results')).includes('-123'));
 const bad=structuredClone(configs[0]);bad.id='cccccccccccccccc';bad.load.probes[1][1]=-3;
 await inject([bad]);assert(!(await title('results')).includes('中位数最低'));assert.equal(await p.locator('tr.bad').count(),1);
 const slow=structuredClone(configs[0]);slow.id='bbbbbbbbbbbbbbbb';slow.load.elapsed=26000;
 await inject([slow,ap]);assert.equal(await p.locator('tr.bad').count(),2);
 for(const width of [320,390,768,1024]){
  await p.setViewportSize({width,height:900});assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth+1))
 }
 await shot('audited');
 assert.deepEqual(errors,[]);
 console.log('PASS medians recomputed, ignore supplied summary, exclude missing / below-load rounds, 4 layouts, no external requests',browserName)
 }finally{await b.close()}
})().catch(e=>{console.error(e);process.exitCode=1})
