#!/usr/bin/env python3
"""Host-only radio collector test. Requires Python 3 and a host C compiler, no board or IDF."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


SDK = r"""
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define ESP_OK 0
typedef struct {uint16_t rx_buf_fullcnt,rx_fifo_ovfcnt,rx_fcs_err;} esp_test_hw_rx_statistics_t;
int esp_wifi_enable_rx_statistics(bool on,bool mu);
int esp_test_get_hw_rx_statistics(esp_test_hw_rx_statistics_t *p);
typedef enum { ESP_WIFI_ACI_VO, ESP_WIFI_ACI_VI, ESP_WIFI_ACI_BE, ESP_WIFI_ACI_BK } esp_wifi_aci_t;
typedef enum { TEST_TX_SUCCESS, TEST_TX_FAIL_RTS, TEST_TX_WAIT_CTS, TEST_TX_FAIL_CTS,
               TEST_TX_FAIL_DATA, TEST_TX_WAIT_ACK, TEST_TX_FAIL_MAX } esp_test_tx_fail_state_t;
typedef struct { uint32_t match[4][10], count; } esp_test_tx_fail_statistics_t;
typedef struct {
    uint32_t retry_edca, retry_tb, tx_succ, tx_complete, tx_no_mem, timeout;
    uint32_t rx_ack, rx_ba, collision, tx_seq_max_rtt, tx_tot_rtt, tb_times, tb_last, tx_enable;
} esp_test_tx_statistics_t;
int esp_wifi_enable_tx_statistics(esp_wifi_aci_t, bool);
int esp_wifi_get_tx_statistics(esp_wifi_aci_t, esp_test_tx_statistics_t *, esp_test_tx_fail_statistics_t *);
"""

MAIN = r"""
#include <assert.h>
#include <stddef.h>
#include "radio_stats.h"
#include "sdkconfig.h"
_Static_assert(sizeof(radio_stats_t) == 24 && offsetof(radio_stats_t, retry) == 4 &&
               offsetof(radio_stats_t, timeout) == 20, "aggregate ABI changed");
_Static_assert(sizeof(radio_ac_t) == 40 && sizeof(radio_detail_t) == 84, "detail size changed");

static void empty_ac(radio_ac_t a) {
    assert(!(a.retry | a.success | a.ack | a.ba | a.collision | a.wait_ack | a.wait_cts |
             a.seq_max | a.total_rtt | a.attempts));
}
static void empty_cache(void) {
    radio_detail_t d = radio_detail_read_cached();
    assert(!d.mask);
    empty_ac(d.be); empty_ac(d.vi);
}
static void invalid(int mask) {
    radio_stats_t a = radio_stats_read();
    assert(!a.valid && a.ac_mask == mask && !(a.retry | a.done | a.success | a.no_mem | a.timeout));
    empty_cache();
}

