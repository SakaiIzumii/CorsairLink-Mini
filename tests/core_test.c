#include "mock_idf.h"
// Production sources, unchanged. Empty target-only SDK headers are provided by run.py.
#include "model.c"
#include "radio_stats.c"
#include "report.c"
#include "update.c"
#include "settings.c"
#include "journal.c"
#include "ap.c"
#include "console.c"
const char page[] = "<html></html>";

static const uint8_t m1[6]={0,1,2,3,4,5},m2[6]={1,2,3,4,5,6};
static const char *ip1="192.168.50.2",*ip2="192.168.50.3";
static httpd_req_t request(const char*uri){
 static char label[12];
 snprintf(label,sizeof label,"%u",(unsigned)current_boot());
 return (httpd_req_t){.boot_label=label,.uri=uri,.host=CL_HOST,.origin="http://" CL_HOST,.action="local",
 .ssid="RoadTest",.ch="157",.profile="burst",.local="1",.legacy="1",.ht40="0",.mime="application/octet-stream",
 .max_read=313,.loss_at=SIZE_MAX};
}
static int post(httpd_req_t *r){
 used=0;r->status=0;r->read_pos=0;action_post(r);return r->status;
}
static int boot(void){
 timer_active=false;timer_bad=false;deadline=0;restarting=false;radio_started=0;
 router_option=1;band_result=0;width_result=0;protocol_bits=116;now_us=1000000;mutex=0;
 simulate_boot=true;
 int result=setjmp(exit_app);
 if(!result)app_main();
 simulate_boot=false;
 assert(!mutex&&open_nvs==0);
 return result;
}

static void formats(void){
 assert(valid_network(&defaults));
 network_t n=defaults;
 for(unsigned i=0;i<256;i++){
  n.channel=(uint8_t)i;
  assert(valid_network(&n)==(i==149||i==153||i==157||i==161));
 }
 n=defaults;memset(n.ssid,'A',sizeof(n.ssid));assert(!valid_network(&n));
 n=defaults;n.ssid[0]=0;assert(!valid_network(&n));
 n=defaults;strcpy(n.password,"short");assert(!valid_network(&n));
 n=defaults;n.legacy=2;assert(!valid_network(&n));
 n=defaults;n.legacy=0;n.ht40=1;assert(!valid_network(&n));
 n.legacy=1;assert(valid_network(&n));n.ht40=2;assert(!valid_network(&n));
 n=defaults;n.profile=PROFILE_COUNT;assert(!valid_network(&n));
 n=defaults;n.local_only=2;assert(!valid_network(&n));
 n=defaults;n.format=0;assert(!valid_network(&n));
 for(unsigned i=0;i<PROFILE_COUNT;i++){
  const tuning_t *t=tuning+i;
  assert(t->rx_ba<=t->rx_static&&t->rx_static<=t->rx_dynamic&&t->tx_dynamic>=t->rx_ba);
 }
 assert(version_newer("0.3.10","0.3.9"));assert(version_newer("1.0.0","0.999.999"));
 assert(!version_newer("0.3.0","0.3.0"));assert(!version_newer("0.2.3","0.3.0"));
 const char*bad[]={"",NULL,"1","1.1","-1.1.0","01.0.0","2.03.0","1.0.00","2.0.0.0","1.0.0rc","1234.0.0","1.0.1000"};
 for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++)assert(!version_newer(bad[i],"0.3.0"));
 puts("PASS channels, field limits, buffer invariants and numeric release ordering");
}
static void timeline(void){
 metrics_t m;warm_t w={0};
 recorder_init(&m,&w,false,101,&defaults);
 joined(&m,10,m1);joined(&m,20,m1);assert(m.count==1&&m.ever==1);
 leased(&m,30,m1,ip1);leased(&m,40,m1,ip1);assert(m.assigned==1&&m.events_total==2);
 joined(&m,50,m2);assert(m.session.two==50);
 left(&m,60,m1,4);leased(&m,70,m2,ip2);assert(m.assigned==1&&!m.session.paired);
 joined(&m,80,m1);leased(&m,90,m1,ip1);assert(m.session.paired==90&&m.ever==3);
 assert(m.stations[0].id==3&&m.stations[1].id==2);
 reading_t r[2]={{.rssi=-40,.phy=116},{.rssi=-57,.phy=20}};
 memcpy(r[0].mac,m2,6);memcpy(r[1].mac,m1,6);
 record_sample(&m,100,r,2,121000,78000,45000,7);
 assert(m.stations[0].rssi==-57&&m.stations[1].rssi==-40);
 record_sample(&m,2100,NULL,-1,114000,78000,41000,99999);
 assert(!m.stations[1].rssi&&m.read_errors==1&&m.late_samples==1&&m.points[1].lag==UINT16_MAX);
 assert(mark_event(&m,2300)&&!mark_event(&m,3799)&&mark_event(&m,3800));
 recorder_sync(&m,&w,4000);
 recorder_init(&m,&w,true,102,&defaults);assert(w.latest[1].boot==101&&w.latest[1].markers==2);
 for(unsigned i=103;i<=107;i++)recorder_init(&m,&w,true,i,&defaults);
 assert(w.latest[3].boot==104);
 w.latest[0].channel=1;recorder_init(&m,&w,true,108,&defaults);assert(!w.latest[1].boot);
 recorder_init(&m,&w,false,109,&defaults);assert(!w.latest[1].boot);
 assert(mark_event(&m,UINT32_MAX-2000)&&mark_event(&m,400));
 stopped(&m,900);assert(!m.count&&!m.assigned);
 puts("PASS join/lease deduplication, reconnect IDs, signal matching, gaps, marker limits and RTC retention");
}
static void captures(void){
 metrics_t m;warm_t w={0};reading_t a={.rssi=-50,.phy=116};memcpy(a.mac,m1,6);
 recorder_init(&m,&w,false,0x10,&defaults);
 for(unsigned i=1;i<=2;i++){
  record_sample(&m,2000*i,&a,1,172032,163840,142000,8);
  if(i==1)assert(!m.count);
 }
 assert(m.count==1&&m.syncs==1&&!m.assigned&&!strcmp(m.events[0].name,"seen"));
 joined(&m,4020,m1);leased(&m,4060,m1,ip1);assert(m.ever==1&&m.assigned==1);
 for(unsigned i=3;i<=9;i++)record_sample(&m,2000*i,&a,1,172032,163840,142000,8);
 assert(mark_event(&m,19000));
 assert(m.clips[0].before==6&&m.clips[0].after==0&&m.clips[0].weakest_dbm==-50);
 a.rssi=-80;record_sample(&m,20000,&a,1,120832,110000,75000,10);
 assert(m.auto_total==1&&!strcmp(m.clips[4].kind,"weak")&&m.clips[4].value==80);
 record_sample(&m,22000,&a,1,121000,110000,75000,200);assert(m.auto_total==2);
 record_sample(&m,24000,NULL,-1,122000,110000,75000,220);assert(m.auto_total==2&&m.count==1);
 a.rssi=-74;record_sample(&m,26000,&a,1,123000,110000,75000,16);
 record_sample(&m,28000,&a,1,124000,110000,75000,10);
 clip_t c=m.clips[0];
 assert(c.closed&&c.after==4&&c.weakest_id==1&&c.weakest_dbm==-80&&c.lowest_heap==118);
 assert(c.missed==1&&c.worst_lag==220&&m.clips[4].closed);
 for(unsigned i=15;i<200;i++)record_sample(&m,2000*i,&a,1,145000,110000,75000,15);
 assert(m.clips[0].at==19000&&m.clips[0].weakest_dbm==-80&&m.auto_total==2);
 a.rssi=-55;record_sample(&m,400000,&a,1,146000,110000,75000,15);
 a.rssi=-76;record_sample(&m,402000,&a,1,146000,110000,75000,15);assert(m.auto_total==3);
 record_sample(&m,404000,NULL,0,146000,110000,75000,15);
 record_sample(&m,406000,NULL,0,146000,110000,75000,15);
 assert(m.count==1&&m.assigned==1);
 record_sample(&m,408000,NULL,-1,146000,110000,75000,15);
 assert(m.count==1&&m.stations[0].misses==0);
 for(unsigned i=0;i<3;i++)record_sample(&m,410000+2000*i,NULL,0,146000,110000,75000,15);
 assert(!m.count&&!m.assigned&&m.syncs==2&&!m.session.drops&&m.auto_total==4);
 assert(!strcmp(m.clips[7].kind,"absent"));
 for(unsigned i=0;i<80;i++){
  joined(&m,420000+2000*i,m1);left(&m,420100+2000*i,m1,i);
 }
 assert(m.auto_total==84&&m.session.drops==80&&m.clips[0].at==19000);
 for(unsigned i=4;i<12;i++)assert(!strcmp(m.clips[i].kind,"leave")&&m.clips[i].value>=72);
 recorder_init(&m,&w,false,12,&defaults);joined(&m,UINT32_MAX-18000,m1);
 record_sample(&m,UINT32_MAX-9000,&a,1,145000,110000,75000,15);
 assert(mark_event(&m,UINT32_MAX-3200));
 record_sample(&m,UINT32_MAX-1000,&a,1,145000,110000,75000,15);
 record_sample(&m,1300,&a,1,145000,110000,75000,15);
 record_sample(&m,5100,&a,1,145000,110000,75000,15);
 assert(m.clips[0].closed&&m.clips[0].before==1&&m.clips[0].after==2);
 assert(m.auto_total==1&&m.clips[4].value==76);
 // Original metrics have their original budget. Two fixed bins arrays share
 // 1.5 KiB; on the target the measurement block must stay below 8 KiB total.
 assert(sizeof(metrics_t)-sizeof(link_diag_t)<7168 && sizeof(link_diag_t)<=1536);
 assert(sizeof(metrics_t)<=8192 && sizeof(link_bin_t)==20);
 puts("PASS 12s/8s capture windows, automatic weak/late/leave, bounded retention, clock wrap, missing-event reconciliation");
}

