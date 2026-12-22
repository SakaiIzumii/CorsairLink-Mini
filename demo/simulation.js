window.simulator=(()=>{
 const origin={ssid:'CorsairLink',channel:149,profile:'realtime',legacy:true,ht40:false,ac:false,gateway:true,version:'1.0.0',slot:'A'};
 const hints={normal:'两台设备均已获址。点铅笔可备注设备名称，关闭页面不影响板端记录。',boot:'约 8 秒回放：热点和地址服务启动，两个终端依次接入、获址。',dip:'红线是手动标记。打开「诊断」可查看信号与重试快照，示例不代表实际卡顿原因。',lost:'原 #2 设备离线后以 #3 接入。打开「诊断」查看断开原因与重连时间。',brown:'切到「诊断」可见欠压复位。此时应先排查供电，而非继续加大缓冲。',safe:'模拟无线参数启动失败，临时恢复基准档和信道 149，未覆盖已保存的参数。',restart:'正在模拟一次热重启，可在「诊断」查看上次的运行摘要。'};
 let saved={...origin}, pendingNet=null, pendingApp=null, until=0, begin=Date.now(), mode='normal', marks=[], boot=10, previous=[], shift=0;
 const profiles={balanced:[16,40,40,12],stock:[10,32,32,6],burst:[22,48,48,22],turbo:[25,64,64,25],realtime:[25,64,40,25],sprint:[30,80,48,30],pace:[30,80,40,30]};
 const elapsed=()=>Date.now()-begin+shift;
 function go(m){
   mode=m;begin=Date.now();shift=({normal:985000,dip:239000,lost:152000,brown:27000,safe:70000})[m]||0;
   marks=m==='dip'?[shift-48000]:[];
   boot++;
   document.querySelectorAll('[data-case]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.case===m));
   text('scenario',hints[m]);$('expire').hidden=!until;
   $('quiet').checked=false;state=null;aliases={};formKey='';text('hint','');text('err','');text('otaError','');afterBoot=false;
 }
 function sig(id,t){
   const x=Math.floor(t/2000), base=id===1?-40:-56;
   const loss=mode==='dip'&&id===2?Math.max(0,27-Math.abs(t-191000)/750):0;
   return base+Math.round(2*Math.sin(x/2+id)+2*Math.cos(x*.61+id*3)+3*Math.sin(x*4*id)-loss)
 }
 function devices(t){
   const ids=[];
   if(t>=3010)ids.push(1);
   if(t>=7820){
     if(mode!=='lost'||t<116000)ids.push(2);
     else if(t>=134000)ids.push(3)
   }
   return ids
 }
 function sample(){
   if(until&&Date.now()>=until){until=0;pendingNet=null;pendingApp=null;go('restart');text('hint','已回退至原配置。')}
   const up=elapsed(), current=mode==='safe'?{...saved,profile:'stock',channel:149,legacy:false,ht40:false,ac:false,gateway:true}:pendingNet||pendingApp||saved;
   const events=[[1320,'ap',0,0],[1350,'dhcp',0,current.channel],[3010,'join',1,0],[3200,'lease',1,190],[7820,'join',2,0],[8030,'lease',2,210]];
   if(mode==='lost')events.push([116000,'leave',2,4],[134000,'join',3,0],[134230,'lease',3,230]);
   if(mode==='safe')events.unshift([15,'rescue',0,0]);
   marks.forEach((t,i)=>events.push([t,'mark',0,i+1]));
   const stations=devices(up).map(id=>{
    const join=[0,3010,7820,134000][id],t=[0,3200,8030,134230][id];
    return {id,ip:up>=t?'192.168.50.'+(id+1):'',join,lease:up>=t?t:0,rssi:sig(id,up),width:current.ht40&&id===1?40:20,phy:current.legacy||id!==1?20:current.ac?52:116}
   });
   const points=[];
   for(let t=Math.max(2000,Math.floor(up/2000)*2000-180000);t<=up;t+=2000){
    const p=[t,146+Math.round(Math.cos(t/2000)*3),5,1];
    for(const id of devices(t))p.push(id,sig(id,t));
    points.push(p)
   }
   const incidents=marks.map((at,i)=>({at,why:'mark',id:0,value:i+1})).slice(-4);
   if(mode==='dip')incidents.push({at:188000,why:'weak',id:2,value:-sig(2,188000)},{at:190000,why:'retry',id:0,value:96});
   if(mode==='lost')incidents.push({at:116000,why:'leave',id:2,value:4});
   const txEnd=t=>{
    const f=Math.floor(t/500)*500;
    return devices(f).length>=2?f:Math.floor(f/2000)*2000
   };
   const clips=incidents.map(c=>{
    const item={...c,before:0,after:0,errors:0,peer:0,weak:0,heap:0,late:0,complete:up-c.at>=8000};
    const peers=new Map();
    const start=Math.max(2000,Math.ceil((c.at-12000)/2000)*2000);
    for(let t=start;t<=Math.min(up,c.at+8000);t+=2000){
      if(t<=c.at)item.before++;else item.after++;
      const heap=146+Math.round(Math.cos(t/2000)*3);
      item.heap=Math.min(item.heap||heap,heap);item.late=5;
      for(const id of devices(t)){
       const val=sig(id,t);
       peers.set(id,Math.min(peers.get(id)||0,val));
       if(val<item.weak){item.weak=val;item.peer=id}
      }
    }
    let peakRetry=0,peakMs=0;
    const span=(from,to)=>{
     let ms=0,retry=0;
     for(let time=txEnd(to);time>from&&time>2000;){
      const prev=txEnd(time-1),dt=time-prev;
      const delta=dt/250+(mode==='dip'&&time===190000?94:0);
      if(delta>peakRetry){peakRetry=delta;peakMs=dt}
      ms+=dt;retry+=delta;time=prev
     }
     return {ms,retry,done:ms/4,success:ms/4,noMem:0,timeout:0}
    };
    const pre=span(c.at-12000,c.at),post=span(c.at,Math.min(up,c.at+8000));
    item.tx={pre,post,peers:[...peers].slice(0,2),mask:pre.ms||post.ms?6:0,peakRetry,peakMs,
     partial:peers.size>2||pre.ms<11500||item.complete&&post.ms<7500};
    return item
   });
   const [staticRx,dynamicRx,dynamicTx,rxBA]=profiles[current.profile];
   const left=Math.max(0,Math.ceil((until-Date.now())/1000));
   const record=up>=8100||marks.length>0;
   const savedMarks=marks.filter(t=>up-t>=2000);
   const lastAt=savedMarks[savedMarks.length-1]||0;
   const radio={rawSide:current.ht40?(pairChannel(current.channel)>current.channel?1:2):0,width:current.ht40?40:20,secondary:current.ht40?pairChannel(current.channel):0};
   const auto=incidents.length-marks.slice(-4).length;
   const history=[{trip:7,channel:149,legacy:true,ht40:true,profile:'balanced',reset:'power',up:240000,drops:1,auto:1,markers:1,markAt:198000,markComplete:true}];
   if(record&&!until)history.unshift({trip:boot,channel:current.channel,legacy:current.legacy,ht40:current.ht40,ac:current.ac,profile:current.profile,reset:'power',up:Math.floor(up/2000)*2000,
     ...radio,peakRetry:mode==='dip'?96:up>=4000?8:0,peakMs:mode==='dip'?500:up>=4000?2000:0,drops:mode==='lost'?1:0,auto,markers:savedMarks.length,markAt:lastAt,markComplete:lastAt>0&&up-lastAt>=10000});
   const flash={format:1,current:record&&!until?boot:0,writes:record&&!until?2+savedMarks.length:0,limit:6,failures:0,skipped:0,maxWriteMs:8,paused:!!until,waiting:false,error:0};
   const acSample=(retry,success,ack,ba,collision,waitAck,waitCts,meanUs,seqMaxRaw)=>({retry,success,ack,ba,collision,waitAck,waitCts,meanUs,seqMaxRaw});
   const radioPeak=mode==='dip'?{at:190000,ms:500,mask:6,clipped:false,
    be:acSample(74,95,16,26,1,7,0,921,12022),vi:acSample(22,30,8,6,0,3,0,780,3787)}:null;
   const sprint=['pace','sprint'].includes(current.profile);
   const windows=Math.floor(up/2000),at=windows*2000;
   const linkDiag={cpuHz:240000000,idlePermille:windows?375:null,dualMinIdlePermille:up>=10000?146:null,at,rxValid:windows>0,full:0,fifo:0,fcs:Math.floor(windows/7),windows};
   const perf={liveQdbm:at?72:0,liveAt:at,dynamicCs:sprint?'accepted':'default',psram:mode!=='safe',bufferBytes:16384,requestedQdbm:sprint?80:0,txState:sprint?'limited':'unchanged',deferred:sprint&&up>=90000?2:0};
   return {history,flash,radioPeak,linkDiag,performance:perf,txStats:{bootQdbm:72,limitQdbm:72,at:up,valid:true,mask:6,done:Math.floor(up/4),success:Math.floor(up/4),noMem:0,timeout:0,retry:Math.floor(up/250)+(mode==='dip'?94:0)},schema:3,kind:'corsairlink-ap',simulation:true,shared:false,...current,boot,up,five:true,lab:0,labId:'',radioReason:'ok',...radio,protocols:current.legacy?20:current.ac?52:116,safe:mode==='safe',
     trial:pendingNet?left:0,update:pendingApp?left:0,canUpdate:!until&&mode!=='safe'&&up>=1350,reset:mode==='restart'?'software':mode==='brown'?'brownout':'power',
     ap:up>=1320?1320:0,dhcp:up>=1350?1350:0,serving:up>=1350,two:up>=7820?7820:0,paired:up>=8030?8030:0,drops:mode==='lost'?1:0,
     buffers:{staticRx,dynamicRx,dynamicTx,rxBA},markers:marks.length,minHeap:98304,heap:149504,largest:79872,maxLag:11,late:0,readErrors:0,period:2000,
     clips,syncs:0,capture:{pre:12000,post:8000,auto},
     stations,events:events.filter(e=>e[0]<=up).sort((a,b)=>a[0]-b[0]).slice(-48),points,previous}
 }
 function summarize(){
  const {boot,up,ap,dhcp,two,paired,drops,markers,minHeap,channel,profile}=sample();
  previous.unshift({boot,up,ap,dhcp,two,paired,drops,markers,minHeap,channel,profile});
  previous=previous.slice(0,3)
 }
 return {
 init(){
  for(const field of ['pass','file']){
   const f=$(field);f.required=false;f.disabled=true;f.parentElement.hidden=true
  }
  text('trialTip','网络试用 120 秒，可以保留或立即撤回。模拟数据仅在本页生效。');
  text('otaTip','升级和确认均免管理码。这里可模拟确认或超时回退，不读取文件、不操作开发板。');
  text('upgrade','模拟升级');
  document.querySelectorAll('[data-case]').forEach(b=>b.onclick=()=>{
   if(pending)return;
   pendingNet=null;pendingApp=null;until=0;previous=[];saved={...origin};
   go(b.dataset.case);tab('home');update()
  });
  $('expire').onclick=()=>{if(until){until=Date.now()-1;update()}};
  $('export').href='#';$('export').onclick=e=>{
   e.preventDefault();if(!online||pending)return;
   const report=sample();delete report.ssid;
   const trip=report.history.find(x=>x.trip===report.flash.current);
   if(trip)trip.clips=report.clips.filter(c=>c.why!=='mark'||c.value<=trip.markers);
   report.stations.forEach(i=>delete i.ip);report.shared=true;
   const u=URL.createObjectURL(new Blob([JSON.stringify(report)],{type:'application/json'}));
   const a=document.createElement('a');a.href=u;a.download='CorsairLink-DEMO.json';a.click();setTimeout(()=>URL.revokeObjectURL(u),5000)
  };
  go('normal')
 },
 request(path,h){
  if(path==='state')return sample();
  if(['network','keep','accept','revert'].includes(path)&&h['X-CL-Boot']!==String(boot))throw failure('stale');
  if(path==='revert'){
   if(!until||until-Date.now()<2000)throw failure('expired');
   summarize();pendingNet=null;pendingApp=null;until=0;go('restart');return {restart:true}
  }
  if(path==='mark'){const at=elapsed();marks.push(at);return {at}}
  if(path==='keep'||path==='accept'){
   saved=pendingNet||pendingApp||saved;pendingNet=null;pendingApp=null;until=0;$('expire').hidden=true;return {kept:true}
  }
  summarize();
  if(path==='network'){
   pendingNet={...saved,ssid:h['X-CL-SSID'],channel:+h['X-CL-Channel'],legacy:h['X-CL-Legacy']==='1',ht40:h['X-CL-HT40']==='1',ac:h['X-CL-AC']==='1',gateway:h['X-CL-Local']==='0',profile:h['X-CL-Profile']};
   until=Date.now()+120000
  }
  if(path==='update'){
   pendingApp={...saved,version:'1.0.'+(Number(saved.version.split('.')[2])+1),slot:saved.slot==='A'?'B':'A'};
   until=Date.now()+180000
  }
  if(['restart','network','update'].includes(path)){go('restart');return {restart:true}}
  throw Error('未知操作')
 }
 }
})();
