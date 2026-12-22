const http=require('node:http'),fs=require('node:fs'),path=require('node:path'),assert=require('node:assert/strict'),pw=require('playwright');
const name=process.argv[2]||'chromium',t=name==='chromium'?'ch':'wk';
const P=process.env.P, html=fs.readFileSync(path.join(P,'main/index.html'));
const vm=JSON.parse(fs.readFileSync('checks/state.json'));vm.simulation=false;vm.version='1.0.0';vm.ht40=false;vm.secondary=0;vm.width=20;vm.legacy=false;vm.ac=false;vm.protocols=116;vm.gateway=true;vm.ssid='Lab';vm.trial=vm.update=0;vm.canUpdate=true;
vm.stations=vm.stations.slice(0,1);vm.radioReason='ok';vm.rawSide=0;vm.lab=0;vm.labId='';
const shared=JSON.parse(fs.readFileSync('checks/shared.json'));shared.simulation=false;
const problems=[],seen=[];
let url,offline=false,failNet=true,failKeep=true,failMemory=true;
const server=http.createServer(async(r,res)=>{
 try{
 const h=r.headers;
 const send=(v,status=200,html=false)=>{
  res.writeHead(status,{'Content-Type':html?'text/html; charset=utf-8':'application/json',
  'Cache-Control':'no-store','X-Frame-Options':'DENY','X-Content-Type-Options':'nosniff',
  ...(html?{'Content-Security-Policy':"default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"}:{}),
  ...(r.url==='/report.json'?{'Content-Disposition':'attachment; filename=CorsairLink-AP.json'}:{})});
  return res.end(typeof v==='object'&&!Buffer.isBuffer(v)?JSON.stringify(v):v);
 };
 if(r.url==='/')return send(html,200,true);
 if(r.url==='/state')return offline?send('offline',500):send(vm);
 if(r.url==='/report.json')return send(shared);
 if(r.url==='/favicon.ico')return send('',404);
 assert.equal(r.method,'POST');assert.equal(h['x-cl-action'],'local');
 assert.equal(h.origin,url);assert(r.rawHeaders.join('\r\n').length<1500);
 const body=[];for await(const chunk of r)body.push(chunk);
 const len=Buffer.concat(body).length;
 seen.push(r.url);
 if(r.url!=='/update')assert.equal(len,0);
 assert.equal(h['x-cl-code'],undefined);
 if(['/network','/keep','/accept','/revert'].includes(r.url))assert.equal(h['x-cl-boot'],String(vm.boot));
 switch(r.url){
 case '/mark':vm.markers++;return send({at:vm.up});
 case '/restart':vm.boot++;return send({restart:true});
 case '/network':
  if(['sprint','pace'].includes(h['x-cl-profile'])){
   assert.equal(vm.version,'1.0.0');
   assert.equal(h['x-cl-channel'],'157');assert.equal(h['x-cl-ssid'],'Lab_5');
   assert.equal(h['x-cl-ac'],'1');assert.equal(h['x-cl-legacy'],'0');assert.equal(h['x-cl-ht40'],'0');
   assert.equal(h['x-cl-local'],'1');assert.equal(h['x-cl-password'],undefined);
   Object.assign(vm,{boot:vm.boot+1,profile:h['x-cl-profile'],ac:true,legacy:false,ht40:false,width:20,trial:111,protocols:52,radioReason:'ok',
     buffers:{staticRx:30,dynamicRx:80,dynamicTx:h['x-cl-profile']==='pace'?40:48,rxBA:30}});
   return send({restart:true})
  }
  if(h['x-cl-ac']==='1'){
   assert.equal(h['x-cl-legacy'],'0');assert.equal(h['x-cl-ht40'],'0');assert.equal(h['x-cl-local'],'1');
   assert.equal(h['x-cl-profile'],'realtime');assert.equal(h['x-cl-channel'],'157');
   assert.equal(h['x-cl-password'],undefined);
   Object.assign(vm,{boot:vm.boot+1,profile:'realtime',trial:116,legacy:false,ht40:false,ac:true,width:20,rawSide:0,secondary:0,protocols:116,radioReason:'protocol'});
   return send({restart:true})
  }
  assert.equal(h['x-cl-ac'],'0');
  assert.equal(h['x-cl-profile'],'burst');assert.equal(h['x-cl-channel'],'157');
  assert.equal(h['x-cl-local'],'1');assert.equal(h['x-cl-legacy'],'1');assert.equal(h['x-cl-ht40'],'1');
  assert.equal(h['x-cl-ssid'],'Lab_5');
  if(failNet){
    assert.equal(h['x-cl-password'],'not-real-test');failNet=false;return send('stale',400)
  }
  assert.equal(h['x-cl-password'],undefined);
  vm.boot++;vm.ssid='Lab_5';vm.channel=157;vm.profile='burst';vm.trial=116;vm.legacy=true;vm.ht40=true;vm.width=40;vm.secondary=161;vm.gateway=false;vm.protocols=20;vm.rawSide=1;vm.radioReason='ok';
  return send({restart:true});
 case '/keep':
  if(vm.profile==='sprint'&&failMemory){failMemory=false;return send('radio-memory',400)}
  if(failKeep){failKeep=false;return send('radio-protocol',400)}vm.trial=0;return send({kept:true});
 case '/update':assert.equal(h['content-type'],'application/octet-stream');assert.equal(len,0x11000);
   vm.boot++;vm.update=178;vm.width=20;vm.secondary=0;vm.version='1.0.1';vm.slot='B';return send({restart:true});
 case '/accept':vm.update=0;return send({kept:true});
 case '/revert':
  assert(vm.trial>=3||vm.update>=3);
  vm.boot++;vm.trial=vm.update=0;vm.radioReason='ok';vm.rawSide=0;
  return send({restart:true});
 default:throw Error(r.url)
 }
 }catch(e){problems.push(e.message);res.writeHead(500);res.end('error')}
});
(async()=>{
 await new Promise(r=>server.listen(0,'127.0.0.1',r));
 url='http://127.0.0.1:'+server.address().port;
 const b=await pw[name].launch({headless:true,...(t==='ch'?{...(process.env.CL_BROWSER_CHANNEL?{channel:process.env.CL_BROWSER_CHANNEL}:{})}:{})});
 try{
 const p=await b.newPage({viewport:{width:390,height:844},acceptDownloads:true});p.setDefaultTimeout(6500);
 p.on('pageerror',e=>problems.push(e.message));p.on('request',r=>{if(!r.url().startsWith(url+'/'))problems.push('unexpected request')});
 p.on('console',m=>{if(m.type()==='error'&&!/(40[34]|500|resource)/.test(m.text()))problems.push(m.text())});
 const tab=async n=>p.locator('[data-tab='+n+']').click(),input=async(id,v)=>p.fill('#'+id,v),
 ok=async str=>p.waitForFunction(str),click=id=>p.locator('#'+id).click(),
 radio=async(n,v)=>p.locator('[name='+n+'][value="'+v+'"]').check({force:true});
 await p.goto(url);
 await ok(()=>online&&state&&!demo&&state.stations.length===1);
 await tab('service');await ok(()=>!reading);await click('quiet');offline=true;await click('refresh');await ok(()=>!online);
 assert(await p.isDisabled('#restart'));offline=false;await click('refresh');await ok(()=>online);
 await tab('home');await ok(()=>!reading);await click('mark');await ok(()=>!pending&&state.markers===181);
 const file=p.waitForEvent('download');await click('export');
 assert.deepEqual(JSON.parse(fs.readFileSync(await (await file).path())),shared);
 await click('restart');assert.equal(await p.locator('#dialog input:visible').count(),0);
 await click('ok');await ok(()=>!pending&&online&&!afterBoot);
 console.log('PASS production HTML + simulated HTTP state, offline recovery, download, controls and no-code restart');
 await tab('settings');await radio('profile','burst');await radio('channel',157);
 await click('local');await radio('mode','ht40');await input('name','Lab_5');await input('pass','not-real-test');
 await click('save');await click('ok');await ok(()=>!pending&&document.getElementById('err').textContent.includes('已重启'));
 assert.equal(await p.locator('#code,#management').count(),0);assert.equal(await p.inputValue('#pass'),'');
 await click('save');await click('ok');await ok(()=>!pending&&state.trial>10);
 assert.equal(await p.textContent('#channelPair'),'157 / 161');assert.equal(await p.textContent('#apWidth'),'40 MHz');
 vm.width=20;vm.secondary=0;vm.radioReason='width';vm.rawSide=0;await click('refresh');await ok(()=>!reading&&state.width===20);
 assert(await p.isDisabled('#keep'));assert((await p.textContent('#trialText')).includes('自动回退'));
 vm.width=40;vm.radioReason='ok';await click('refresh');await ok(()=>!reading&&state.width===40);
 assert(!(await p.isDisabled('#keep')));assert((await p.textContent('#trialText')).includes('未观察到副信道'));
 vm.secondary=161;vm.rawSide=1;await click('refresh');await ok(()=>!reading&&state.secondary===161);
 assert(await p.isDisabled('#restart'));await click('keep');
 await ok(()=>!pending&&state.trial>0&&document.getElementById('hint').textContent.includes('无线回读'));
 await click('keep');await ok(()=>!pending&&!state.trial);
 console.log('PASS settings without PIN, stale boot error, blank password, HT40 headers, radio reason, trial and keep');
 vm.trial=45;vm.radioReason='side';vm.rawSide=2;vm.secondary=0;
 await click('refresh');await ok(()=>!reading&&state.trial===45);
 assert(await p.isDisabled('#keep'));assert(await p.isEnabled('#revert'));
 assert((await p.textContent('#trialText')).includes('副信道方向'));
 assert((await p.textContent('#trialRadio')).includes('下方 (2)'));
 assert((await p.textContent('#trialRadio')).includes('协议 a/n (20)'));
 await click('revert');await click('cancel');assert(!seen.includes('/revert'));
 vm.trial=2;await click('refresh');await ok(()=>!reading&&state.trial===2);
 assert(await p.isDisabled('#keep'));assert(await p.isDisabled('#revert'));
 vm.trial=31;await click('refresh');await ok(()=>!reading&&state.trial===31);
 await click('revert');await click('ok');await ok(()=>!pending&&!state.trial);
 vm.lab=225;vm.labId='fake';await click('refresh');await ok(()=>!reading&&state.lab);
 assert((await p.textContent('#labStatus')).includes('240 秒'));
 for(const id of ['keep','revert','restart','save','file','mark','upgrade','name','pass','trialPreset','daily20','fast20','ac20','sprint20','pace20'])assert(await p.isDisabled('#'+id),id);
 vm.lab=0;vm.labId='';await click('refresh');await ok(()=>!reading&&!state.lab);
 console.log('PASS mismatch does not block explicit revert; closing window and HomeLab lock actions');
 await tab('settings');await click('ac20');await click('trialPreset');await click('ok');
 await ok(()=>!pending&&state.ac&&state.trial);
 assert((await p.textContent('#trialText')).includes('a/n/ac (52)'));
 assert((await p.textContent('#activeMode')).includes('核验异常'));
 assert(await p.isDisabled('#keep'));assert(await p.isEnabled('#revert'));
 vm.radioReason='ok';await click('refresh');await ok(()=>!reading&&state.radioReason==='ok');
 assert(await p.isDisabled('#keep'));assert(await p.isEnabled('#revert'));
 vm.protocols=52;await click('refresh');await ok(()=>!reading&&state.protocols===52);
 assert((await p.textContent('#activeMode')).includes('AC'));
 assert(await p.isEnabled('#keep'));await click('keep');await ok(()=>!pending&&!state.trial);
 delete vm.ac;vm.protocols=116;await click('refresh');await ok(()=>!reading&&state.ac===undefined);
 assert(await p.isDisabled('#ac20'));assert(await p.locator('[name=mode][value=ac]').isDisabled());
 vm.ac=true;vm.protocols=52;await click('refresh');await ok(()=>!reading&&state.ac);
 console.log('PASS real page AC headers, mismatch detection, keep after fresh readback, old-slot guard');
 await tab('settings');await click('sprint20');
 assert(await p.locator('[name=channel][value="157"]').isChecked());
 assert(await p.locator('#local').isChecked());
 const savedPerf=vm.performance;delete vm.performance;vm.version='0.8.0';await click('refresh');await ok(()=>!reading&&state.version==='0.8.0');
 assert(await p.isDisabled('#sprint20'));assert(await p.locator('[name=profile][value=sprint]').isDisabled());
 assert(await p.evaluate(()=>$('txRequestRow').hidden&&$('resources').hidden));
 assert(await p.isEnabled('#ac20'));assert(await p.isHidden('#trialPreset'));
 assert(await p.locator('[name=profile][value=realtime]').isChecked());
 vm.version='0.9.0';await click('refresh');await ok(()=>!reading&&state.version==='0.9.0');
 assert(await p.isEnabled('#sprint20'));assert(await p.isDisabled('#pace20'));assert(await p.locator('[name=profile][value=pace]').isDisabled());
 vm.performance=savedPerf;vm.version='1.0.0';await click('refresh');await ok(()=>!reading&&state.version==='1.0.0');
 assert(await p.isEnabled('#sprint20'));
 await click('sprint20');await click('trialPreset');await click('ok');
 await ok(()=>!pending&&state.profile==='sprint'&&state.trial>100&&state.ac&&state.protocols===52);
 assert.equal(await p.textContent('#buffers'),'30 / 80 / 48 / 30');
 await click('keep');await ok(()=>!pending&&state.trial&&$('hint').textContent.includes('内存不足'));
 assert(await p.isEnabled('#revert'));
 await click('keep');await ok(()=>!pending&&!state.trial&&state.profile==='sprint');
 await tab('settings');await click('pace20');await click('trialPreset');await click('ok');
 await ok(()=>!pending&&state.profile==='pace'&&state.trial>100&&state.ac&&state.protocols===52);
 assert.equal(await p.textContent('#buffers'),'30 / 80 / 40 / 30');
 await click('keep');await ok(()=>!pending&&!state.trial&&state.profile==='pace');
 console.log('PASS sprint and pace headers, preserved channel and DHCP, 0.8/0.9 slot guards and 1.0 restore');
 await tab('service');
 const ota=Buffer.alloc(0x11000);
 ota.writeUInt8(233);ota.writeUInt16LE(23,12);ota.writeUInt32LE(0xabcd5432,32);ota.write('corsairlink',80);
 const choose=async version=>{ota.write(version,48);await p.setInputFiles('#file',{name:'mock-OTA.bin',mimeType:'application/octet-stream',buffer:ota});await click('upgrade')};
 assert.equal(await p.locator('#ota input[type=password],#trial input[type=password]').count(),0);
 await choose('0.6.0');await ok(()=>document.getElementById('otaError').textContent.includes('更高'));assert(!seen.includes('/update'));
 await choose('1.0.0');await ok(()=>document.getElementById('otaError').textContent.includes('更高'));
 assert(!seen.includes('/update'));await choose('1.0.1');await click('cancel');assert(!seen.includes('/update'));await choose('1.0.1');await click('ok');await ok(()=>!pending&&state.update===178);
 assert.equal(await p.locator('#trial input').count(),0);await click('keep');await ok(()=>!pending&&!state.update);
 vm.update=120;vm.radioReason='protocol';await click('refresh');await ok(()=>!reading&&state.update===120);
 assert(await p.isEnabled('#keep'));assert(await p.isEnabled('#revert'));
 assert((await p.textContent('#trialText')).includes('OTA'));assert((await p.textContent('#trialText')).includes('180 秒'));
 await click('revert');await click('ok');await ok(()=>!pending&&!state.update);
 assert.deepEqual(seen,['/mark','/restart','/network','/network','/keep','/keep','/revert','/network','/keep','/network','/keep','/keep','/network','/keep','/update','/accept','/revert']);
 assert.deepEqual(problems,[]);
 console.log('PASS same-version preflight, cancel, code-free signed OTA request + confirmation, no page errors',name)
 }finally{await b.close()}
})().catch(e=>{console.error(e.message,problems,seen);process.exitCode=1}).finally(()=>server.close())
