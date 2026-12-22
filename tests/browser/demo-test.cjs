const http=require('node:http'), fs=require('node:fs'), path=require('node:path'), assert=require('node:assert/strict'), pw=require('playwright');
const browserName=process.argv[2]||'chromium';
const t=browserName==='chromium'?'ch':'wk';
const html=fs.readFileSync('served/index.html');
const server=http.createServer((r,res)=>{
 if(r.url!=='/'){res.writeHead(404);return res.end()}
 res.writeHead(200,{'Content-Type':'text/html;charset=utf-8','Cache-Control':'no-store'});res.end(html);
});
(async()=>{
 await new Promise(r=>server.listen(0,'127.0.0.1',r));
 const url='http://127.0.0.1:'+server.address().port+'/';
 const b=await pw[browserName].launch({headless:true,...(t==='ch'?{...(process.env.CL_BROWSER_CHANNEL?{channel:process.env.CL_BROWSER_CHANNEL}:{})}:{})});
 try{
 const p=await b.newPage({viewport:{width:1080,height:960},deviceScaleFactor:1,acceptDownloads:true});
 p.setDefaultTimeout(4000);
 const errors=[],requests=[];
 p.on('pageerror',e=>errors.push(e.message));p.on('request',r=>requests.push(r.url()));
 p.on('console',m=>{if(m.type()==='error'&&!m.text().includes('404'))errors.push(m.text())});
 const shot=async n=>p.screenshot({path:t+'-'+n+'.png',fullPage:true,animations:'disabled'});
 const tab=async n=>p.locator('[data-tab='+n+']').click(), scenario=async n=>p.locator('[data-case='+n+']').click();
 const get=async id=>p.locator('#'+id).textContent();
 const is=async str=>p.waitForFunction(str);
 const click=async id=>p.locator('#'+id).click();
 const formSet=async (n,v)=>p.locator('[name='+n+'][value="'+v+'"]').check({force:true});
 const noOverflow=async label=>{
  const width=await p.evaluate(()=>[document.documentElement.scrollWidth,window.innerWidth]);
  assert(width[0]<=width[1]+1,label+' '+width);
 };
 await p.goto(url);await is(()=>(state && state.simulation && state.stations.length===2));
 await shot('home');
 assert((await get('activeMode')).includes('实时'));
 await is(()=>state.version==='1.0.0'&&state.profile==='realtime'&&state.buffers.dynamicTx===40&&state.width===20&&state.legacy&&refreshPeriod()===20000);
 await tab('diag');assert((await get('txLimit')).includes('18 / 18'));
 assert(await p.isHidden('#radioPeak'));
 assert(await p.isVisible('#csRow'));assert.equal(await get('csState'),'驱动默认');
 assert(await p.isVisible('#resources'));assert((await get('txRequest')).includes('未请求'));
 assert.equal(await get('bufferPlacement'),'PSRAM · 16.0 KiB');assert.equal(await get('deferCount'),'0 次');
 const perf=await p.evaluate(()=>{
  const res=[];
  for(const txState of ['applied','rejected','read-failed','unchanged','limited']){
   resources({txState,requestedQdbm:73,psram:false,bufferBytes:15500,deferred:11});
   res.push($('txRequest').textContent)
  }
  res.push($('bufferPlacement').textContent,$('deferCount').textContent);
  resources({dynamicCs:'rejected'});res.push($('csState').textContent);
  resources(undefined);res.push($('resources').hidden,$('txRequestRow').hidden,$('csRow').hidden);
  resources(state.performance);return res
 });
 assert.deepEqual(perf,['18.25 dBm · 已应用','18.25 dBm · 驱动拒绝','18.25 dBm · 回读失败','18.25 dBm · 保持原值','18.25 dBm · 受限','片内 · 15.1 KiB','11 次','请求被拒绝',true,true,true]);
 console.log('PASS requested power vs readback, PSRAM and SRAM, delayed writes and prior-slot hidden fields');
 assert((await get('clients')).includes('20 MHz'));
 assert((await get('txLive')).includes('18 dBm · 开机后'));
 assert.equal(await get('cpuClock'),'240 MHz');assert.equal(await get('cpuIdle'),'37.5%');assert.equal(await get('cpuFloor'),'14.6%');
 assert.deepEqual(await p.evaluate(()=>{
  receiveDiag({cpuHz:0,idlePermille:0,dualMinIdlePermille:null});
  const res=[$('cpuClock').textContent,$('cpuIdle').textContent,$('cpuFloor').textContent,$('rxCard').hidden];
  receiveDiag({idlePermille:1000,dualMinIdlePermille:1001});res.push($('cpuIdle').textContent,$('cpuFloor').textContent);
  receiveDiag(undefined);res.push($('cpuCard').hidden);receiveDiag(state.linkDiag);return res
 }),['—','0.0%','—',true,'100.0%','—',true]);
 assert(await p.isVisible('#rxCard'));assert.equal(await get('rxFull'),'0 / 0');
 assert.deepEqual(await p.evaluate(()=>{
  const r=[];
  receiveDiag({at:13000,rxValid:true,windows:5,full:3,fifo:1,fcs:7});r.push($('rxFull').textContent,$('rxFcs').textContent);
  receiveDiag({at:14000,rxValid:false,windows:6,full:9,fifo:4,fcs:8});r.push($('rxFull').textContent,$('rxFcs').textContent);
  receiveDiag({at:17000,rxValid:true,windows:0,full:0,fifo:0,fcs:0});r.push($('rxFull').textContent);
  receiveDiag(undefined);r.push($('rxCard').hidden);receiveDiag(state.linkDiag);
  resources({liveQdbm:0,liveAt:3000});r.push($('txLive').textContent);
  resources({liveQdbm:72,liveAt:0});r.push($('txLive').textContent);
  resources({});r.push($('txLiveRow').hidden);resources(state.performance);return r
 }),['3 / 1','7','—','—','—',true,'—','—',true]);
 await tab('settings');await click('pace20');
 assert(await p.locator('[name=profile][value=pace]').isChecked());
 assert((await get('profileTip')).includes('30 / 80 / 40 / 30'));
 assert.equal(await p.getAttribute('#pace20','aria-pressed'),'true');
 await click('trialPreset');assert((await get('explain')).includes('低延迟 · AC 20 MHz'));await click('ok');
 await is(()=>state&&state.ac&&state.trial&&state.profile==='pace'&&state.buffers.dynamicTx===40&&!pending);
 assert(await p.isDisabled('#sprint20'));assert.equal(await get('buffers'),'30 / 80 / 40 / 30');
 await click('keep');await is(()=>state&&!state.trial&&state.profile==='pace'&&!pending);
 assert.equal(await p.evaluate(()=>{const prev=state;try{state={...state,serving:true,stations:[{},{}]};return refreshPeriod()}finally{state=prev}}),60000);
 await scenario('normal');await is(()=>state&&state.profile==='realtime'&&state.stations.length===2&&!pending);
 console.log('PASS pace 20 MHz, applied buffers, dual-client polling, live power and optional RX diagnostics');
 await tab('settings');await click('sprint20');
 assert(await p.locator('[name=mode][value=ac]').isChecked());
 assert(await p.locator('[name=profile][value=sprint]').isChecked());
 assert((await get('profileTip')).includes('30 / 80 / 48 / 30'));
 assert.equal(await p.getAttribute('#sprint20','aria-pressed'),'true');
 assert.equal(await p.getAttribute('#ac20','aria-pressed'),'false');
 assert((await get('activeMode')).includes('实时'));
 await p.setViewportSize({width:320,height:850});await noOverflow('sprint narrow');await shot('sprint320');
 await p.setViewportSize({width:1080,height:960});await shot('sprint');
 await click('trialPreset');assert((await get('explain')).includes('冲刺 · AC 20 MHz'));await click('ok');
 await is(()=>state&&state.ac&&state.profile==='sprint'&&state.protocols===52&&state.trial&&!pending);
 assert(await p.isDisabled('#sprint20'));assert.equal(await p.evaluate(()=>refreshPeriod()),1000);
 assert((await get('activeMode')).includes('冲刺 · AC'));assert.equal(await get('buffers'),'30 / 80 / 48 / 30');
 assert.equal(await get('csState'),'已接受请求 · 无回读');
 assert.equal(await get('txRequest'),'20 dBm · 受限');assert.equal(await get('txLimit'),'18 / 18 dBm');
 await click('keep');await is(()=>state&&!state.trial&&state.profile==='sprint'&&!pending);
 assert.deepEqual(await p.evaluate(()=>{
  const before=state,oldMark=markWatchUntil;
  try{
   state={...state,serving:true,stations:[{},{}]};
   const idle=refreshPeriod();
   state.radioReason='protocol';const bad=refreshPeriod();state.radioReason='ok';
   markWatchUntil=Date.now()+10000;return [idle,bad,refreshPeriod()]
  }finally{state=before;markWatchUntil=oldMark}
 }),[60000,4000,2000]);
 await tab('settings');assert(await p.isHidden('#trialPreset'));
 await formSet('mode','ht40');assert(await p.locator('[name=profile][value=sprint]').isChecked());
 await click('save');await click('ok');await is(()=>state&&state.trial&&state.profile==='sprint'&&state.ht40&&state.legacy&&!state.ac&&!pending);
 await click('expire');await is(()=>state&&!state.trial&&state.profile==='sprint'&&state.ac&&!pending);
 await scenario('normal');await is(()=>state&&state.profile==='realtime'&&state.stations.length===2&&!pending);
 console.log('PASS sprint prefill, applied buffers, reduced polling, fast mark, manual HT40 + sprint and timeout restore');
 await tab('settings');await click('ac20');
 assert(await p.locator('[name=mode][value=ac]').isChecked());
 assert(await p.locator('[name=profile][value=realtime]').isChecked());
 assert((await get('activeMode')).includes('兼容'));
 await p.setViewportSize({width:320,height:820});await noOverflow('AC narrow');await shot('ac320');
 await p.setViewportSize({width:1080,height:960});await shot('ac');
 await click('trialPreset');assert((await get('explain')).includes('AC 20 MHz'));await click('ok');
 await is(()=>state&&state.ac&&!state.ht40&&!state.legacy&&state.protocols===52&&state.profile==='realtime'&&state.trial&&!pending);
 assert(await p.isEnabled('#keep'));assert((await get('activeMode')).includes('AC'));
 assert((await get('trialRadio')).includes('a/n/ac (52)'));
 assert(await p.isDisabled('#ac20'));await click('keep');await is(()=>state&&state.ac&&!state.trial&&!pending);
 await tab('settings');await formSet('mode','mixed');await click('save');await click('ok');
 await is(()=>state&&state.trial&&!state.ac&&!state.legacy&&state.protocols===116&&!pending);
 await click('expire');await is(()=>state&&!state.trial&&state.ac&&state.protocols===52&&!pending);
 await tab('settings');assert(await p.locator('[name=mode][value=ac]').isChecked());
 await click('daily20');await click('trialPreset');await click('ok');
 await is(()=>state&&state.trial&&state.legacy&&!state.ac&&state.protocols===20&&!pending);
 await click('keep');await is(()=>state&&!state.trial&&state.legacy&&!state.ac&&!pending);
 assert.equal(await p.evaluate(()=>modeOf({legacy:false,ht40:false})),'mixed');
 console.log('PASS AC preset, conditional headers, active state, mixed separation, timeout to AC, legacy restore');
 await tab('settings');await formSet('mode','ht40');
 assert(await p.locator('[name=mode][value=ht40]').isChecked());
 await click('fast20');
 assert(await p.locator('[name=mode][value=legacy]').isChecked());
 assert(await p.locator('[name=profile][value=turbo]').isChecked());
 assert((await get('presetHint')).includes('不会降级'));
 await formSet('channel',157);await click('fast20');assert(await p.locator('[name=channel][value="157"]').isChecked());assert(await p.isHidden('#trialPreset'));
 await formSet('channel',149);await click('trialPreset');await click('ok');
 await is(()=>state&&state.trial&&state.profile==='turbo'&&state.legacy&&!state.ht40&&state.buffers.dynamicTx===64&&!pending&&refreshPeriod()===1000);
 await click('keep');await is(()=>state&&!state.trial&&state.profile==='turbo'&&!pending);
 assert.equal(await p.evaluate(()=>{const before=state;try{state={...state,stations:[{},{}]};return refreshPeriod()}finally{state=before}}),12000);
 await tab('settings');await click('daily20');await click('trialPreset');await click('ok');
 await is(()=>state&&state.trial&&state.profile==='realtime'&&state.legacy&&!state.ht40&&!pending);
 await click('revert');await click('ok');await is(()=>state&&!state.trial&&state.profile==='turbo'&&!pending);
 await scenario('normal');await is(()=>state&&state.profile==='realtime'&&state.stations.length===2&&!pending);
 console.log('PASS realtime preset, 0.6 turbo 20 restore, prefill only, two-client polling and revert');
 await tab('home');
 await p.locator('.client button').first().click();await p.fill('#alias','手机 · 测试');await click('ok');
 assert((await get('clients')).includes('手机 · 测试'));
 await click('mark');await is(()=>(state.markers === 1&&refreshPeriod()===2000));
 await tab('diag');await is(()=>(document.querySelector('.event.mark')));await shot('diag');
 const download=p.waitForEvent('download');await click('export');
 const report=JSON.parse(fs.readFileSync(await (await download).path()));
 assert.equal(report.simulation,true);assert.equal(report.shared,true);
 assert(!/手机 · 测试|ssid|"ip"|password|192\.168\./i.test(JSON.stringify(report)));
 await click('restart');assert.equal(await p.locator('dialog input:visible').count(),0);await click('cancel');
 await click('restart');await click('ok');await is(()=>(state&&state.reset==='software'&&state.previous.length===1&&!pending));
 console.log('PASS demo signal, remarks, mark, download and no-code restart');
 await scenario('normal');
 await tab('settings');await formSet('channel',157);await formSet('profile','burst');await formSet('mode','legacy');await click('local');await shot('settings');
 await click('save');await click('ok');
 await is(()=>(state&&state.trial>100&&state.profile==='burst'&&!state.gateway&&state.channel===157&&state.legacy&&!state.ht40&&state.width===20&&!pending));
 await click('keep');await is(()=>(!state.trial && !pending));assert((await get('hint')).includes('已保留'));
 await tab('settings');await formSet('mode','ht40');
 assert((await get('pairTip')).includes('161'));
 await click('save');assert((await get('explain')).includes('40 MHz'));await click('ok');
 await is(()=>(state&&state.trial>0&&state.ht40&&state.width===40&&state.secondary===161&&!pending));
 await tab('diag');assert((await get('channelPair')).includes('157 / 161'));assert.equal(await get('apWidth'),'40 MHz');
 await click('keep');await is(()=>(state&&state.ht40&&!state.trial&&!pending));
 await tab('settings');await formSet('channel',161);assert((await get('pairTip')).includes('157'));
 await shot('settings40');await click('save');await click('ok');
 await is(()=>(state&&state.trial>0&&state.channel===161&&state.secondary===157&&!pending));await click('expire');await is(()=>(state&&!state.trial&&state.channel===157&&state.ht40&&state.secondary===161));
 await tab('settings');await formSet('mode','mixed');await click('save');await click('ok');
 await is(()=>(state&&state.trial>0&&!state.legacy&&!state.ht40&&state.width===20&&!state.secondary&&!pending));
 assert((await get('trialText')).includes('120 秒'));assert.equal(await p.locator('#code').count(),0);
 await click('revert');await click('cancel');assert(await p.isVisible('#trial'));
 await click('revert');await click('ok');await is(()=>state&&!state.trial&&state.ht40&&!pending);
 await scenario('normal');await tab('service');assert.equal(await p.locator('#ota input[type=password],#trial input[type=password]').count(),0);await click('upgrade');await click('ok');await is(()=>(state&&state.update>0&&state.slot==='B'&&!pending));
 assert((await get('trialText')).includes('180 秒'));assert((await get('revert')).includes('放弃新版'));
 await click('revert');await click('ok');await is(()=>state&&!state.update&&state.slot==='A'&&!pending);
 await tab('service');await click('upgrade');await click('ok');await is(()=>state&&state.update>0&&!pending);
 await click('keep');await is(()=>(state&&!state.update&&state.version==='1.0.1'&&!pending));
 await tab('service');await click('upgrade');await click('ok');await is(()=>(state&&state.update>0&&!pending));await click('expire');await is(()=>(state&&!state.update&&state.version==='1.0.1'));
 console.log('PASS mixed/legacy 20, HT40 both secondary directions, width-only trial, keep + revert, code-free OTA simulation');
 await scenario('lost');await is(()=>(state&&state.stations[1].id===3));await tab('diag');assert((await get('events')).includes('原因 4'));assert((await get('incidents')).includes('离线 · 原因 4'));
 await scenario('brown');await is(()=>(state&&state.reset==='brownout'));await tab('diag');assert((await get('advice')).includes('供电'));
 await scenario('safe');await is(()=>(state&&state.safe));await tab('diag');assert((await get('advice')).includes('临时'));
 await scenario('dip');await is(()=>(state&&state.markers===1));await shot('dip');await tab('diag');assert((await get('incidents')).includes('信号低'));assert((await get('incidents')).includes('手动标记 #1'));assert((await get('diskList')).includes('完整'));assert((await get('diskHint')).includes('完整保存'));
 assert((await get('diskList')).includes('回读 20 MHz'));assert((await get('diskList')).includes('单次采样重试峰值 +96（500 ms）'));
 assert((await get('incidents')).includes('重试增多 +96'));assert((await get('incidents')).includes('前 12 s 重试 +142 / 后 8 s 重试 +32'));
 assert((await get('advice')).includes('不代表丢包'));assert.equal(await p.locator('.txDelta').count(),3);
 const examples=await p.evaluate(()=>[
  peakLabel({peakRetry:8,peakMs:2000}),peakLabel({peakRetry:8}),peakLabel({}),
  txLine({mask:0,pre:{ms:2000,retry:0},post:{ms:0,retry:0}}),
  txLine({mask:6,pre:{ms:0,retry:0},post:{ms:500,retry:0,timeout:1,noMem:2},partial:true})
 ]);
 assert.deepEqual(examples,[' · 单次采样重试峰值 +8（2000 ms）',' · 单次采样重试峰值 +8','','前 — / 后 —','前 — / 后 0.5 s 重试 +0 超时 +1 内存不足 +2 · 统计不完整']);
 console.log('PASS per-incident TX deltas, missing samples, partial data and radio history');
 await shot('capture');
 assert(await p.isVisible('#radioPeak'));assert.equal(await get('peakBE'),'74 / 7');assert.equal(await get('peakVI'),'22 / 3');
 assert((await get('peakSpan')).includes('500 ms'));assert(!(await get('peakWarning')));
 const slice=await p.evaluate(()=>{
  queuePeak({at:9876,ms:501,mask:2,clipped:true,be:{retry:0,waitAck:0},vi:{retry:0,waitAck:null}});
  const view=[$('peakBE').textContent,$('peakVI').textContent,$('peakWarning').textContent];
  queuePeak({at:9988,ms:500,mask:0});view.push($('radioPeak').hidden);
  queuePeak(state.radioPeak);return view;
 });
 assert.deepEqual(slice,['—','0 / —','部分统计已截断，不能作精确比较。',true]);
 console.log('PASS radioPeak optional, unavailable, missing queue, clipped counts and valid zero');
 await tab('home');
 await p.setViewportSize({width:390,height:844});await shot('mobile');
 await click('theme');await shot('light');
 for(const width of [320,360,375,390,412,768,806,1024]){
  await p.setViewportSize({width,height:900});
  for(const name of ['home','settings','diag','service']){await tab(name);await noOverflow(width+' '+name)}
 }
 await scenario('boot');await is(()=>(state&&!state.serving&&state.stations.length===0));
 console.log('PASS six scenarios, 32 layout combinations, theme');
 assert.deepEqual(errors,[]);assert(requests.every(x=>x===url||x.startsWith('blob:')),requests);
 console.log('PASS offline isolation and console errors = 0',browserName);
 }finally{await b.close()}
})().catch(e=>{console.error(e);process.exitCode=1}).finally(()=>server.close());