static void application(void){
 assert(boot()==1&&registered==11&&valid_slot()&&band_result==WIFI_BAND_MODE_5G_ONLY&&width_result==WIFI_BW20);
 assert(radio.ap.authmode==WIFI_AUTH_WPA2_PSK&&radio.ap.pairwise_cipher==WIFI_CIPHER_TYPE_CCMP);
 assert(radio.ap.beacon_interval==100&&radio.ap.dtim_period==1&&radio.ap.channel==149);
 assert(applied.static_rx_buf_num==25&&applied.rx_ba_win==25&&router_option==1);
 httpd_req_t r=request("/restart");
 r.origin=NULL;assert(post(&r)==403&&!timer_active);
 r=request("/restart");assert(post(&r)==200&&timer_active&&timer_at-now_us==1500000);
 assert(post(&r)==400);int before=restarts;alarm_cb(NULL);assert(restarts==before+1);
 now_us+=20000000;fake_why=ESP_RST_SW;assert(boot()==1&&warm.latest[1].boot!=0);
 r=request("/revert");assert(post(&r)==400&&!timer_active);
 r=request("/network");r.boot_label=NULL;assert(post(&r)==400&&!timer_active);
 r=request("/network");r.origin=NULL;assert(post(&r)==403&&!timer_active);
 r=request("/network");assert(!r.code);
 r.ch="405";assert(post(&r)==400&&!timer_active);
 r.ch="157";r.profile="v";assert(post(&r)==400&&!timer_active);
 r.profile="burst";r.ssid="bad name";assert(post(&r)==400);r.ssid="RoadTest";
 r.pwd="short";assert(post(&r)==400);r.pwd=NULL;
 store_error=true;assert(post(&r)==400);store_error=false;
 timer_bad=true;assert(post(&r)==500&&!nvs_store[4].size);timer_bad=false;
 assert(post(&r)==200&&timer_active&&nvs_store[4].size);
 defer_band=true;
 assert(boot()==1&&trying_network()&&router_option==0&&protocol_bits==20);
 assert(applied.static_rx_buf_num==22&&applied.dynamic_tx_buf_num==48&&applied.rx_ba_win==22);
 assert(!strcmp(network.password,CL_WIFI)&&network.channel==157&&!nvs_store[4].size);
 assert(remaining()>=119&&timer_active);
 r=request("/restart");assert(post(&r)==400);
 r=request("/keep");now_us=timer_at-1000000;assert(post(&r)==400&&timer_active);
 now_us=timer_at;alarm_cb(NULL);
 assert(boot()==1&&!trying_network()&&network.channel==149&&network.profile==PROFILE_REALTIME);
 r=request("/network");r.pwd="replacement9";now_us+=5000000;
 assert(post(&r)==200&&boot()==1);
 r=request("/keep");assert(post(&r)==200&&!timer_active&&!trying_network());
 assert(boot()==1&&network.channel==157&&!strcmp(network.password,"replacement9"));
 assert(stage_network(&network)==ESP_ERR_INVALID_ARG);
 network_t change=network;change.channel=161;change.profile=PROFILE_STOCK;assert(!stage_network(&change));
 assert(boot()==1&&trying_network()&&network.channel==161&&applied.static_rx_buf_num==10);
 assert(boot()==1&&!trying_network()&&network.channel==157);
 assert(!stage_network(&change)&&boot()==1&&trying_network());
 r=request("/keep");store_error=true;assert(post(&r)==500&&timer_active);store_error=false;
 assert(boot()==1&&network.channel==157);
 assert(!stage_network(&change));bad_channel=1;assert(boot()==2&&wifi_stop_count>0);
 bad_channel=0;assert(boot()==1&&!trying_network()&&network.channel==157);
 bad_channel=1;assert(boot()==2);bad_channel=0;assert(boot()==1&&recovery_mode()&&network.channel==149&&network.profile==PROFILE_STOCK);
 assert(!strcmp(network.password,"replacement9"));assert(!stage_network(&network));assert(!cancel_network());
 assert(boot()==1&&network.channel==157);
 net_down=1;assert(boot()==2);assert(boot()==0);net_down=0;
 memset(nvs_store,0,sizeof(nvs_store));nvs_set_blob(11,"saved",&defaults,74);
 assert(boot()==1&&network.profile==PROFILE_STOCK);nvs_store[2].raw[73]=1;
 assert(boot()==1&&network.profile==PROFILE_REALTIME);
 startup_error=true;assert(boot()==0);startup_error=false;
 assert(boot()==1);assert(open_nvs==0);
 unsigned moves=retune_calls;bad_channel=1;retune_allowed=true;
 assert(boot()==1&&retune_calls==moves+1&&!bad_channel);retune_allowed=false;
 bad_channel=1;fake_list.num=1;
 assert(boot()==2&&retune_calls==moves+1);fake_list.num=0;bad_channel=0;
 assert(boot()==1&&recovery_mode());assert(boot()==1&&!recovery_mode());
 router_problem=true;assert(boot()==2);router_problem=false;
 assert(boot()==1&&recovery_mode());assert(boot()==1&&!recovery_mode());
 puts("PASS idle-only correction of a wrong startup channel and DHCP router option read-back");
 puts("PASS real boot paths with mocked SDK: band, queue profiles, deferred start, legacy, DHCP, controls, one-shot rollback, saved config, recovery and NVS errors");
}
static void store_v4(const char *key, const network_t *n){
 network_t old=*n;old.format=4;
 assert(!nvs_set_blob(11,key,&old,79));
}
static void performance_test(void){
 memset(nvs_store,0,sizeof nvs_store);
 network_t original=defaults;
 original.profile=PROFILE_BALANCED;original.local_only=1;
 original.channel=153;original.legacy=0;strcpy(original.ssid,"Mine");
 store_v4("saved4",&original);network_t v4=original;v4.format=4;
 int c=commits;
 fake_why=ESP_RST_POWERON;tx_cap=72;tx_set_count=0;
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&!tx_set_count&&data.tx_limit==72);
 assert(!strcmp(network.ssid,"Mine")&&network.local_only&&network.channel==153);
 assert(network.legacy&&!network.ht40&&network.profile==PROFILE_REALTIME&&protocol_bits==20);
 assert(applied.static_rx_buf_num==25&&applied.dynamic_tx_buf_num==40&&applied.dynamic_rx_buf_num==64&&applied.rx_ba_win==25);
 assert(commits==c&&!nvs_store[3].size&&!memcmp(&v4,nvs_store[5].raw,79));
 slot_state=ESP_OTA_IMG_VALID;
 tx_cap=84;
 assert(boot()==1&&data.tx_before==84&&data.tx_limit==80&&tx_set_count==1);
 cap_get_failure=1;assert(boot()==1&&!data.tx_limit&&tx_set_count==1);cap_get_failure=0;
 cap_set_failure=1;assert(boot()==1&&data.tx_limit==80);cap_set_failure=0;
 fake_why=ESP_RST_TASK_WDT;
 assert(boot()==1&&recovery_mode()&&network.profile==PROFILE_STOCK);
 fake_why=ESP_RST_POWERON;
 assert(boot()==1&&network.profile==PROFILE_REALTIME);
 assert(!stage_network(&original)&&boot()==1&&trying_network()&&!network.legacy);
 assert(!keep_network()&&boot()==1&&network.profile==PROFILE_BALANCED&&!network.legacy);
 assert(!memcmp(&v4,nvs_store[5].raw,79));
 puts("PASS 051 -> 080 no-mutation migration, 25/64/40/25 a/n, power guard/failures, crash recovery, explicit overrides");
}
static void ht40_test(void){
 unsigned initial_wide_attempts=wide_attempts;
 memset(nvs_store,0,sizeof nvs_store);
 memset(mem_log,0,sizeof mem_log);
 fake_why=ESP_RST_POWERON;defer_band=false;
 // Use the exact 78-byte legacy layout, not a serialized v4 struct.
 unsigned char v3[78]={0};
 memcpy(v3,"RoadTest",9);memcpy(v3+32,"migrated9",10);
 v3[73]=157;v3[74]=PROFILE_BURST;v3[75]=1;v3[76]=1;v3[77]=3;
 assert(!nvs_set_blob(11,"saved3",v3,sizeof v3));
 mock_record orig[14];memcpy(orig,nvs_store,sizeof orig);
 int count=commits;
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&!trying_network()&&logbook->paused&&remaining()>=179);
 assert(!network.ht40&&network.legacy&&network.local_only&&network.profile==PROFILE_BURST&&network.channel==157);
 assert(!strcmp(network.ssid,"RoadTest")&&!strcmp(network.password,"migrated9"));
 assert(width_result==WIFI_BW20&&protocol_bits==20&&!router_option);
 httpd_req_t r=request("/network");r.ht40="1";
 assert(post(&r)==400&&!strcmp(response,"trial"));
 httpd_req_t accept=request("/accept");
 assert(!accept.code&&post(&accept)==200&&!updating()&&!logbook->paused);
 assert(!memcmp(orig,nvs_store,sizeof orig)&&commits==count);
 r.boot_label="000";assert(post(&r)==400&&!timer_active);
 r=request("/network");assert(!r.code);now_us+=3000000;
 r.ht40=NULL;assert(post(&r)==400);r.ht40="2";assert(post(&r)==400);
 r.ht40="10";assert(post(&r)==400);
 r.ht40="1";r.legacy="0";assert(post(&r)==400&&!timer_active);r.legacy="1";
 assert(post(&r)==200&&timer_active&&nvs_store[4].size==80);
 narrow_width=true;
 assert(boot()==1&&trying_network()&&network.ht40&&logbook->paused&&remaining()>=119);
 assert(!nvs_store[4].size&&width_result==WIFI_BW20);
 httpd_req_t k=request("/keep");
 assert(post(&k)==400&&!strcmp(response,"radio-width")&&timer_active&&!nvs_store[3].size);
 httpd_req_t revert=request("/revert");revert.boot_label="0";assert(post(&revert)==400&&timer_active);
 revert=request("/revert");revert.origin=NULL;assert(post(&revert)==403&&timer_active);
 revert=request("/revert");assert(post(&revert)==200&&timer_active&&timer_at-now_us==1500000);
 assert(post(&k)==400&&post(&revert)==400&&timer_active);
 now_us=timer_at;alarm_cb(NULL);narrow_width=false;
 assert(boot()==1&&!trying_network()&&!network.ht40&&network.legacy&&!nvs_store[3].size);
 r=request("/network");r.ht40="1";
 assert(post(&r)==200);fail_width=true;assert(boot()==2);fail_width=false;
 assert(boot()==1&&!trying_network()&&!network.ht40);
 r=request("/network");r.ht40="1";assert(post(&r)==200);defer_band=true;
 assert(boot()==1&&trying_network()&&network.ht40&&width_result==WIFI_BW40&&wide_attempts==initial_wide_attempts+3);
 assert(secondary_number(149,WIFI_SECOND_CHAN_ABOVE)==153);
 assert(secondary_number(153,WIFI_SECOND_CHAN_BELOW)==149);
 assert(secondary_number(157,WIFI_SECOND_CHAN_ABOVE)==161);
 assert(secondary_number(161,WIFI_SECOND_CHAN_BELOW)==157);
 readback_t observation;
 k=request("/keep");
 assert(!strcmp(read_radio(&observation),"ok")&&!secondary_number(157,WIFI_SECOND_CHAN_NONE));
 side_result=WIFI_SECOND_CHAN_BELOW;
 assert(!strcmp(read_radio(&observation),"side")&&post(&k)==400&&!strcmp(response,"radio-side")&&timer_active);
 httpd_req_t get=request("/report.json");get.user_ctx=&netif;used=0;
 assert(state_get(&get)==ESP_OK&&strstr(response,"\"rawSide\":2")&&strstr(response,"\"radioReason\":\"side\""));
 assert(!strstr(response,"migrated9"));
 side_result=WIFI_SECOND_CHAN_ABOVE;protocol_bits=116;
 assert(post(&k)==400&&!strcmp(response,"radio-protocol")&&timer_active);protocol_bits=20;
 bad_channel=1;assert(post(&k)==400&&timer_active);bad_channel=0;
 assert(post(&k)==200&&!timer_active&&!trying_network()&&!logbook->paused);
 assert(nvs_store[3].size==80&&!memcmp(nvs_store[0].raw,v3,78));
 assert(boot()==1&&network.ht40&&network.legacy&&network.local_only&&width_result==WIFI_BW40);
 assert(!strcmp(network.password,"migrated9")&&network.profile==PROFILE_BURST);
 r=request("/mark");assert(post(&r)==200);now_us+=2000000;sample(7,&(sample_cache_t){0});
 assert(logbook->count==1&&(logbook->list[0].flags&8));
 assert(boot()==1&&logbook->count==1&&!logbook->current);
 r=request("/report.json");r.user_ctx=&netif;used=0;
 assert(!state_get(&r)&&!strstr(response,"migrated9")&&!strstr(response,"RoadTest"));
 FILE *fp=fopen("wide.json","w");assert(fp);fputs(response,fp);fclose(fp);
 fake_why=ESP_RST_SW;fail_width=true;assert(boot()==2);
 assert(boot()==1&&recovery_mode()&&!network.legacy&&!network.ht40&&width_result==WIFI_BW20);
 fail_width=false;assert(boot()==1&&network.ht40);
 nvs_store[3].raw[78]=2;side_result=WIFI_SECOND_CHAN_NONE;
 assert(boot()==1&&!network.ht40&&network.legacy&&!strcmp(network.ssid,"RoadTest"));
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 fake_why=ESP_RST_POWERON;defer_band=false;
 assert(boot()==1&&!network.ht40&&network.legacy&&width_result==WIFI_BW20&&!logbook->count);
 puts("PASS 0.3 settings migration, PIN-free accept, HT40 pairing, trial/timeout, readback gates, save, cold history & recovery");
}
static void lab_test(void){
 fake_why=ESP_RST_POWERON;fake_list.num=2;
 assert(boot()==1&&!trying_network()&&!lab_id()[0]);
 int saved_commits=commits;
 network_t original=network;
 char boot_num[16];snprintf(boot_num,sizeof boot_num,"%u",current_boot());
 httpd_req_t cmd=request("/lab");cmd.boot_label=boot_num;cmd.step_label="abcdef0123456789";cmd.mode_label="ht40";
 assert(!cmd.code);now_us+=4000000;
 cmd.origin="http://other";assert(post(&cmd)==403);cmd.origin="http://" CL_HOST;
 cmd.mode_label="bad";assert(post(&cmd)==400);cmd.mode_label="ht40";
 cmd.step_label="x";assert(post(&cmd)==400);cmd.step_label="abcdef0123456789";
 cmd.boot_label="000";assert(post(&cmd)==400);cmd.boot_label=boot_num;
 fake_list.num=3;assert(post(&cmd)==400);fake_list.num=2;
 timer_bad=true;assert(post(&cmd)==500&&!step.magic&&!timer_active);timer_bad=false;
 assert(post(&cmd)==200&&timer_active&&step.magic);
 alarm_cb(NULL);fake_why=ESP_RST_SW;
 assert(boot()==1&&trying_network()&&logbook->paused&&network.ht40&&network.profile==PROFILE_BURST);
 assert(!strcmp(lab_id(),cmd.step_label)&&remaining()==240&&current_boot()&&timer_active);
 assert(!strcmp(network.ssid,original.ssid)&&!strcmp(network.password,original.password));
 assert(network.channel==original.channel&&network.local_only==original.local_only&&!step.magic);
 httpd_req_t get=request("/report.json");get.user_ctx=&netif;used=0;
 assert(!state_get(&get)&&strstr(response,"\"lab\":240")&&strstr(response,"\"labId\":\"abcdef0123456789\""));
 assert(strstr(response,"\"trial\":0")&&strstr(response,"\"canUpdate\":false")&&!strstr(response,CL_ADMIN));
 for(int i=0;i<6;i++){
    const char *path[]={"/network","/keep","/update","/restart","/mark","/revert"};
    httpd_req_t r=request(path[i]);
    assert(post(&r)==400&&timer_active);
 }
 assert(post(&cmd)==400); // stale boot
 snprintf(boot_num,sizeof boot_num,"%u",current_boot());
 assert(post(&cmd)==400); // duplicate step
 cmd.mode_label="legacy";cmd.profile="stock";cmd.step_label="12345678abcd0000";
 assert(post(&cmd)==200);alarm_cb(NULL);
 assert(boot()==1&&network.legacy&&!network.ht40&&network.profile==PROFILE_STOCK&&remaining()==240);
 snprintf(boot_num,sizeof boot_num,"%u",current_boot());cmd.mode_label="restore";fake_list.num=1;
 cmd.step_label="0000000000000000";assert(post(&cmd)==400);
 cmd.step_label=lab_id();assert(post(&cmd)==200);alarm_cb(NULL);
 assert(boot()==1&&!timer_active&&!trying_network()&&!memcmp(&network,&original,sizeof network));
 fake_list.num=2;cmd.step_label="1111222233334444";cmd.mode_label="mixed";
 snprintf(boot_num,sizeof boot_num,"%u",current_boot());
 assert(post(&cmd)==200);fake_why=ESP_RST_POWERON;assert(boot()==1&&!trying_network()&&!step.magic);
 fake_why=ESP_RST_SW;assert(post(&cmd)==200);step.inverse_mode=0;
 assert(boot()==1&&!trying_network());assert(post(&cmd)==200);
 assert(boot()==1&&trying_network());now_us=timer_at;alarm_cb(NULL);
 assert(boot()==1&&!trying_network()&&!memcmp(&network,&original,sizeof network));
 snprintf(boot_num,sizeof boot_num,"%u",current_boot());cmd.mode_label="ht40";
 assert(post(&cmd)==200);fail_width=true;assert(boot()==2);fail_width=false;
 assert(boot()==1&&!trying_network()&&!memcmp(&network,&original,sizeof network));
 assert(commits==saved_commits&&!nvs_store[4].size);
 fake_list.num=0;fake_why=ESP_RST_POWERON;
 puts("PASS lab step RTC-only, 2-client guard, stale boot, restored defaults, timer, cold reset, boot failure and no NVS writes");
}

