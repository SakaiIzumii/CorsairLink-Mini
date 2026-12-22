/* Minimal host-side double of the SDK-facing services. This never links into firmware.
   Exercises real app code, not radio timings, eFuse, flash silicon or IDF boot ROM. */
#pragma once
#include <assert.h>
#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "model.h"

#define CONFIG_IDF_TARGET_ESP32C5 1
#define CONFIG_SOC_WIFI_SUPPORT_5G 1
#define CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS 1
#define CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER 1
static uint64_t idle_mock;
static uint64_t ulTaskGetIdleRunTimeCounter(void){return idle_mock;}
enum { SOC_MOD_CLK_CPU, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED };
static int mock_clock_error;
static int esp_clk_tree_src_get_freq_hz(int src,int precision,uint32_t *hz){
 assert(src==SOC_MOD_CLK_CPU&&precision==ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED);
 *hz=240000000;return mock_clock_error;
}
#define CONFIG_ESP_WIFI_DYNAMIC_TX_BUFFER 1
#define CONFIG_SECURE_SIGNED_ON_UPDATE 1
#define CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT 1
#define CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME 1
#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1
#define CL_SSID "Lab"
#define CL_CHANNEL 149
#define CL_WIFI "mock-local-only"
#define CL_ADMIN "0011223344"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_STATE 2
#define ESP_ERR_INVALID_ARG 3
#define ESP_ERR_TIMEOUT 4
#define ESP_ERR_NO_MEM 5
#define ESP_ERR_WIFI_NOT_STARTED 6
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED 7
#define ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED 8
#define ESP_RETURN_ON_ERROR(expr, tag, ...) do {int ret_=(expr); if (ret_) return ret_;} while(0)
#define ESP_LOGE(tag,fmt,...) ((void)(tag))
#define ESP_LOGW(tag,fmt,...) ((void)(tag))
#define RTC_NOINIT_ATTR
#define MALLOC_CAP_SPIRAM 4
static bool mock_external=true, mock_internal=true;
static unsigned mock_live_heap=140000, mock_largest=67000;
static void *heap_caps_calloc(size_t n,size_t bytes,unsigned caps){
 if ((caps&MALLOC_CAP_SPIRAM)?!mock_external:!mock_internal) return NULL;
 return calloc(n,bytes);
}
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define portMAX_DELAY 0
typedef int SemaphoreHandle_t;
typedef int esp_reset_reason_t;
enum {ESP_RST_POWERON, ESP_RST_SW, ESP_RST_BROWNOUT, ESP_RST_PWR_GLITCH, ESP_RST_PANIC,
      ESP_RST_CPU_LOCKUP, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT};
static int fake_why = ESP_RST_POWERON;
static int64_t now_us = 20000000;
static int restarts, mutex;
static bool simulate_boot;
static jmp_buf exit_app;
static void esp_restart(void){++restarts;if(simulate_boot)longjmp(exit_app,2);}
static int esp_reset_reason(void){return fake_why;}
static int64_t esp_timer_get_time(void){return now_us;}
static uint32_t esp_random(void){return (uint32_t)(8991+restarts);}
static int xSemaphoreCreateMutex(void){return 1;}
static void xSemaphoreTake(int l,int n){assert(l==1&&!mutex);mutex=1;}
static void xSemaphoreGive(int l){assert(l==1&&mutex);mutex=0;}
#define pdMS_TO_TICKS(v) ((v)/1)
static unsigned monitor_delays,mock_oversleep,mock_work;
static void vTaskDelay(unsigned n){
 if(simulate_boot&&n>1000)longjmp(exit_app,1);
 if(monitor_delays&&!--monitor_delays)longjmp(exit_app,3);
 now_us+=1000LL*(n+mock_oversleep); mock_oversleep=0;
}
typedef int esp_timer_handle_t;
typedef struct{void(*callback)(void*); const char *name;} esp_timer_create_args_t;
static bool timer_active, timer_bad;
static int64_t timer_at;
static void (*alarm_cb)(void*);
static int esp_timer_create(const esp_timer_create_args_t*a,int*t){*t=2;alarm_cb=a->callback;return 0;}
static int esp_timer_start_once(int t,uint64_t us){if(timer_active||timer_bad)return 1;timer_active=true;timer_at=now_us+(int64_t)us;return 0;}
static int esp_timer_stop(int t){if(!timer_active)return 1;timer_active=false;return 0;}
static bool esp_timer_is_active(int t){return timer_active;}
typedef struct {unsigned total_free_bytes,minimum_free_bytes,largest_free_block;} multi_heap_info_t;
static size_t heap_caps_get_free_size(unsigned caps){return mock_live_heap;}
static size_t heap_caps_get_minimum_free_size(unsigned caps){return 91000;}
static unsigned heap_walks, protocol_reads;
static void heap_caps_get_info(multi_heap_info_t *p,unsigned caps){++heap_walks;now_us+=1000LL*mock_work;mock_work=0;*p=(multi_heap_info_t){mock_live_heap,91000,mock_largest};}

