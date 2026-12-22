"""Feed the controller actual firmware-generated reports, using SDK stubs only."""
from pathlib import Path
import subprocess, re, shutil, tempfile, json, sys
from unittest.mock import patch
sys.path.insert(0,str(Path(__file__).resolve().parent))
from sweep_test import Clock, drive, report
from sweep import Board
from sweep_core import Sweep
base=Path(__file__).resolve().parent
driver=r'''
#define main tests_main
#include "core_test.c"
#undef main
int main(void){
    fake_why=ESP_RST_POWERON;
    fake_list.num=2;
    memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
    fake_list.sta[0].rssi=-44;fake_list.sta[1].rssi=-35;
    assert(boot()==1);
    // Seed a persisted AC profile in stub NVS, then forbid any NVS writes by the sweep.
    if(!network.ac || network.profile!=PROFILE_PACE){
        network_t ac_init=network;
        ac_init.profile=PROFILE_PACE;ac_init.legacy=0;ac_init.ht40=0;ac_init.ac=1;
        assert(stage_network(&ac_init)==ESP_OK);
        assert(boot()==1&&trying_network());
        assert(keep_network()==ESP_OK);
        assert(boot()==1&&!trying_network());
    }
    assert(network.ac&&protocol_bits==52&&network.profile==PROFILE_PACE);
    assert(applied.static_rx_buf_num==30&&applied.dynamic_rx_buf_num==80&&applied.dynamic_tx_buf_num==40&&applied.rx_ba_win==30);
    int saved_commits=commits;
    char op[10],mode[16],profile[16],id[18],nonce[14];
    unsigned delta=0;
    while(scanf("%9s %u",op,&delta)==2){
        now_us+=(int64_t)delta*1000;
        if(!strcmp(op,"get")){
            sample(0,&(sample_cache_t){0});
            httpd_req_t req=request("/report.json");req.user_ctx=&netif;
            used=0;assert(state_get(&req)==ESP_OK);
            printf("JSON %s\n",response);
        }else{
            assert(scanf("%15s %15s %17s %13s",mode,profile,id,nonce)==4);
            httpd_req_t p=request("/lab");p.code=NULL;
            p.step_label=id;p.mode_label=mode;p.profile=profile;p.boot_label=nonce;
            assert(post(&p)==200&&timer_active);
            printf("JSON %s\n",response);
            now_us=timer_at;alarm_cb(NULL);fake_why=ESP_RST_SW;
            assert(boot()==1);
            assert(applied.static_rx_buf_num==tuning[network.profile].rx_static);
            assert(width_result==(network.ht40?WIFI_BW40:WIFI_BW20));
        }
        fflush(stdout);
    }
    assert(!lab_id()[0]&&!timer_active&&!trying_network()&&network.profile==PROFILE_PACE);
    assert(network.ac&&!network.legacy&&!network.ht40&&protocol_bits==52&&commits==saved_commits);
    return 0;
}
'''
class Adapter(Board):
    # Not an HTTP client: forward the production request fields via stdin, not sockets.
    def __init__(self,process,clock):
        super().__init__('mock')
        self.p,self.clock,self.prev=process,clock,clock()
    def exchange(self,path,headers=None):
        delta=int((self.clock()-self.prev)*1000)
        self.prev=self.clock()
        if not headers:
            assert path=='/report.json'
            row='get '+str(delta)
        else:
            assert path=='/lab' and headers['X-CL-Action']=='local' and headers['Origin']=='http://192.168.50.1'
            assert 'X-CL-Code' not in headers and headers['X-CL-Boot'].isdigit()
            row='set %d '%delta+' '.join(headers['X-CL-'+k] for k in ('Mode','Profile','Step','Boot'))
        self.p.stdin.write(row+'\n');self.p.stdin.flush()
        for line in self.p.stdout:
            if line.startswith('JSON '):
                return json.loads(line[5:])
        raise AssertionError('mock firmware stopped')

with tempfile.TemporaryDirectory() as tmp:
    t=Path(tmp)
    for f in ('ap.c','cl.h','console.c','journal.c','journal.h','model.c','model.h',
              'radio_stats.c','radio_stats.h','report.c','settings.c','update.c'):
        shutil.copy2(base.parent/'main'/f,t/f)
    for f in ('mock_idf.h','core_test.c'):shutil.copy2(base/f,t/f)
    for p in list(t.iterdir()):
        for inc in re.findall(r'^#include "([a-zA-Z0-9_/]+[.][hc])"',p.read_text(),re.M):
            q=t/inc
            if not q.exists():q.parent.mkdir(parents=True,exist_ok=True);q.touch()
    (t/'device.c').write_text(driver)
    subprocess.run(['cc','-std=gnu11','-I.','-O1','-g','-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all','device.c','-o','device'],cwd=t,check=True)
    with patch('sweep.adapter',return_value='mock'),subprocess.Popen(
            [str(t/'device')],stdin=subprocess.PIPE,stdout=subprocess.PIPE,text=True,cwd=t) as p:
        c=Clock();b=Adapter(p,c)
        a=b.read()
        assert a['version']=='1.0.0' and a['radioReason']=='ok' and a['rawSide']==0
        assert len(a['stations'])==2 and not a['labId']
        assert a['profile']=='pace' and a['ac'] and not a['legacy'] and not a['ht40'] and a['protocols']==52 and a['width']==20
        assert a['buffers']==dict(staticRx=30,dynamicRx=80,dynamicTx=40,rxBA=30)
        for plan,count in [('current',3),('full',27)]:
            s=Sweep(b,b.read(),t,c)
            s.control(dict(op='start',client='0102030405060708',plan=plan))
            v=drive(s,c,b)
            assert v['restored'] and v['phase']=='done' and v['verified']==count,v
            doc=report(s)
            assert doc['recorded']==count
            assert {r['profile'] for r in doc['rounds']}==(
                {'pace'} if plan=='current' else {'stock','balanced','burst'})
            assert {r['mode'] for r in doc['rounds']}==(
                {'ac'} if plan=='current' else {'mixed','legacy','ht40'})
            for key in ('initial','final'):
                state=doc['info'][key]
                assert state['profile']=='pace' and state['ac'] and state['protocols']==52
        p.stdin.close()
        assert p.wait(timeout=5)==0
        print('PASS 3 pace AC + 27 matrix rounds with pace AC restoration and zero extra NVS commits: real C state_get/lab_post/boot code and Python controller, simulated SDK and time')