static void documents(void){
 int initial_commits=commits;
 wifi_event_ap_staconnected_t join={0};
 ip_event_assigned_ip_to_client_t client={.esp_netif=&netif};
 fake_list.num=4;uint8_t mac[6]={3,4,5,6,7,8};
 for(int i=0;i<4;i++){
  mac[5]=(uint8_t)(8+i);memcpy(join.mac,mac,6);memcpy(client.mac,mac,6);memcpy(fake_list.sta[i].mac,mac,6);
  fake_list.sta[i].rssi=-45-i;fake_list.sta[i].phy_11n=1;
  snprintf(client.ip.string,16,"192.168.50.%d",i+2);
  event_cb(&netif,WIFI_EVENT,WIFI_EVENT_AP_STACONNECTED,&join);
  now_us+=200000;event_cb(&netif,IP_EVENT,IP_EVENT_ASSIGNED_IP_TO_CLIENT,&client);
 }
 assert(data.count==4&&data.assigned==4&&data.session.paired>data.session.two);
 httpd_req_t r=request("/mark");
 for(int i=0;i<180;i++){now_us+=2000000;sample(7,&(sample_cache_t){0});assert(post(&r)==200);}
 assert(data.tx_count==CL_TX_RING);
 assert(logbook->list[0].reserved==EVIDENCE_TAG&&logbook->list[0].points==TX_LOG_START-PERF_POINTS);
 tx_log_t saved;
 memcpy(&saved,&logbook->list[0].point[TX_LOG_START],sizeof saved);
 assert(saved.limit==80&&!saved.valid&&saved.at>0);
 assert(commits==initial_commits&&post(&r)==400);
 assert(logbook->writes>1 && logbook->writes<=12 && logbook->current);
 for(int i=0;i<2;i++){
  used=0;r=request(i?"/report.json":"/state");r.user_ctx=i?&netif:NULL;
  assert(!state_get(&r)&&r.status==200&&used>3000&&!strstr(response,CL_ADMIN)&&!strstr(response,CL_WIFI));
  assert((strstr(response,ip1)!=NULL)==!i);
  FILE *fp=fopen(i?"shared.json":"state.json","w");assert(fp);assert(fwrite(response,1,used,fp)==used);fclose(fp);
 }
 assert(!mutex);
 puts("PASS 180 samples with no network setting commits, ring wrap, actual chunked status and redacted report");
}