typedef int nvs_handle_t;
#define NVS_READWRITE 0
typedef struct {unsigned char raw[128]; size_t size;} mock_record;
static mock_record nvs_store[14];
static bool store_error, startup_error;
static int open_nvs, commits;
static mock_record *slot_for(const char*k){
 if(!strcmp(k,"saved4"))return nvs_store+5;
 if(!strcmp(k,"saved7"))return nvs_store+8;
 if(!strcmp(k,"saved8"))return nvs_store+10;
 if(!strcmp(k,"saved9"))return nvs_store+12;
 if(!strcmp(k,"saved10"))return nvs_store+3;
 if(!strcmp(k,"pending7"))return nvs_store+9;
 if(!strcmp(k,"pending8"))return nvs_store+11;
 if(!strcmp(k,"pending9"))return nvs_store+13;
 if(!strcmp(k,"pending10"))return nvs_store+4;
 if(!strcmp(k,"saved6"))return nvs_store+6;
 if(!strcmp(k,"pending6"))return nvs_store+7;
 if(!strcmp(k,"saved3"))return nvs_store;
 if(!strcmp(k,"pending3"))return nvs_store+1;
 assert(!strcmp(k,"saved"));return nvs_store+2;
}
static int nvs_flash_init(void){return startup_error;}
#define NVS_READONLY 1
#define ESP_ERR_NVS_NOT_FOUND 101
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE 102
#define ESP_ERR_NVS_INVALID_LENGTH 103
typedef struct {size_t available_entries;} nvs_stats_t;
typedef struct {unsigned char raw[1000];size_t size;} nv_trip;
static nv_trip mem_log[7],mid_write;
static int mid_id, journal_fault, writes_done;
static unsigned available=504;
static int nvs_get_stats(const char*name,nvs_stats_t*t){
 assert(!mutex);
 t->available_entries=available;
 for(int i=0;i<7;i++)if(mem_log[i].size && t->available_entries>=34)t->available_entries-=34;
 return 0;
}
static int slot_log(const char *k){assert(*k=='j'&&k[1]>='0'&&k[1]<='6'&&!k[2]);return k[1]-'0';}
static int nvs_open(const char*n,int mode,nvs_handle_t*h){
 if(!strcmp(n,"cl_log1")){
   assert(!mutex);if(journal_fault==4)return ESP_FAIL;*h=12;open_nvs++;return 0;
 }
 assert(!strcmp(n,"corsair"));*h=11;open_nvs++;return 0;}
static void nvs_close(nvs_handle_t h){assert(h==11||h==12);--open_nvs;}
static int nvs_get_blob(nvs_handle_t h,const char*k,void*dst,size_t*size){
 if(h==12){
  assert(!mutex);
  nv_trip *p=mem_log+slot_log(k);
  if(!p->size)return ESP_ERR_NVS_NOT_FOUND;
  if(p->size>*size)return ESP_ERR_NVS_INVALID_LENGTH;
  memcpy(dst,p->raw,p->size);*size=p->size;
  if(journal_fault==3)((unsigned char*)dst)[0]^=1;
  if(journal_fault==5)return ESP_FAIL;
  return 0;
 }
 mock_record*r=slot_for(k);if(!r->size||*size<r->size)return ESP_FAIL;
 memcpy(dst,r->raw,r->size);*size=r->size;return 0;
}
static int nvs_set_blob(nvs_handle_t h,const char*k,const void*src,size_t size){
 if(h==12){
  assert(!mutex && size<=sizeof(mid_write.raw));if(journal_fault==1)return ESP_FAIL;
  mid_id=slot_log(k);mid_write.size=size;memcpy(mid_write.raw,src,size);return 0;
 }
 if(store_error)return ESP_FAIL;
 mock_record*r=slot_for(k);assert(size<=sizeof(r->raw));memcpy(r->raw,src,size);r->size=size;return 0;
}
static int nvs_erase_key(nvs_handle_t h,const char*k){if(store_error)return ESP_FAIL;slot_for(k)->size=0;return 0;}
static int nvs_commit(nvs_handle_t h){
 if(h==12){assert(!mutex);if(journal_fault==2)return ESP_FAIL;mem_log[mid_id]=mid_write;writes_done++;return 0;}
 ++commits;return 0;
}

