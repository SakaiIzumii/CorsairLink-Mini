const fs=require('node:fs'),path=require('node:path'),child=require('node:child_process'),pw=require('playwright'),assert=require('node:assert/strict');
const which=process.argv[2]||'chromium',t=which==='chromium'?'ch':'wk';
const P=process.env.P;
const bench=require(path.join(P,'tools/bench/stats.js'));
const proc=child.spawn('python3',['-u',path.join(P,'tools/bench/bench.py'),'--loopback'],{stdio:['ignore','pipe','inherit']});
let data='',url;
async function main(){
 url=await new Promise((resolve,reject)=>{
   const x=setTimeout(()=>reject(Error('bench start')),7000);
   proc.stdout.on('data',d=>{data+=d.toString();const m=data.match(/http:\/\/127\.0\.0\.1:\d+\/[\w-]+\//);if(m){clearTimeout(x);resolve(m[0])}})
 });
 const b=await pw[which].launch({headless:true,...(t==='ch'?{...(process.env.CL_BROWSER_CHANNEL?{channel:process.env.CL_BROWSER_CHANNEL}:{})}:{})});
 try{
 const p=await b.newPage({viewport:{width:390,height:844},acceptDownloads:true});p.setDefaultTimeout(3500);
 const errors=[];
 p.on('pageerror',e=>errors.push(e.message));
 p.on('request',r=>{if(!r.url().startsWith(url)&&!r.url().startsWith('blob:'))errors.push('unexpected URL')});
 const shot=async n=>p.screenshot({path:t+'-lan-'+n+'.png',fullPage:true});
 await p.goto(url);await p.waitForSelector('#simulation:visible');
 await shot('home');
 for (const width of [320,390,560]){
   await p.setViewportSize({width,height:844});assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth))
 }
 await p.setViewportSize({width:390,height:844});
 assert.equal(await p.inputValue('#profile'),'pace');
 assert.deepEqual(await p.evaluate(()=>radio()),{mode:'ac',width:20});
 await p.selectOption('#profile','sprint');
 assert.deepEqual(await p.evaluate(()=>radio()),{mode:'ac',width:20});
 await p.selectOption('#profile','realtime');assert.deepEqual(await p.evaluate(()=>radio()),{mode:'ac',width:20});
 await p.selectOption('#mode','mixed');
 assert.deepEqual(await p.evaluate(()=>radio()),{mode:'mixed',width:20});
 await p.selectOption('#mode','legacy');assert.deepEqual(await p.evaluate(()=>radio()),{mode:'legacy',width:20});
 await p.selectOption('#mode','ht40');assert.deepEqual(await p.evaluate(()=>radio()),{mode:'ht40',width:40});
 await p.selectOption('#profile','ax3000');assert(await p.locator('#modeLabel').isHidden());
 assert(await p.locator('#widthLabel').isVisible());
 assert.equal(await p.inputValue('#channel'),'0');
 await p.selectOption('#channel','149');await p.selectOption('#width','80');
 assert.deepEqual(await p.evaluate(()=>radio()),{mode:'external',width:80});
 await p.selectOption('#channel','165');assert.equal(await p.inputValue('#width'),'0');
 await p.selectOption('#profile','balanced');assert(await p.locator('#modeLabel').isVisible());
 assert.equal(await p.inputValue('#channel'),'149');
 assert(await p.locator('#widthLabel').isHidden());
 assert.deepEqual(await p.evaluate(()=>radio()),{mode:'ht40',width:40});
 await p.click('#start');await p.waitForTimeout(455);await p.click('#stop');await p.waitForSelector('#start:visible');
 assert((await p.textContent('#err')).includes('停止'),await p.textContent('#err'));
 console.log('PASS self-test: endpoint, layouts, labels, stop');
 await p.click('#start');await p.waitForTimeout(8000);await shot('running');
 await p.waitForFunction(()=>!busy,undefined,{timeout:34000});
 assert.deepEqual(errors,[]);assert(await p.locator('#results').isVisible(),await p.textContent('#err'));
 await shot('results');
 const d=p.waitForEvent('download');await p.click('#save');const content=fs.readFileSync(await (await d).path(),'utf8');const report=JSON.parse(content);
 assert(bench.validate(report)&&report.simulation&&report.rate===4);assert.deepEqual(bench.summarize(report),report.summary);
 assert(report.mode==='ht40'&&report.width===40&&report.schema===2);
 assert(report.method==="http-pair-1"&&report.summary.control.scheduled===20);assert(report.summary.load.ok>370 && report.summary.uploads.ok>185);
 fs.writeFileSync(t+'-lan-result.json',content);
 console.log('PASS actual localhost 6 + 20 s, no RF measurement',JSON.stringify(report.summary));
 await p.click('#mac');await p.waitForFunction(()=>document.getElementById('saved').textContent.includes('电脑已保存'));
 const file=data.split('已保存数字报告：').pop().trim();
 const copy=JSON.parse(fs.readFileSync(file));
 assert(copy.mode==='ht40'&&copy.width===40&&copy.schema===2);assert.deepEqual(bench.summarize(copy),report.summary);
 assert(!/ssid|ipAddress|192\.168\.|127\.0\.0\.1|password|admin/.test(content));
 assert.deepEqual(errors,[]);
 console.log('PASS explicit Mac save & iPhone download match, no addressed or sensitive values.')
 }finally{await b.close()}
}
main().catch(e=>{console.error(e);process.exitCode=1}).finally(()=>proc.kill('SIGINT'));
