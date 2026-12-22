// Local only. Run the real 26 s scheduler through two rounds and a cross-mode transition.
const pw=require('playwright'), cp=require('child_process'),assert=require('node:assert/strict'),path=require('path');
const exe=process.env.PYTHON||'python3';
const srv=cp.spawn(exe,['-I','-B','-u',path.resolve(__dirname,'../tools/bench/sweep.py'),'--loopback'], {stdio:['ignore','pipe','pipe']});
let log='',browser; srv.stderr.on('data',c=>process.stderr.write(c));srv.stdout.on('data',c=>log+=c);
(async()=>{
 for(let n=0;n<100&&!log.includes('http:');n++)await new Promise(r=>setTimeout(r,100));
 const address=log.match(/http:\/\/127\.0\.0\.1:\d+\/[A-Za-z0-9_-]+\//)[0];
 const engine=process.argv[2]||'chromium';
 browser=await pw[engine].launch(engine==='chromium'?{channel:'chrome',headless:true}:{headless:true});
 const page=await browser.newPage({viewport:{width:390,height:844}});
 let errors=[],done=[],modes=new Set();
 page.on('pageerror',e=>{console.error(e);errors.push(String(e))});
 page.on('response',async r=>{
  if(!r.url().endsWith('/result')&&!r.url().endsWith('/control'))return;
  if(r.status()!==200){errors.push(String(r.status()));return}
  const x=await r.json().catch(()=>null);
  if(!x)return;
  if(x.job)modes.add(x.job.mode);
  if(r.url().endsWith('/result')){done.push(x);console.log('confirmed',x.completed,x.verified,x.last)}
 });
 await page.goto(address);
 await page.waitForFunction(()=>!document.querySelector('#start').disabled);
 await page.selectOption('#plan','diagnose');
 if(process.env.SHOT)await page.screenshot({path:process.env.SHOT,fullPage:true});
 await page.click('#start');
 await page.waitForFunction(()=>document.querySelector('#job').innerText.includes('兼容'),null,{timeout:115000});
 await page.click('#stop');
 await page.waitForFunction(()=>!document.querySelector('#finish').hidden,null,{timeout:20000});
 console.log(await page.locator('#finish').innerText());
 assert.equal(done.length,2);assert.equal(done[1].verified,2);
 assert.deepEqual([...modes],['mixed','legacy']);
 assert.deepEqual(errors,[]);
 console.log('PASS real browser scheduler, local simulated AP, two full rounds, auto save and switch + stop');
})().catch(e=>{console.error(e);process.exitCode=1}).finally(async()=>{if(browser)await browser.close();srv.kill('SIGINT')});