static void save_now(metrics_t *x,uint32_t t,int expected) {
 assert(journal_prepare(x,t));
 int e=journal_save();
 assert(e==expected);
 journal_finish(e,7);
}
static void realtime_migration(void){
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 fake_why=ESP_RST_POWERON;fake_list.num=0;
 network_t previous=defaults;
 previous.channel=153;previous.profile=PROFILE_TURBO;previous.local_only=1;
 strcpy(previous.ssid,"Home060");
 network_t pending=previous;pending.channel=161;
 store_v4("saved6",&previous);
 store_v4("pending6",&pending);
 mock_record original[14];memcpy(original,nvs_store,sizeof original);
 int start=commits;
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&!trying_network()&&network.profile==PROFILE_REALTIME);
 network_t migrated=previous;migrated.profile=PROFILE_REALTIME;
 assert(!memcmp(&network,&migrated,sizeof migrated));
 assert(applied.dynamic_tx_buf_num==40&&width_result==WIFI_BW20&&protocol_bits==20);
 assert(!memcmp(original,nvs_store,sizeof original)&&commits==start);
 slot_state=ESP_OTA_IMG_VALID;
 assert(boot()==1&&!trying_network()&&!memcmp(&network,&migrated,sizeof migrated));
 // The initial 0.6 preset migrates in RAM; an explicit user choice in 0.8 wins.
 assert(!stage_network(&previous)&&boot()==1&&trying_network()&&network.profile==PROFILE_TURBO);
 assert(!slot_for("pending10")->size&&!slot_for("saved10")->size);
 assert(boot()==1&&!trying_network()&&!memcmp(&network,&migrated,sizeof migrated));
 assert(!stage_network(&previous)&&boot()==1&&trying_network()&&!keep_network());
 for(int i=0;i<2;i++){
  assert(boot()==1&&!trying_network()&&!memcmp(&network,&previous,sizeof previous));
  assert(applied.dynamic_tx_buf_num==64&&slot_for("saved10")->size==sizeof previous);
  assert(!memcmp(&original[6],slot_for("saved6"),sizeof(mock_record)));
  assert(!memcmp(&original[7],slot_for("pending6"),sizeof(mock_record)));
 }
 fake_why=ESP_RST_TASK_WDT;
 assert(boot()==1&&recovery_mode()&&network.profile==PROFILE_STOCK);
 fake_why=ESP_RST_POWERON;
 assert(boot()==1&&!recovery_mode()&&network.profile==PROFILE_TURBO);
 memset(nvs_store,0,sizeof nvs_store);
 previous.ht40=1;
 store_v4("saved6",&previous);
 start=commits;
 side_result=WIFI_SECOND_CHAN_BELOW;
 assert(boot()==1&&!memcmp(&network,&previous,sizeof previous)&&width_result==WIFI_BW40);
 assert(!slot_for("saved10")->size&&commits==start);
 side_result=WIFI_SECOND_CHAN_NONE;
 previous.legacy=previous.ht40=0;
 store_v4("saved6",&previous);
 assert(boot()==1&&!memcmp(&network,&previous,sizeof previous)&&width_result==WIFI_BW20);
 assert(!slot_for("saved10")->size&&commits==start);
 memset(nvs_store,0,sizeof nvs_store);
 assert(boot()==1&&network.profile==PROFILE_REALTIME);
 puts("PASS 0.6 legacy 20 migration, pending/old keys unchanged, trial rollback, explicit turbo retained, watchdog, preserved HT40 and mixed");
}

static const interval_t *last_interval(const metrics_t *m){
 return &m->intervals[(m->interval_next+CL_FAST_RING-1)%CL_FAST_RING];
}
static void realtime_edges(void){
 metrics_t m;warm_t w={0};
 recorder_init(&m,&w,false,83,&defaults);
 radio_stats_t x={.valid=true,.ac_mask=6,.retry=UINT32_MAX-4,.done=UINT32_MAX-2,.success=UINT32_MAX-3};
 uint32_t t=UINT32_MAX-249;
 record_counters(&m,t,x,96*1024);
 x.retry+=8;x.done+=10;x.success+=9;
 record_counters(&m,t+=500,x,96*1024);
 assert(t==250&&last_interval(&m)->d.ms==500&&last_interval(&m)->d.retry==8);
 assert(last_interval(&m)->d.done==10&&last_interval(&m)->d.success==9);
 assert(mark_event(&m,t)&&m.clips[0].tx.pre.retry==8);
 x.ac_mask=4;x.retry+=9;
 record_counters(&m,t+=500,x,96*1024);
 assert(!last_interval(&m)->mask&&!last_interval(&m)->d.ms);
 x.retry+=13;record_counters(&m,t+=500,x,96*1024);
 assert(last_interval(&m)->d.retry==13&&m.clips[0].tx.mask==6);
 assert(!m.clips[0].tx.post.ms&&m.clips[0].tx.partial);
 x.retry=1;record_counters(&m,t+=500,x,96*1024);
 assert(!last_interval(&m)->mask&&!last_interval(&m)->d.retry&&m.peak_retry==13);
 x.valid=false;record_counters(&m,t+=500,x,96*1024);assert(!last_interval(&m)->mask);
 x.valid=true;record_counters(&m,t+=500,x,96*1024);assert(!last_interval(&m)->mask);
 x.retry+=600;record_counters(&m,t+=5000,x,96*1024);assert(!last_interval(&m)->mask);
 x.timeout+=310;x.no_mem+=350;record_counters(&m,t+=500,x,96*1024);
 assert(last_interval(&m)->partial&&last_interval(&m)->d.timeout==255&&last_interval(&m)->d.no_mem==255);
 assert(!m.auto_total);
 // Trigger at t=10s. A different category is held off for 20s, the same
 // category for 60s, even when the other marker's cooldown has expired.
 recorder_init(&m,&w,false,84,&defaults);
 joined(&m,10,m1);joined(&m,20,m2);
 x=(radio_stats_t){.valid=true,.ac_mask=6};
 for(t=0;t<=70000;t+=500){
  x.success+=5;
  if(t==1000||t==10000||t==69500||t==70000)x.retry+=96;
  if(t==29500||t==30000)x.no_mem++;
  record_counters(&m,t,x,96*1024);
  unsigned expected=(t>=10000)+(t>=30000)+(t>=70000);
  assert(m.auto_total==expected);
 }
 assert(!strcmp(m.clips[4].kind,"retry")&&!strcmp(m.clips[5].kind,"txerr")&&!strcmp(m.clips[6].kind,"retry"));
 assert(m.clips[4].tx.partial&&m.clips[6].tx.pre.retry==192);
 puts("PASS 500ms counter/clock wrap, mask changes, reset, read loss, stale intervals, saturation, two-client gate and cooldown");
}