#if CONFIG_ESP_WIFI_ENABLE_WIFI_TX_STATS && CONFIG_SOC_WIFI_HE_SUPPORT
#include "esp_wifi.h"
static int rx_enable_error, rx_read_error, rx_calls;
int esp_wifi_enable_rx_statistics(bool on,bool mu){assert(on&&!mu);return rx_enable_error;}
int esp_test_get_hw_rx_statistics(esp_test_hw_rx_statistics_t *p){
    rx_calls++; *p=(esp_test_hw_rx_statistics_t){0,1,65535}; return rx_read_error;
}
static unsigned available, fail, calls[4], turn, wrap, omit;
int esp_wifi_enable_tx_statistics(esp_wifi_aci_t ac, bool on) {
    assert(on && ac == (turn++ % 2 ? ESP_WIFI_ACI_VI : ESP_WIFI_ACI_BE));
    return available & (1u << ac) ? ESP_OK : -1;
}
int esp_wifi_get_tx_statistics(esp_wifi_aci_t ac, esp_test_tx_statistics_t *t,
                               esp_test_tx_fail_statistics_t *f) {
    assert(available & (1u << ac));
    ++calls[ac];
    if (fail & (1u << ac)) return -1;
    uint32_t v = ac == ESP_WIFI_ACI_BE ? 100 : 200;
    *t = (esp_test_tx_statistics_t) {
        .retry_edca = wrap ? UINT32_MAX : v, .retry_tb = 4, .tx_succ = v+1,
        .tx_complete = v+2, .tx_no_mem = v+3, .timeout = v+5, .rx_ack = v+6, .rx_ba = v+7,
        .collision = v+8, .tx_seq_max_rtt = v+9, .tx_tot_rtt = v+10,
        .tb_times = 18, .tb_last = 7, .tx_enable = wrap ? UINT32_MAX : v
    };
    if (!(omit && ac == ESP_WIFI_ACI_VI)) {
        f[TEST_TX_WAIT_ACK].count = v+12;
        f[TEST_TX_WAIT_CTS].count = v+13;
    }
    return ESP_OK;
}
static void check(radio_ac_t a, uint32_t v) {
    assert(a.retry == v+4 && a.success == v+1 && a.ack == v+6 && a.ba == v+7);
    assert(a.collision == v+8 && a.wait_ack == v+12 && a.wait_cts == v+13);
    assert(a.seq_max == v+9 && a.total_rtt == v+10 && a.attempts == v+11);
}
#endif
int main(void) {
    empty_cache();
#if CONFIG_ESP_WIFI_ENABLE_WIFI_TX_STATS && CONFIG_SOC_WIFI_HE_SUPPORT
    assert(!radio_rx_read().valid && !rx_calls);
    rx_enable_error=-1; radio_rx_start(); assert(!radio_rx_read().valid && !rx_calls);
    rx_enable_error=0; radio_rx_start(); radio_rx_t rx=radio_rx_read();
    assert(rx.valid && rx.full==0 && rx.fifo==1 && rx.fcs==65535 && rx_calls==1);
    rx_read_error=-1; rx=radio_rx_read(); assert(!rx.valid && !rx.fcs && !rx.fifo && rx_calls==2);
    rx_read_error=0; assert(radio_rx_read().valid && rx_calls==3);
    available=6; radio_stats_start(); empty_cache();
    radio_stats_t a = radio_stats_read();
    assert(a.valid && a.ac_mask==6 && a.retry==308 && a.success==302);
    assert(a.done==304 && a.no_mem==306 && a.timeout==310);
    for (unsigned i=0;i<8;i++) {
        radio_detail_t d = radio_detail_read_cached();
        assert(d.mask==6); check(d.be,100); check(d.vi,200);
    }
    assert(calls[1]==1 && calls[2]==1);  // no cached read polls the SDK
    fail=2; invalid(6);                 // second queue fails after a valid BE read
    assert(calls[1]==2 && calls[2]==2);
    fail=4; invalid(6);                 // first queue fails, no partial snapshot
    assert(calls[1]==2 && calls[2]==3);
    fail=0; omit=1; wrap=1;
    a=radio_stats_read();
    radio_detail_t d=radio_detail_read_cached();
    assert(a.valid && a.retry==6 && d.mask==6 && d.be.retry==3 && d.vi.retry==3);
    assert(d.be.attempts==10 && d.vi.attempts==10);
    assert(d.be.wait_ack==112 && d.be.wait_cts==113 && !(d.vi.wait_ack | d.vi.wait_cts));
    omit=wrap=0;
    for (available=2;available<=4;available+=2) {
        radio_stats_start(); empty_cache(); a=radio_stats_read(); d=radio_detail_read_cached();
        assert(a.valid && a.ac_mask==available && d.mask==available);
        if (available==2) { empty_ac(d.be); check(d.vi,200); assert(a.retry==204); }
        else { empty_ac(d.vi); check(d.be,100); assert(a.retry==104); }
    }
    assert(calls[1]==4 && calls[2]==5 && !(calls[0]|calls[3]));
    available=0;
#endif
    radio_stats_start(); invalid(0);
    return 0;
}
"""


def run():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--no-sanitize',action='store_true')
    flags=['-std=c11','-O1','-g','-Wall','-Wextra','-Werror','-I.']
    if not parser.parse_args().no_sanitize:
        flags+=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer']
    source=Path(__file__).resolve().parents[1]/'main'
    for stats,he in [(1,1),(0,1),(1,0)]:
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)
            for name in ('radio_stats.h','radio_stats.c'):
                shutil.copyfile(source/name,path/name)
            (path/'sdkconfig.h').write_text(
                f'#define CONFIG_ESP_WIFI_ENABLE_WIFI_RX_STATS {stats}\n#define CONFIG_ESP_WIFI_ENABLE_WIFI_TX_STATS {stats}\n#define CONFIG_SOC_WIFI_HE_SUPPORT {he}\n')
            if stats and he:
                (path/'esp_wifi.h').write_text(SDK)
                (path/'esp_wifi_he.h').touch()
                (path/'esp_private').mkdir()
                (path/'esp_private/esp_wifi_he_private.h').touch()
            (path/'host.c').write_text(MAIN)
            subprocess.run([os.getenv('CC','cc'),*flags,'host.c','radio_stats.c','-o','host'],cwd=tmp,check=True)
            subprocess.run(['./host'],cwd=tmp,check=True)
            print(f'PASS radio collector (synthetic SDK stats={stats} HE={he})')


if __name__=='__main__':
    run()