typedef int esp_netif_t;
typedef int esp_netif_dhcp_status_t;
typedef int esp_event_base_t;
typedef struct { char string[16]; } esp_ip4_addr_t;
typedef struct {esp_ip4_addr_t ip,gw,netmask;} esp_netif_ip_info_t;
typedef struct {esp_netif_t *esp_netif; esp_ip4_addr_t ip; uint8_t mac[6];} ip_event_assigned_ip_to_client_t;
typedef struct {uint8_t mac[6];} wifi_event_ap_staconnected_t;
typedef struct {uint8_t mac[6]; unsigned reason;} wifi_event_ap_stadisconnected_t;
enum{IP_EVENT=1,WIFI_EVENT,IP_EVENT_ASSIGNED_IP_TO_CLIENT,ESP_EVENT_ANY_ID,
 WIFI_EVENT_AP_START,WIFI_EVENT_AP_STACONNECTED,WIFI_EVENT_AP_STADISCONNECTED,WIFI_EVENT_AP_STOP,
 ESP_NETIF_DHCP_STARTED,ESP_NETIF_OP_GET,ESP_NETIF_OP_SET,WIFI_SECOND_CHAN_NONE,WIFI_SECOND_CHAN_ABOVE,WIFI_SECOND_CHAN_BELOW,ESP_NETIF_ROUTER_SOLICITATION_ADDRESS,
 WIFI_STORAGE_RAM,WIFI_MODE_AP,WIFI_AUTH_WPA2_PSK,WIFI_CIPHER_TYPE_CCMP,WIFI_BAND_MODE_5G_ONLY,WIFI_IF_AP,WIFI_BW20,WIFI_BW40};