static void realtime_json(const char *name){
 httpd_req_t req=request("/report.json");req.user_ctx=&netif;used=0;
 assert(!state_get(&req)&&!strstr(response,CL_ADMIN)&&!strstr(response,CL_WIFI)&&!strstr(response,ip1));
 FILE *out=fopen(name,"w");assert(out);
 assert(fwrite(response,1,used,out)==used&&!fclose(out));
}
static void realtime_test(void){
 realtime_migration();realtime_edges();
 assert(sizeof(trip_t)==996&&sizeof(evidence_t)==32&&TX_LOG_TAG==0x60&&EVIDENCE_TAG==0x70);
 for(unsigned n=0;n<=CL_CLIPS;n++){
  unsigned event_slots=24-2*(n<9?n:9),point_slots=(156-32*(n>9?n-9:0))/12;
  assert(event_capacity(n)==event_slots&&point_capacity(n)==point_slots);
  for(unsigned j=0;j<n;j++){
   size_t lo=evidence_offset(j),hi=lo+sizeof(evidence_t);
   assert((lo>=offsetof(trip_t,event)+event_slots*sizeof(log_event_t)&&hi<=offsetof(trip_t,clip))||
          (lo>=offsetof(trip_t,point)+point_slots*sizeof(log_point_t)&&hi<=offsetof(trip_t,point)+156));
   for(unsigned k=0;k<j;k++)assert(hi<=evidence_offset(k)||lo>=evidence_offset(k)+sizeof(evidence_t));
  }
 }
 // Byte-compatible 0.6 snapshot with a 13-point tail and NO 0.7 per-clip data.
 trip_t old={.magic=LOG_MAGIC,.serial=12,.trip=5,.boot=76,.up=30000,.channel=153,
             .profile=PROFILE_TURBO,.flags=1,.points=13,.reserved=0x60,.clips=1,.markers=1};
 old.clip[0]=(log_clip_t){.kind=7,.at=12000,.value=1,.complete=1,.weak=-58,.peer=1};
 for(unsigned j=0;j<13;j++)old.point[j]=(log_point_t){.at=(j+1)*2000,.heap=65,.valid=1,.weakest=-58,.clients=2};
 tx_log_t legacy={.at=28000,.retry=84,.done=320,.success=299,.valid=1,.mask=6,.before=80,.limit=76};
 assert(offsetof(tx_log_t,observed)==28);memcpy((uint8_t *)&old+offsetof(trip_t,point)+13*sizeof(log_point_t),&legacy,28);old.checksum=log_check(&old);
 memcpy(mem_log[0].raw,&old,sizeof old);mem_log[0].size=sizeof old;
 journal_init("power",false);
 assert(logbook->count==1&&!logbook->skipped&&!memcmp(&logbook->list[0],&old,sizeof old));
 // Independent, exactly known increments over (T-12s,T] and (T,T+8s].
 recorder_init(&data,&warm,false,77,&network);
 data.observed=(radio_observation_t){.primary=149,.width=20};
 data.tx_before=80;data.tx_limit=80;
 joined(&data,10,m1);joined(&data,20,m2);leased(&data,30,m1,ip1);leased(&data,40,m2,ip2);
 reading_t peers[2]={{.phy=20},{.phy=20}};
 memcpy(peers[0].mac,m1,6);memcpy(peers[1].mac,m2,6);
 radio_stats_t tx={.valid=true,.ac_mask=6};
 for(unsigned t=500;t<=164000;t+=500){
  tx.retry+=2;tx.done+=6;tx.success+=5;
  unsigned kib=96;
  if(t%60000==16000)tx.retry+=100;
  if(t%60000==36000){tx.no_mem++;tx.timeout+=2;}
  if(t%60000==56000)kib=19;
  record_counters(&data,t,tx,kib*1024);
  if(!(t%2000)){
   peers[0].rssi=t==8000?-52:-41;
   peers[1].rssi=t==22000?-63:-55;
   note(&data,t,"dhcp",0,t);
   record_sample(&data,t,peers,2,kib*1024,19*1024,13*1024,1);
   data.tx_points[data.tx_next]=(tx_point_t){.at=t,.tx=tx};
   data.tx_next=(data.tx_next+1)%CL_TX_RING;
   if(data.tx_count<CL_TX_RING)data.tx_count++;
  }
  if(t<=76000&&t%20000==16000)assert(mark_event(&data,t));
 }
 assert(data.session.markers==4&&data.auto_total==8&&data.peak_retry==102&&data.peak_ms==500);
 const char *reasons[]={"retry","txerr","heap"};
 for(unsigned j=0;j<CL_CLIPS;j++){
  const clip_t *c=&data.clips[j];
  const evidence_t *e=&c->tx;
  unsigned idx=j<4?j:j-4;
  assert(c->before==7 && c->after==4);
  assert(c->at==16000+idx*20000&&c->closed&&!strcmp(c->kind,j<4?"mark":reasons[idx%3]));
  assert(e->mask==6&&!e->partial&&e->ids[0]==1&&e->ids[1]==2);
  assert(e->weak[0]==(idx?-41:-52)&&e->weak[1]==(idx?-55:-63));
  assert(e->pre.ms==12000&&e->post.ms==8000&&e->pre.retry==(idx%3?48:148)&&e->post.retry==32);
  assert(e->pre.done==144&&e->pre.success==120&&e->post.done==96&&e->post.success==80);
  assert(e->pre.no_mem==(idx%3==1)&&e->pre.timeout==(idx%3==1?2:0));
  assert(e->min_kib==(idx%3==2?19:96)&&e->peak_retry==(idx%3?2:102)&&e->peak_ms==500);
 }
 save_now(&data,164000,LOG_OK);
 now_us=164000000;
 realtime_json("evidence-live.json");
 fake_why=ESP_RST_POWERON;
 assert(boot()==1&&!logbook->current&&logbook->count==2&&!logbook->skipped);
 assert(!memcmp(&logbook->list[1],&old,sizeof old)&&!memcmp(mem_log[0].raw,&old,sizeof old));
 const trip_t *saved=&logbook->list[0];
 assert(saved->boot==77&&saved->reserved==EVIDENCE_TAG&&saved->clips==12&&saved->events==6&&saved->points==5);
 assert(saved->event[0].at==154000&&saved->event[5].at==164000);
 assert(saved->point[0].at==156000&&saved->point[4].at==164000);
 realtime_json("evidence.json");
 memset(mem_log,0,sizeof mem_log);journal_init("power",false);
 puts("PASS 0.6 snapshot + 0.7 full 12-clip cold restart, non-overlap, exact per-window deltas, two independent peer minima and retained tail");
}

static void monitor_test(int peers){
 assert(peers==1||peers==2);
 fake_list.num=0;assert(boot()==1);
 recorder_init(&data,&warm,false,331,&network);
 journal_pause(true);
 fake_list.num=peers;
 memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
 joined(&data,10,m1);if(peers==2)joined(&data,12,m2);
 now_us=(int64_t)(UINT32_MAX-1700)*1000; // cross millis wrap within the run
 monitor_delays=peers==2?9:3;
 int rc=setjmp(exit_app);
 if(!rc)monitor();
 assert(rc==3&&!mutex&&!saving_log&&!monitor_delays);
 assert(data.points_total==3&&data.tx_count==3&&data.count==(unsigned)peers);
 assert(data.interval_count==(peers==2?9:3));
 for(unsigned j=1;j<data.interval_count;j++){
  unsigned delta=data.intervals[j].at-data.intervals[j-1].at;
  assert(delta==(peers==2?500U:2000U)+(j==1));
 }
 assert(data.observed.primary==149&&data.observed.width==20);
 assert(data.points[2].at-data.points[0].at==4001);
 fake_list.num=0;assert(boot()==1);
 puts(peers==2?"PASS real monitor dual: 500ms TX, 2s RSSI, time wrap":"PASS real monitor single: 2s TX/RSSI, time wrap");
}
static void budget_test(void){
 metrics_t m;warm_t w={0};memset(mem_log,0,sizeof mem_log);
 journal_init("power",false);recorder_init(&m,&w,false,202,&defaults);
 joined(&m,10,m1);joined(&m,20,m2);
 reading_t peers[2]={{.rssi=-47},{.rssi=-49}};
 memcpy(peers[0].mac,m1,6);memcpy(peers[1].mac,m2,6);
 radio_stats_t x={.valid=true,.ac_mask=6};
 for(unsigned t=0;t<=1200000;t+=500){
  if(t%60000==16000)x.retry+=103;
  x.success+=4;record_counters(&m,t,x,92000);
  if(t%2000)continue;
  record_sample(&m,t,peers,2,92000,81000,65000,0);
  bool save=journal_prepare(&m,t);
  assert(save==(t==0 || t%60000==24000));
  if(save){
   assert(journal_save()==LOG_OK);journal_finish(LOG_OK,5);
   if(t)assert(logbook->list[0].clip[(m.auto_total-1)%8].complete);
  }
 }
 assert(logbook->writes==21&&m.auto_total==20&&tokens>=4);
 tokens=1;refill_at=1200000;
 assert(mark_event(&m,1201000));
 for(unsigned t=1202000;t<=1210000;t+=2000){
  record_sample(&m,t,peers,2,92000,81000,65000,0);
  if(t<1210000)assert(!journal_prepare(&m,t));
  else save_now(&m,t,LOG_OK);
 }
 assert(logbook->list[0].markers==1&&logbook->list[0].clip[0].complete&&tokens==0);
 memset(mem_log,0,sizeof mem_log);journal_init("power",false);
 puts("PASS 20-minute sustained auto triggers: one closed checkpoint per minute; last credit saves full manual mark");
}
static void journal_test(void){
 metrics_t m;
 warm_t w={0};
 mock_record before[8];memcpy(before,nvs_store,sizeof(before));
 memset(mem_log,0,sizeof mem_log);
 journal_init("power",false);
 recorder_init(&m,&w,false,9191,&defaults);
 joined(&m,10,m1);
 leased(&m,12,m1,ip1);
 assert(!journal_prepare(&m,5000));
 assert(mark_event(&m,6000));
 journal_pause(true);assert(!journal_prepare(&m,6100));journal_pause(false);
 save_now(&m,6200,LOG_OK);
 assert(logbook->list[0].markers==1 && !logbook->list[0].clip[0].complete);
 uint32_t first=logbook->list[0].serial;
 journal_init("power",false);
 assert(logbook->count==1 && logbook->list[0].serial==first && !logbook->current);
 // A new trip, even with a repeated RNG boot value.
 recorder_init(&m,&w,false,9191,&defaults);
 assert(mark_event(&m,1000));
 save_now(&m,2000,LOG_OK);
 assert(!journal_prepare(&m,4000));
 record_sample(&m,10000,NULL,0,96000,92000,80000,19);
 save_now(&m,10000,LOG_OK);
 assert(logbook->count==2 && logbook->list[0].clip[0].complete);
 journal_init("brownout",false);
 assert(logbook->count==2 && logbook->list[0].clip[0].complete && logbook->list[0].up==10000);
 int newest=slots[0];
 mem_log[newest].raw[53]^=0x55;
 journal_init("power",false);
 assert(logbook->skipped==1 && logbook->count==2 && logbook->list[0].up==2000);
 mem_log[newest].size=12;
 journal_init("power",false);
 assert(logbook->skipped==1 && logbook->list[0].up==2000);
 int oldslots=logbook->count;
 for(journal_fault=1;journal_fault<=3;journal_fault++) {
  save_now(&m,60000*journal_fault,LOG_IO);
  assert(!logbook->writes && !logbook->current && logbook->count==oldslots && logbook->list[0].up==2000);
 }
 journal_fault=0;available=120;
 save_now(&m,240000,LOG_SPACE);assert(logbook->failures==4);
 assert(!journal_prepare(&m,242000));
 available=504;
 save_now(&m,300000,LOG_OK);assert(logbook->writes==1 && logbook->count==3);
 for(journal_fault=4;journal_fault<=5;journal_fault++){
  journal_init("power",false);assert(logbook->error==LOG_READ && !journal_prepare(&m,400000));
 }
 journal_fault=0;
 for (unsigned b=10;b<=24;b++) {
  journal_init("software",false);
  recorder_init(&m,&w,false,b,&defaults);
  joined(&m,10,m1); joined(&m,20,m2); leased(&m,30,m1,ip1);
  save_now(&m,2000,LOG_OK);
  left(&m,3000,m2,4); assert(mark_event(&m,3200));
  assert(!journal_prepare(&m,4000));
  record_sample(&m,12000,NULL,0,98000,92000,81000,20);
  save_now(&m,12000,LOG_OK);
  assert(logbook->list[0].drops==1 && logbook->list[0].markers==1);
 }
 journal_init("power",false);
 assert(logbook->count==6 && !logbook->current);
 for(unsigned i=0;i<6;i++)assert(logbook->list[i].boot==24-i && logbook->list[i].up==12000);
 assert(!memcmp(before,nvs_store,sizeof(before)));
 httpd_req_t req=request("/report.json");req.user_ctx=&netif;used=0;
 assert(!state_get(&req) && !strstr(response,CL_ADMIN) && !strstr(response,ip1));
 FILE *fp=fopen("cold.json","w");assert(fp);fputs(response,fp);fclose(fp);
 recorder_init(&m,&w,false,100,&defaults);assert(mark_event(&m,UINT32_MAX-1000));
 save_now(&m,UINT32_MAX-500,LOG_OK);
 record_sample(&m,7800,NULL,0,98000,92000,81000,20);
 save_now(&m,7800,LOG_OK);
 assert(logbook->list[0].clip[0].complete);
 journal_init("power",false);
 recorder_init(&m,&w,false,101,&defaults);joined(&m,10,m1);joined(&m,20,m2);
 for(int i=1;i<=1800;i++){
  if(journal_prepare(&m,i*2000)){assert(journal_save()==LOG_OK);journal_finish(LOG_OK,3);}
 }
 assert(logbook->writes==4);
 journal_init("power",false);
 recorder_init(&m,&w,false,102,&defaults);
 for(int i=1;i<=1800;i++){
  assert(mark_event(&m,2000*i));
  if(journal_prepare(&m,i*2000)){assert(journal_save()==LOG_OK);journal_finish(LOG_OK,3);}
 }
 assert(logbook->writes<=66 && logbook->writes>=60 && !open_nvs);
 assert(!memcmp(before,nvs_store,sizeof(before)));
 memset(mem_log,0,sizeof mem_log);journal_init("power",false);
 puts("PASS NVS model: cold restart, 6+1 rotation, duplicate boot, torn/invalid records, errors, history export, 32-bit wrap, 1h quiet & storm budgets");
}

static void ota(const char *app){
 size_t size=0x11000;
 unsigned char *bytes;
 bool real=app!=NULL;
 if(real){
  FILE *fp=fopen(app,"rb");assert(fp);fseek(fp,0,SEEK_END);size=(size_t)ftell(fp);rewind(fp);
  bytes=calloc(size,1);assert(bytes);assert(fread(bytes,1,size,fp)==size);fclose(fp);
  strcpy(me.version,"0.9.0");
 }else{
  bytes=calloc(size,1);assert(bytes);bytes[0]=233;bytes[12]=23;
  esp_app_desc_t future=me;strcpy(future.version,"1.0.1");memcpy(bytes+32,&future,sizeof(future));
 }
 httpd_req_t r=request("/update");r.body=bytes;r.content_len=size;
 now_us+=5000000;assert(!r.code);
 r.origin=NULL;assert(post(&r)==403&&!start_writes);r.origin="http://" CL_HOST;
 r.action=NULL;assert(post(&r)==403&&!start_writes);r.action="local";
 saving_log=true;assert(post(&r)==400&&!strcmp(response,"recording")&&!start_writes&&!logbook->paused);saving_log=false;
 assert(post(&r)==400&&!strcmp(response,"clients")&&!start_writes);
 fake_list.num=1;r.content_len=size-1;assert(post(&r)==400&&!strcmp(response,"size"));r.content_len=size;
 bytes[0]=0;assert(post(&r)==400&&!strcmp(response,"image")&&!start_writes);bytes[0]=233;
 char current[32];strcpy(current,me.version);strcpy(me.version,(char*)bytes+48);
 assert(post(&r)==400&&!start_writes);strcpy(me.version,current);
 r.loss_at=6400;assert(post(&r)==400&&aborted==1&&!selected);r.loss_at=SIZE_MAX;
 assert(post(&r)==400&&!strcmp(response,"retry")&&!logbook->paused&&start_writes==1);
 for(ota_fail=1;ota_fail<=6;ota_fail++){
  now_us+=30000000;
  assert(post(&r)==400&&!selected&&!timer_active&&!logbook->paused&&start_writes==ota_fail+1);
 }
 now_us+=30000000;
 ota_fail=0;assert(post(&r)==200&&selected&&timer_active&&written==size);
 selected=0;slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&remaining()>=179&&timer_active);
 r=request("/restart");assert(post(&r)==400);
 r=request("/revert");assert(post(&r)==200&&updating()&&timer_active&&timer_at-now_us==1500000);
 assert(post(&r)==400);alarm_cb(NULL);
 slot_state=ESP_OTA_IMG_VALID;assert(boot()==1&&!updating()&&valid_slot());
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;assert(boot()==1&&updating()&&timer_active);
 r=request("/accept");now_us+=5000000;r.origin=NULL;assert(post(&r)==403&&timer_active);
 r.origin="http://" CL_HOST;assert(!r.code&&updating()&&logbook->paused);
 assert(post(&r)==200&&!updating()&&valid_slot()&&!timer_active&&!logbook->paused);
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;assert(boot()==1&&updating()&&timer_active);int before=restarts;
 now_us=timer_at;alarm_cb(NULL);assert(restarts==before+1);
 bad_channel=1;assert(boot()==2);bad_channel=0;
 server_error=1;assert(boot()==2);server_error=0;
 slot_state=ESP_OTA_IMG_VALID;slot_fail=1;assert(boot()==1&&!valid_slot());slot_fail=0;
 free(bytes);
 puts("PASS PIN-free OTA stream: origin/action gates, flash interlock & retry delay, higher-version header, single client, partial reads, interruption, write/verify/length failures, confirmation and unconfirmed reset (SDK mocked)");
}