enum{WIFI_PROTOCOL_11A=16,WIFI_PROTOCOL_11N=4,WIFI_PROTOCOL_11AC=32,WIFI_PROTOCOL_11AX=64};
typedef int wifi_band_mode_t;
typedef int wifi_bandwidth_t;
typedef int wifi_second_chan_t;
typedef struct{uint8_t mac[6];int8_t rssi;unsigned phy_11a,phy_11n,phy_11ac,phy_11ax;} wifi_sta_info_t;
typedef struct{wifi_sta_info_t sta[8];int num;} wifi_sta_list_t;
typedef struct{int static_rx_buf_num,dynamic_rx_buf_num,dynamic_tx_buf_num,rx_ba_win;} wifi_init_config_t;
typedef struct{struct{char ssid[32],password[64];unsigned ssid_len,channel,max_connection,authmode,pairwise_cipher,beacon_interval,dtim_period;struct{bool required;}pmf_cfg;}ap;} wifi_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() {0}
static int netif,dhcps,band_result,width_result,radio_started,wifi_stop_count,bad_channel,sta_failed,net_down;
static wifi_sta_list_t fake_list;
static wifi_init_config_t applied;
static wifi_config_t radio;
static uint8_t protocol_bits=116,router_option=1;
static bool defer_band,retune_allowed,router_problem;
static bool narrow_width,fail_width;
static unsigned wide_attempts;
static int side_result=WIFI_SECOND_CHAN_NONE;
static unsigned retune_calls;
static int esp_netif_init(void){return 0;}
static int esp_event_loop_create_default(void){return 0;}
static esp_netif_t *esp_netif_create_default_wifi_ap(void){return &netif;}
static int esp_netif_str_to_ip4(const char*s,esp_ip4_addr_t*out){assert(strlen(s)<16);strcpy(out->string,s);return 0;}
static char*esp_ip4addr_ntoa(const esp_ip4_addr_t*ip,char*dst,int len){snprintf(dst,(size_t)len,"%s",ip->string);return dst;}
static int esp_netif_dhcps_stop(esp_netif_t*n){dhcps=0;return 0;}
static int esp_netif_dhcps_start(esp_netif_t*n){dhcps=ESP_NETIF_DHCP_STARTED;return 0;}
static int esp_netif_set_ip_info(esp_netif_t*n,esp_netif_ip_info_t*addr){assert(!strcmp(addr->ip.string,CL_HOST));return 0;}
static int esp_netif_dhcps_option(esp_netif_t*n,int op,int opt,void*p,size_t s){
 assert(s==1&&opt==ESP_NETIF_ROUTER_SOLICITATION_ADDRESS);
 if(op==ESP_NETIF_OP_GET){
  assert(dhcps==ESP_NETIF_DHCP_STARTED);*(uint8_t*)p=router_problem?!router_option:router_option;return 0;
 }
 assert(!dhcps&&op==ESP_NETIF_OP_SET);router_option=*(uint8_t*)p;return 0;
}
static int esp_netif_dhcps_get_status(esp_netif_t*n,int*s){*s=dhcps;return 0;}
static int esp_netif_is_netif_up(esp_netif_t*n){return radio_started&&!net_down;}
static void (*evt_cb)(void*,esp_event_base_t,int32_t,void*);
static void *evt_ctx;
static int esp_event_handler_register(int type,int id,void(*f)(void*,esp_event_base_t,int32_t,void*),void*arg){evt_cb=f;evt_ctx=arg;return 0;}
enum { WIFI_COUNTRY_POLICY_MANUAL = 1 };
typedef struct { char cc[3]; int policy,max_tx_power; } wifi_country_t;
static wifi_country_t test_country={.cc="CN",.policy=1,.max_tx_power=18};
static int mock_country_error, mock_cs_error, mock_cs_calls;
static bool mock_limited;
static int esp_wifi_get_country(wifi_country_t *c){assert(radio_started);*c=test_country;return mock_country_error;}
static int esp_wifi_set_dynamic_cs(bool yes){assert(radio_started&&yes);mock_cs_calls++;return mock_cs_error;}
static int8_t tx_cap=80;
static int tx_set_count, cap_get_failure, cap_set_failure;
static int esp_wifi_get_max_tx_power(int8_t *p){
 assert(radio_started);if(cap_get_failure)return ESP_FAIL;*p=tx_cap;return ESP_OK;
}
static int esp_wifi_set_max_tx_power(int8_t p){
 assert(radio_started&&p<=80&&(p<=tx_cap||tx_cap>=72));
 tx_set_count++;if(cap_set_failure)return ESP_FAIL;if(!mock_limited)tx_cap=p;return ESP_OK;
}
static int esp_wifi_init(wifi_init_config_t*cfg){applied=*cfg;return 0;}
static int esp_wifi_set_storage(int s){assert(s==WIFI_STORAGE_RAM);return 0;}
static int esp_wifi_set_mode(int m){assert(m==WIFI_MODE_AP);return 0;}
static int esp_wifi_set_country_code(const char*s,bool auto_switch){assert(!strcmp(s,"CN")&&!auto_switch);return 0;}
static int esp_wifi_set_config(int i,const wifi_config_t*c){radio=*c;assert(i==WIFI_IF_AP&&valid_channel(c->ap.channel));return 0;}
static int esp_wifi_set_band_mode(int mode){if(defer_band&&!radio_started)return ESP_ERR_WIFI_NOT_STARTED;band_result=mode;return 0;}
static int esp_wifi_set_protocol(int i,uint8_t v){protocol_bits=v;return 0;}
static int esp_wifi_set_bandwidth(int i,int w){
 assert(i==WIFI_IF_AP&&band_result==WIFI_BAND_MODE_5G_ONLY);
 if(w==WIFI_BW40){
  assert(protocol_bits==(WIFI_PROTOCOL_11A|WIFI_PROTOCOL_11N));++wide_attempts;
  if(fail_width)return ESP_FAIL;
 }else assert(w==WIFI_BW20);
 width_result=narrow_width?WIFI_BW20:w;return 0;
}
static int esp_wifi_start(void){radio_started=1;evt_cb(evt_ctx,WIFI_EVENT,WIFI_EVENT_AP_START,NULL);return 0;}
static int esp_wifi_stop(void){++wifi_stop_count;radio_started=0;return 0;}
static int esp_wifi_get_band_mode(int*v){*v=band_result;return 0;}
static int esp_wifi_set_channel(uint8_t ch,wifi_second_chan_t second){
 assert(radio_started&&!fake_list.num&&valid_channel(ch)&&second==WIFI_SECOND_CHAN_NONE);retune_calls++;
 if(retune_allowed)bad_channel=0;
 return 0;
}
static int esp_wifi_get_channel(uint8_t*c,int*s){*c=bad_channel?1:radio.ap.channel;*s=side_result;return 0;}
static int esp_wifi_get_bandwidth(int i,int*w){*w=width_result;return 0;}
static int esp_wifi_get_protocol(int i,uint8_t*p){++protocol_reads;*p=protocol_bits;return 0;}
static int mock_bw_error, aid_changed, aid_calls;
static uint8_t bw0=WIFI_BW20,bw1=WIFI_BW20;
static int esp_wifi_ap_get_sta_aid(const uint8_t *mac,uint16_t *aid) {
 for(int i=0;i<fake_list.num;i++)if(!memcmp(mac,fake_list.sta[i].mac,6)){
   *aid=(uint16_t)(1+i+(aid_changed && aid_calls++%2));return ESP_OK;
 }
 return ESP_FAIL;
}
static int esp_wifi_internal_get_negotiated_bandwidth(int it,uint8_t aid,uint8_t *v) {
 assert(it==WIFI_IF_AP&&aid>0);*v=aid==1?bw0:bw1;return mock_bw_error;
}
static int esp_wifi_ap_get_sta_list(wifi_sta_list_t*l){*l=fake_list;return sta_failed;}