static void late080(int peers,unsigned delay,unsigned cost,unsigned skipped){
 fake_list.num=0;assert(boot()==1);
 recorder_init(&data,&warm,false,333,&network);journal_pause(true);
 fake_list.num=peers;
 memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
 joined(&data,10,m1);if(peers==2)joined(&data,12,m2);
 mock_oversleep=delay;mock_work=cost;monitor_delays=2;
 int rc=setjmp(exit_app);if(!rc)monitor();
 assert(rc==3&&!mutex&&!monitor_delays&&!mock_oversleep&&!mock_work);
 assert(data.perf.skipped==skipped&&data.perf.sample_max_ms==cost);
 assert(data.interval_count==2&&data.points_total==(cost&&peers==2?1U:2U));
 fake_list.num=0;
}
static void late_checks(void){
 late080(2,1550,0,3);late080(2,0,2400,4);late080(1,0,3600,1);
 puts("PASS scheduler oversleep and blocking: skips counted at the right cadence, no catch-up burst");
}
static void ac080(void){
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 fake_why=ESP_RST_POWERON;fake_list.num=0;defer_band=false;side_result=WIFI_SECOND_CHAN_NONE;
 network_t old=defaults;old.channel=157;old.local_only=1;old.profile=PROFILE_TURBO;
 strcpy(old.ssid,"RoadTest");
 store_v4("saved7",&old);store_v4("pending7",&defaults);
 mock_record before[14];memcpy(before,nvs_store,sizeof before);
 int original=commits;
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&!trying_network()&&!memcmp(&old,&network,sizeof old));
 assert(!memcmp(nvs_store,before,sizeof before)&&commits==original);
 slot_state=ESP_OTA_IMG_VALID;
 assert(boot()==1&&!updating()&&!trying_network()&&!memcmp(&old,&network,sizeof old));
 httpd_req_t r=request("/network");r.profile="realtime";r.ac="1";
 assert(post(&r)==400&&!nvs_store[4].size);
 r.legacy="0";r.ht40="1";assert(post(&r)==400&&!nvs_store[4].size);
 r.ht40="0";r.ac="2";assert(post(&r)==400&&!nvs_store[4].size);
 r.ac="1";assert(post(&r)==200&&nvs_store[4].size==80&&!nvs_store[3].size);
 assert(boot()==1&&trying_network()&&!nvs_store[4].size&&remaining()>=119);
 assert(network.ac&&!network.legacy&&!network.ht40&&network.channel==157&&protocol_bits==52&&width_result==WIFI_BW20);
 assert(!strcmp(network.password,old.password)&&network.local_only&&applied.dynamic_tx_buf_num==40);
 protocol_bits=116;r=request("/keep");
 assert(post(&r)==400&&!strcmp(response,"radio-protocol")&&timer_active&&!nvs_store[3].size);
 r=request("/revert");assert(post(&r)==200&&timer_active);
 assert(boot()==1&&!trying_network()&&!memcmp(&old,&network,sizeof old));
 r=request("/network");r.profile="realtime";r.ac="1";r.legacy="0";
 assert(post(&r)==200&&boot()==1&&trying_network()&&protocol_bits==52);
 r=request("/keep");assert(post(&r)==200&&nvs_store[3].size==80&&!trying_network());
 assert(boot()==1&&network.ac&&network.profile==PROFILE_REALTIME&&protocol_bits==52&&!trying_network());
 network_t mixed=network;mixed.ac=0;
 assert(!stage_network(&mixed)&&boot()==1&&trying_network()&&!network.ac&&protocol_bits==116);
 assert(boot()==1&&!trying_network()&&network.ac&&protocol_bits==52);
 fake_why=ESP_RST_TASK_WDT;assert(boot()==1&&recovery_mode()&&!network.ac&&protocol_bits==116);
 fake_why=ESP_RST_POWERON;assert(boot()==1&&network.ac&&protocol_bits==52);
 assert(!memcmp(nvs_store+8,before+8,2*sizeof(mock_record)));
 puts("PASS 070->080 read-only migration + AC20 trial, no ax, strict masks, reject bad combinations, immediate revert, keep, mixed rollback, recovery");
}
static void drive_detail(uint32_t t,radio_detail_t d){
 radio_stats_t x={.valid=d.mask!=0,.ac_mask=d.mask,.retry=d.be.retry+d.vi.retry,
                  .success=d.be.success+d.vi.success};
 record_detail(&data,t,d);record_counters(&data,t,x,90000);
}
static void peak080(void){
 assert(network.ac&&protocol_bits==52);
 recorder_init(&data,&warm,false,88,&network);joined(&data,10,m1);joined(&data,11,m2);
 fake_list.num=2;
 memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
 fake_list.sta[0].rssi=-44;fake_list.sta[1].rssi=-54;
 heap_walks=protocol_reads=0;journal_pause(true);sample_cache_t cache={0};
 for(int n=0;n<15;n++){assert(sample(0,&cache));now_us+=2000000;}
 assert(heap_walks==3&&protocol_reads==1&&data.perf.protocols==52&&data.perf.ids[0]&&data.perf.ids[1]);
 assert(sample(0,&cache)&&heap_walks==4&&protocol_reads==2);
 now_us+=2000000;fake_list.num=1;sample(0,&cache);
 assert(protocol_reads==3&&heap_walks==5);
 fake_list.num=0;
 puts("PASS stable 2-peer 20MHz over 30s: 15 RSSI samples, 1 protocol read, 3 full heap walks; refresh at 30s and on population change");
 recorder_init(&data,&warm,false,89,&network);joined(&data,10,m1);joined(&data,12,m2);
 data.perf.protocols=52;data.perf.ids[0]=1;data.perf.ids[1]=2;
 data.perf.phy[0]=52;data.perf.phy[1]=20;
 radio_detail_t d={.mask=6,.be={.retry=UINT32_MAX-2,.success=6,.ack=3,.attempts=12,.total_rtt=80},.vi={.retry=6}};
 drive_detail(500,d);
 d.be=(radio_ac_t){.retry=7,.success=18,.ack=10,.ba=2,.attempts=15,.total_rtt=350,
                   .seq_max=71000,.collision=5,.wait_ack=8,.wait_cts=3};
 d.vi.retry+=21;d.vi.success+=45;
 drive_detail(1000,d);
 perf_t saved=data.perf;
 assert(saved.mask==6&&saved.be.retry==10&&saved.vi.retry==21&&saved.be.success==12&&saved.be.mean_us==90);
 assert(saved.ms==500&&saved.at==1000&&saved.be.seq_max_raw==71000&&saved.vi.mean_us==UINT16_MAX);
 d.be.retry+=500;drive_detail(1000,d); // duplicate clock, ignore
 d.be.retry=1;drive_detail(1500,d); // driver reset
 d.be.retry=100;drive_detail(2500,d); // gap
 d.mask=4;d.be.retry+=100;drive_detail(3000,d); // mask mismatch
 d.mask=0;drive_detail(3500,d);d.mask=6;d.be.retry+=100;drive_detail(4000,d);
 assert(!memcmp(&saved,&data.perf,sizeof saved));
 memset(mem_log,0,sizeof mem_log);journal_init("power",false);
 data.events_total=CL_EVENTS;data.points_total=CL_POINTS;
 for(unsigned j=0;j<CL_EVENTS;j++)data.events[j]=(event_t){.at=j+1,.name="join"};
 for(unsigned j=0;j<CL_POINTS;j++)data.points[j]=(point_t){.at=j+1};
 for(unsigned n=0;n<=CL_CLIPS;n++){
  if(n)data.clips[n-1]=(clip_t){.kind="mark",.at=n,.closed=true,.tx={.peak_retry=45+n}};
  pack_log(&data,4100);
  perf_t check={0};assert(stage_log.flags&16);
  assert(restore_perf(&stage_log,&check)&&!memcmp(&check,&saved,sizeof check));
  assert(stage_log.events==event_capacity(n)-2&&stage_log.points==point_capacity(n)-3);
  assert(stage_log.event[stage_log.events-1].at==CL_EVENTS&&stage_log.point[stage_log.points-1].at==CL_POINTS);
  for(unsigned j=0;j<n;j++)
    assert(!memcmp((uint8_t*)&stage_log+evidence_offset(j),&data.clips[j].tx,sizeof(evidence_t)));
  stage_log.points++;assert(!restore_perf(&stage_log,&check));
 }
 save_now(&data,5000,LOG_OK);journal_init("power",false);
 assert(logbook->count==1&&!logbook->skipped&&logbook->list[0].clips==12);
 realtime_json("peak.json");
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 assert(boot()==1&&!network.ac&&protocol_bits==20);
 puts("PASS matched BE/VI peak; wrap, mask/reset/gap rejection, 0..12 clip packing, journal restore, short-tail rejection");
}

static void sprint090(void){
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 fake_why=ESP_RST_POWERON;fake_list.num=0;defer_band=false;side_result=WIFI_SECOND_CHAN_NONE;
 network_t prev=defaults;prev.ac=1;prev.legacy=0;prev.profile=PROFILE_REALTIME;
 strcpy(prev.ssid,"RoadTest");
 assert(!nvs_set_blob(11,"saved8",&prev,sizeof prev));
 assert(!nvs_set_blob(11,"pending8",&defaults,sizeof defaults));
 mock_record before[14];memcpy(before,nvs_store,sizeof before);
 int original=commits,calls=mock_cs_calls;
 tx_cap=72;slot_state=ESP_OTA_IMG_PENDING_VERIFY;
 assert(boot()==1&&updating()&&!trying_network()&&!memcmp(&prev,&network,sizeof prev));
 assert(!memcmp(before,nvs_store,sizeof before)&&commits==original&&external_dashboard&&tx_cap==72);
 slot_state=ESP_OTA_IMG_VALID;
 assert(boot()==1&&!updating()&&mock_cs_calls==calls&&!data.cs_requested&&!data.tx_request);
 httpd_req_t r=request("/network");r.profile="sprint";r.ac="1";r.legacy="0";r.ch="149";
 assert(post(&r)==200&&boot()==1&&trying_network()&&remaining()>=119);
 assert(network.ac&&!network.legacy&&!network.ht40&&network.profile==PROFILE_SPRINT);
 assert(protocol_bits==52&&width_result==WIFI_BW20&&applied.static_rx_buf_num==30);
 assert(applied.dynamic_rx_buf_num==80&&applied.dynamic_tx_buf_num==48&&applied.rx_ba_win==30);
 assert(data.cs_accepted&&data.cs_requested&&mock_cs_calls==calls+1);
 assert(data.tx_before==72&&data.tx_request==80&&data.tx_limit==80&&!data.tx_rejected);
 r=request("/keep");mock_live_heap=32767;
 assert(post(&r)==400&&!strcmp(response,"radio-memory")&&timer_active&&!nvs_store[3].size);
 mock_live_heap=140000;mock_largest=8191;
 assert(post(&r)==400&&!strcmp(response,"radio-memory")&&timer_active&&!nvs_store[3].size);
 r=request("/revert");assert(post(&r)==200&&timer_active);
 mock_largest=67000;assert(boot()==1&&!trying_network()&&!memcmp(&prev,&network,sizeof prev));
 r=request("/network");r.profile="sprint";r.ac="1";r.legacy="0";r.ch="149";
 tx_cap=72;assert(post(&r)==200&&boot()==1&&trying_network());
 mock_live_heap=32768;mock_largest=8192;r=request("/keep");
 assert(post(&r)==200&&!trying_network()&&nvs_store[3].size==80&&!timer_active);
 mock_live_heap=140000;mock_largest=67000;tx_cap=72;
 assert(boot()==1&&network.profile==PROFILE_SPRINT&&network.ac&&protocol_bits==52&&!trying_network());
 realtime_json("sprint.json");
 tx_cap=72;mock_limited=true;assert(boot()==1&&data.tx_request==80&&data.tx_limit==72&&!data.tx_rejected);
 realtime_json("limited.json");mock_limited=false;
 mock_cs_error=ESP_FAIL;cap_set_failure=1;
 assert(boot()==1&&data.cs_requested&&!data.cs_accepted&&data.tx_rejected&&data.tx_limit==72);
 realtime_json("rejected.json");mock_cs_error=0;cap_set_failure=0;
 mock_country_error=ESP_FAIL;assert(boot()==1&&!data.tx_request&&tx_cap==72);mock_country_error=0;
 test_country.max_tx_power=16;assert(boot()==1&&!data.tx_request&&tx_cap==72);test_country.max_tx_power=18;
 test_country.policy=0;assert(boot()==1&&!data.tx_request&&tx_cap==72);test_country.policy=1;
 test_country.cc[0]='X';assert(boot()==1&&!data.tx_request&&tx_cap==72);test_country.cc[0]='C';
 tx_cap=66;assert(boot()==1&&!data.tx_request&&data.tx_limit==66);tx_cap=72;
 cap_get_failure=1;assert(boot()==1&&!data.tx_request&&!data.tx_limit);cap_get_failure=0;
 journal_bind(NULL);free(dashboard);dashboard=NULL;mock_external=false;
 assert(boot()==1&&dashboard&&!external_dashboard&&logbook==&dashboard->published);
 realtime_json("internal.json");
 journal_bind(NULL);free(dashboard);dashboard=NULL;mock_external=true;
 fake_why=ESP_RST_TASK_WDT;
 assert(boot()==1&&dashboard&&external_dashboard&&recovery_mode()&&network.profile==PROFILE_STOCK);
 fake_why=ESP_RST_POWERON;assert(boot()==1&&!recovery_mode()&&network.profile==PROFILE_SPRINT);
 assert(!memcmp(nvs_store+10,before+10,2*sizeof(mock_record)));
 puts("PASS 080->090 migration, AC sprint 30/80/48/30, power/CS outcomes, PSRAM fallback, heap admission boundaries, immediate revert and watchdog recovery");
 monitor_test(2);
 sample_cache_t cache={0};fake_list.num=2;journal_pause(true);
 memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
 joined(&data,10,m1);joined(&data,12,m2);now_us=2000000;
 assert(sample(0,&cache));unsigned t=cache.radio_at, h=cache.heap_at;
 now_us+=28000000;assert(sample(0,&cache)&&cache.radio_at==t&&cache.heap_at==h);
 now_us+=2000000;assert(sample(0,&cache)&&cache.radio_at==t&&cache.heap_at==h+30000);
 now_us+=30000000;assert(sample(0,&cache)&&cache.radio_at==t+60000&&cache.heap_at==h+60000);
 fake_list.num=0;
 puts("PASS sprint dual stable radio/heap refresh intervals 60s/30s");
 metrics_t m;warm_t w={0};memset(mem_log,0,sizeof mem_log);
 journal_init("power",false);recorder_init(&m,&w,false,203,&network);
 joined(&m,10,m1);joined(&m,20,m2);save_now(&m,1000,LOG_OK);
 note(&m,9000,"lease",1,0);m.interval_count=1;m.interval_next=1;
 m.intervals[0]=(interval_t){.at=9000,.mask=6,.d={.ms=500,.success=200}};
 assert(!journal_prepare(&m,9000)&&logbook->deferred==1);
 m.intervals[0].at=28000;assert(!journal_prepare(&m,28000)&&logbook->deferred==1);
 m.intervals[0].at=29000;save_now(&m,29000,LOG_OK);
 note(&m,37000,"lease",2,0);m.intervals[0].at=37000;
 assert(!journal_prepare(&m,37000)&&logbook->deferred==2);
 assert(mark_event(&m,37001));save_now(&m,37001,LOG_OK);assert(logbook->list[0].markers==1);
 assert(!burst_recent(&m,38001));m.intervals[0].partial=true;assert(!burst_recent(&m,37002));
 m.intervals[0].partial=false;m.intervals[0].d.success=0;m.intervals[0].d.retry=63;
 assert(!burst_recent(&m,37002));m.intervals[0].d.retry=64;assert(burst_recent(&m,37002));
 m.intervals[0].d.retry=0;m.intervals[0].d.no_mem=1;assert(burst_recent(&m,37002));
 puts("PASS sprint checkpoint deferral 20s cap, fresh non-partial deltas, marker priority");
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);tx_cap=80;
 assert(boot()==1&&!trying_network()&&!updating()&&!logbook->paused&&network.profile==PROFILE_REALTIME);
}

static void pace100(void){
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 network_t old=defaults;old.profile=PROFILE_SPRINT;old.legacy=0;old.ac=1;old.channel=157;
 strcpy(old.ssid,"RoadTest");
 assert(!nvs_set_blob(11,"saved9",&old,sizeof old));
 assert(!nvs_set_blob(11,"pending9",&defaults,sizeof defaults));
 mock_record prior9[2];memcpy(prior9,nvs_store+12,sizeof prior9);
 slot_state=ESP_OTA_IMG_PENDING_VERIFY;tx_cap=72;mock_limited=true;
 assert(boot()==1&&updating()&&!trying_network()&&!memcmp(&old,&network,sizeof old));
 slot_state=ESP_OTA_IMG_VALID;
 assert(boot()==1&&!trying_network()&&!memcmp(&old,&network,sizeof old));
 assert(!slot_for("saved10")->size&&!slot_for("pending10")->size);
 for(unsigned pass=0;pass<2;pass++){
    httpd_req_t r=request("/network");r.profile="pace";r.ac="1";r.legacy="0";
    assert(post(&r)==200&&boot()==1&&trying_network()&&remaining()>=119);
    assert(network.profile==6&&network.profile==PROFILE_PACE&&network.ac&&!network.legacy);
    assert(applied.static_rx_buf_num==30&&applied.dynamic_rx_buf_num==80&&
           applied.dynamic_tx_buf_num==40&&applied.rx_ba_win==30);
    assert(protocol_bits==52&&network.channel==157&&width_result==WIFI_BW20&&data.cs_accepted);
    assert(data.tx_request==80&&data.tx_limit==72&&!data.tx_rejected);
    r=request("/keep");mock_live_heap=32767;
    assert(post(&r)==400&&!strcmp(response,"radio-memory")&&timer_active);
    mock_live_heap=140000;
    if(!pass){
       r=request("/revert");assert(post(&r)==200&&boot()==1&&!trying_network());
       assert(!memcmp(&old,&network,sizeof old));
    } else assert(post(&r)==200&&!trying_network()&&slot_for("saved10")->size==80&&!timer_active);
 }
 assert(!memcmp(prior9,nvs_store+12,sizeof prior9));
 fake_why=ESP_RST_TASK_WDT;
 assert(boot()==1&&recovery_mode()&&network.profile==PROFILE_STOCK);
 fake_why=ESP_RST_POWERON;mock_clock_error=ESP_FAIL;
 assert(boot()==1&&!data.link.cpu_hz);mock_clock_error=0;
 assert(boot()==1&&!trying_network()&&!recovery_mode()&&network.profile==PROFILE_PACE);
 assert(data.link.cpu_hz==240000000&&data.tx_limit==72);
 fake_list.num=2;journal_pause(true);
 memcpy(fake_list.sta[0].mac,m1,6);memcpy(fake_list.sta[1].mac,m2,6);
 bw1=WIFI_BW40;assert(peer_width(m2)==0);network.ht40=1;assert(peer_width(m2)==40);
 network.ht40=0;bw1=255;assert(!peer_width(m2));bw1=WIFI_BW20;
 aid_changed=1;aid_calls=0;assert(!peer_width(m1));aid_changed=0;
 joined(&data,1500,m1);joined(&data,1510,m2);leased(&data,1550,m1,ip1);leased(&data,1600,m2,ip2);
 sample_cache_t c={0};now_us=2000000;tx_cap=80;
 assert(sample(0,&c)&&data.tx_live==80&&data.tx_limit==72&&data.live_at==2000);
 assert(find(&data,m1)->width==20&&find(&data,m2)->width==20);
 cap_get_failure=1;mock_bw_error=ESP_FAIL;now_us+=2000000;
 assert(sample(0,&c)&&data.live_at==2000);
 now_us+=2000000;assert(sample(0,&c)&&!data.tx_live&&!data.live_at&&!find(&data,m1)->width);
 cap_get_failure=0;mock_bw_error=0;now_us+=60000000;
 assert(sample(0,&c)&&data.tx_live==80&&data.live_at==66000);
 assert(data.link.dual_width[0]==20&&data.link.dual_width[1]==20);
 idle_mock=250000;now_us+=500000;fast_sample();assert(data.link.dual_min==500&&data.link.dual_windows==1);
 // Model cumulative RX with wrap, one reset, an error, a gap and a mark.
 link_diag_t *l=&data.link;
 *l=(link_diag_t){.cpu_hz=240000000};
 radio_rx_t rx={.full=65534,.fifo=7,.fcs=53,.valid=true};
 record_link(&data,67000,rx,67000000,0);
 rx.full=2;rx.fifo=9;rx.fcs=60;record_link(&data,67500,rx,67500000,0);
 assert(l->rx_valid&&l->full==4&&l->fifo==2&&l->fcs==7&&l->dual_windows==1&&!l->dual_min);
 rx.full=0;record_link(&data,68000,rx,68000000,400000);
 assert(!l->rx_valid&&l->windows==1&&l->gaps==1&&l->full==4);
 record_link(&data,68500,(radio_rx_t){0},68500000,410000);
 record_link(&data,69000,rx,69000000,600000);
 record_link(&data,73000,rx,73000000,650000);
 assert(l->gaps==4&&l->windows==1&&!l->rx_valid);
 radio_stats_t tx={.valid=true,.ac_mask=6};
 for(unsigned i=1;i<=90;i++){
    unsigned at=73000+500*i;now_us=(int64_t)at*1000;
    tx.retry+=2;tx.success+=20;rx.fcs++;
    record_counters(&data,at,tx,100000);
    record_link(&data,at,rx,now_us,650000+i*300000);
    if(i==30)assert(mark_event(&data,at));
 }
 assert(l->count==26&&l->marked==40&&l->mark[0].at==76500&&l->mark[39].at==96000);
 assert(l->windows==91&&l->full==4&&l->fcs==97&&l->dual_busy_windows==2);
 assert(!l->mark_active&&l->mark[39].flags==7);
 realtime_json("pace.json");
 metrics_t edge={0};
 record_link(&edge,UINT32_MAX-200,rx,4300000000ULL,4294967280ULL);
 record_link(&edge,299,rx,4300500000ULL,4295217280ULL);
 assert(edge.link.recent[0].idle==500&&edge.link.rx_valid&&!edge.link.dual_windows);
 record_link(&edge,799,rx,4301000000ULL,1);
 assert(edge.link.recent[1].idle==UINT16_MAX);
 memset(nvs_store,0,sizeof nvs_store);memset(mem_log,0,sizeof mem_log);
 fake_list.num=0;idle_mock=0;mock_limited=false;tx_cap=80;
 assert(boot()==1&&network.profile==PROFILE_REALTIME&&!trying_network()&&!updating()&&!logbook->paused);
 puts("PASS 090->100, pace/revert/heap/watchdog, independent power/width refresh, RX gaps, dual idle, last mark, wrap");
}

int main(int argc,char**argv){
 formats();timeline();captures();application();performance_test();realtime_test();ht40_test();lab_test();documents();journal_test();budget_test();monitor_test(1);monitor_test(2);late_checks();ac080();peak080();sprint090();pace100();ota(argc>1?argv[1]:NULL);return 0;
}