typedef struct {
 const char *uri; size_t content_len; void*user_ctx;
 const char *boot_label,*mode_label,*step_label,*host,*origin,*action,*code,*ssid,*pwd,*ch,*profile,*legacy,*ht40,*ac,*local,*mime;
 size_t read_pos,max_read,loss_at; const unsigned char *body;
 int status;
} httpd_req_t;
typedef int httpd_err_code_t;
typedef void *httpd_handle_t;
typedef struct{int stack_size,max_open_sockets,max_uri_handlers,max_resp_headers,recv_wait_timeout,send_wait_timeout,lru_purge_enable;}httpd_config_t;
typedef struct{const char*uri;int method;int(*handler)(httpd_req_t*);void*user_ctx;}httpd_uri_t;
enum{HTTP_GET,HTTP_POST,HTTPD_400_BAD_REQUEST=400,HTTPD_403_FORBIDDEN=403,HTTPD_500_INTERNAL_SERVER_ERROR=500};
#define HTTPD_DEFAULT_CONFIG() {0}
static int server_error,registered;
static char response[65000];static size_t used;
static int httpd_start(httpd_handle_t *h,const httpd_config_t*c){assert(c->max_uri_handlers>=9);registered=0;*h=&registered;return server_error;}
static int httpd_register_uri_handler(httpd_handle_t h,const httpd_uri_t*r){++registered;return 0;}
static void httpd_stop(httpd_handle_t h){}
static void httpd_resp_set_type(httpd_req_t*r,const char*m){}
static void httpd_resp_set_hdr(httpd_req_t*r,const char*k,const char*v){}
static int httpd_resp_send_chunk(httpd_req_t*r,const char*b,size_t n){
 assert(!mutex&&used+n<sizeof(response));if(n)memcpy(response+used,b,n);used+=n;response[used]=0;r->status=200;return 0;
}
static int httpd_resp_sendstr(httpd_req_t*r,const char*b){return httpd_resp_send_chunk(r,b,strlen(b));}
static int httpd_resp_send_err(httpd_req_t*r,int status,const char*reason){r->status=status;strcpy(response,reason);return 0;}
static const char*header(httpd_req_t*r,const char*k){
 if(!strcmp(k,"Host"))return r->host;
 if(!strcmp(k,"Origin"))return r->origin;
 if(!strcmp(k,"X-CL-Action"))return r->action;
 if(!strcmp(k,"X-CL-Boot"))return r->boot_label;
 if(!strcmp(k,"X-CL-Mode"))return r->mode_label;
 if(!strcmp(k,"X-CL-Step"))return r->step_label;
 if(!strcmp(k,"X-CL-Code"))return r->code;
 if(!strcmp(k,"X-CL-SSID"))return r->ssid;
 if(!strcmp(k,"X-CL-Channel"))return r->ch;
 if(!strcmp(k,"X-CL-Password"))return r->pwd;
 if(!strcmp(k,"X-CL-Profile"))return r->profile;
 if(!strcmp(k,"X-CL-AC"))return r->ac;
 if(!strcmp(k,"X-CL-Legacy"))return r->legacy;
 if(!strcmp(k,"X-CL-HT40"))return r->ht40;
 if(!strcmp(k,"X-CL-Local"))return r->local;
 if(!strcmp(k,"Content-Type"))return r->mime;
 return NULL;
}
static int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*k,char*b,size_t size){
 const char*v=header(r,k);if(!v||strlen(v)>=size)return 1;strcpy(b,v);return 0;
}
static size_t httpd_req_get_hdr_value_len(httpd_req_t*r,const char*k){const char*v=header(r,k);return v?strlen(v):0;}
static int httpd_req_recv(httpd_req_t*r,char*b,size_t size){
 if(r->read_pos>=r->loss_at||r->read_pos>=r->content_len)return -1;
 if(size>r->max_read)size=r->max_read;
 if(size>r->content_len-r->read_pos)size=r->content_len-r->read_pos;
 memcpy(b,r->body+r->read_pos,size);r->read_pos+=size;now_us+=30;return (int)size;
}
#define ESP_CHIP_ID_ESP32C5 23
#define ESP_APP_DESC_MAGIC_WORD 0xabcd5432U
#define ESP_IMAGE_HEADER_MAGIC 233
typedef struct{uint8_t magic,skip[11];uint16_t chip_id;uint8_t rest[10];}esp_image_header_t;
typedef struct{uint32_t addr,len;}esp_image_segment_header_t;
typedef struct{uint32_t magic_word,skip[3];char version[32],project_name[32];uint8_t pad[100],mmu_page_size,spi_flash_mode,pad2[74];}esp_app_desc_t;
_Static_assert(sizeof(esp_app_desc_t)==256,"test app descriptor");
typedef struct{uint32_t type,subtype,address,size;}esp_partition_t;
typedef struct{uint32_t offset,size;}esp_partition_pos_t;
typedef struct{uint32_t image_len;}esp_image_metadata_t;
typedef int esp_ota_img_states_t;
typedef int esp_ota_handle_t;
enum{ESP_PARTITION_TYPE_APP=0,ESP_PARTITION_SUBTYPE_APP_OTA_0=16,ESP_PARTITION_SUBTYPE_APP_OTA_1=17,ESP_OTA_IMG_PENDING_VERIFY,ESP_OTA_IMG_VALID,OTA_WITH_SEQUENTIAL_WRITES,ESP_IMAGE_VERIFY_SILENT};
static esp_partition_t slot_a={0,16,0x10000,0x400000},slot_b={0,17,0x410000,0x400000};
static esp_app_desc_t me={.magic_word=ESP_APP_DESC_MAGIC_WORD,.version="1.0.0",.project_name="corsairlink",.mmu_page_size=16,.spi_flash_mode=3};
static int slot_state=ESP_OTA_IMG_VALID,start_writes,aborted,finished,selected,mark_fail,ota_fail,slot_fail;
static unsigned written;
static const esp_app_desc_t *esp_app_get_description(void){return &me;}
static const esp_partition_t*esp_ota_get_running_partition(void){return &slot_a;}
static const esp_partition_t*esp_ota_get_boot_partition(void){return selected?&slot_b:&slot_a;}
static int esp_ota_get_state_partition(const esp_partition_t*p,int*s){*s=slot_state;return slot_fail;}
static int esp_ota_mark_app_valid_cancel_rollback(void){if(mark_fail)return 1;slot_state=ESP_OTA_IMG_VALID;return 0;}
static int esp_ota_get_app_partition_count(void){return 2;}
static const esp_partition_t*esp_ota_get_next_update_partition(void*p){return &slot_b;}
static int esp_ota_begin(const esp_partition_t*part,size_t size,int*h){
 assert(part==&slot_b&&size==OTA_WITH_SEQUENTIAL_WRITES);*h=100;written=0;++start_writes;return ota_fail==1;
}
static int esp_ota_write(int h,void*b,size_t n){assert(h==100&&n<=2048);written+=(unsigned)n;return ota_fail==2;}
static void esp_ota_abort(int h){assert(h==100);++aborted;}
static int esp_ota_end(int h){assert(h==100);++finished;return ota_fail==3;}
static int esp_image_verify(int mode,esp_partition_pos_t*pos,esp_image_metadata_t*meta){assert(pos->offset==slot_b.address);meta->image_len=written+(ota_fail==5);return ota_fail==4;}
static int esp_ota_set_boot_partition(const esp_partition_t*part){assert(part==&slot_b);if(ota_fail==6)return 1;selected=1;return 0;}
