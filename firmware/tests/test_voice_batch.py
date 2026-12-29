"""Compile the actual single-owner WSS uplink against a constrained fake socket."""
from pathlib import Path
import subprocess
import tempfile
import unittest

APP = Path(__file__).resolve().parents[1] / "apps/device_runtime"


class VoiceBatch(unittest.TestCase):
    def test_masked_boundaries_deadline_failure_and_cancel(self):
        source = (APP / "src/network/voice_link.c").read_text()
        part = source[source.index("/* No resubmission"):source.index("int link_read(")]
        unit = r"""
#include <assert.h>
#include <stdint.h>
#include "dmi_audio.h"
#define CONFIG_DMIS31_AUDIO_CHECK 1
#define DMI_VOICE_HEADER 32
static uint32_t sys_get_be32(const uint8_t *p) {
    return (uint32_t)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}
static void sys_put_be32(uint32_t n,uint8_t *p) {
    p[0]=n>>24;p[1]=n>>16;p[2]=n>>8;p[3]=n;
}
#define ARG_UNUSED(x) ((void)(x))
#define CONFIG_DMIS31_SEND_MS 1000
#define CONFIG_DMIS31_UPLINK_FRAMES 4
#define CONFIG_MBEDTLS_SSL_OUT_CONTENT_LEN 4096
#include "voice_batch.h"
enum { DMI_VOICE_AUDIO=2, DMI_VOICE_CANCEL=4, DMI_VOICE_PROGRESS=6, DMI_VOICE_DRAINED=7,
       WEBSOCKET_OPCODE_DATA_BINARY=2,
       ZSOCK_MSG_DONTWAIT=1, ZSOCK_POLLOUT=2, ZSOCK_POLLERR=4, ZSOCK_POLLHUP=8,
       ZSOCK_POLLNVAL=16, CHECK_WRITE=2, CHECK_ENCODE=1 };
struct zsock_pollfd {int fd, events, revents;};
static struct voice_batch uplink;
static bool write_failed;
static unsigned count, used, key_id, failed, controls, acknowledgements, writes;
static int tcp=1, ws=2, now, inject;
static uint8_t wire[8192];
static int k_uptime_get(void) {return now;}
static int sys_csrand_get(void *key, size_t n) {memset(key, ++key_id, n);return 0;}
static int zsock_send(int fd,const void *data,size_t len,int flags) {
    assert(fd==tcp && flags==ZSOCK_MSG_DONTWAIT);
    if (inject==1) {inject=0;errno=EAGAIN;return -1;}
    if (inject==4) {inject=0;now+=1001;errno=EAGAIN;return -1;}
    if (inject==2) {errno=ENOTCONN;return -1;}
    if (inject==3) {now+=CONFIG_DMIS31_SEND_MS;errno=EAGAIN;return -1;}
    ++writes;
    if (len>70) len=70;
    assert(used+len<=sizeof wire);
    memcpy(wire+used,data,len); used+=len; return len;
}
static int zsock_poll(struct zsock_pollfd *p,int n,int ms) {
    assert(n==1 && ms>0);p->revents=ZSOCK_POLLOUT;return 1;
}
static void check_audio_write(unsigned ms) {(void)ms;}
static void check_audio_ack(unsigned ms) {assert(ms==0);++acknowledgements;}
static void check_audio_sent(unsigned n) {count+=n;}
static void check_audio_exit(int c,int err,int peer) {
    assert(c==CHECK_WRITE && err<0 && !peer); failed=-err;
}
static int dmi_voice_pack_opus(uint8_t *f,int n) {(void)f;return n;}
static int websocket_send_msg(int fd,uint8_t *f,int n,int op,bool mask,bool final,int ms) {
    assert(fd==ws && f && op==2 && mask && final && ms>0 && !uplink.used);
    controls++;return n;
}
#if CONFIG_DMIS31_UPLINK_FRAMES > 1
""" + part + r"""
int main(void) {
    uint8_t frame[1500]={0,0,0,DMI_VOICE_AUDIO};
    int sizes[]={125,126,300,32}; inject=1;
    for (unsigned i=0;i<4;i++) {
        assert(!count && !used);
        assert(link_send(frame,sizes[i]));
    }
    assert(count==4 && !uplink.used);
    unsigned pos=0;
    for (unsigned i=0;i<4;i++) {
        assert(wire[pos++]==0x82 && (wire[pos]&128));
        int n=wire[pos++]&127;
        if (n==126) {n=wire[pos]*256+wire[pos+1];pos+=2;}
        assert(n==sizes[i]);
        for (unsigned j=0;j<4;j++) assert(wire[pos++]==i+1);
        for (int j=0;j<n;j++) assert((wire[pos++]^(i+1))==frame[j]);
    }
    assert(pos==used);
    assert(link_send(frame,80));
    assert(!voice_batch_due(&uplink,79) && voice_batch_due(&uplink,80));
    frame[3]=3;assert(link_send(frame,32) && count==5 && controls==1);
    frame[3]=2;assert(link_send(frame,80));
    assert(link_send(frame,80) && link_send(frame,80));
    size_t erased=uplink.used;
    sys_put_be32(258,frame+28);
    frame[3]=4;assert(link_send(frame,32) && count==5 && controls==2);
    assert(sys_get_be32(frame+28)==255 && !uplink.frames);
    for (size_t i=0;i<erased;i++) assert(!uplink.bytes[i]);
    assert(!voice_batch_due(&uplink,1000));
    for (int kind=DMI_VOICE_PROGRESS;kind<=DMI_VOICE_DRAINED;++kind) {
        frame[3]=kind;
        unsigned start=used, before=writes;
        assert(link_send(frame,36) && count==5 && controls==2);
        assert(writes==before+1 && used==start+42 && !uplink.used);
        assert(wire[start]==0x82 && wire[start+1]==(0x80|36));
        for (unsigned j=0;j<36;j++)
            assert((wire[start+6+j]^wire[start+2+(j%4)])==frame[j]);
    }
    assert(acknowledgements==2);
    frame[3]=2;assert(link_send(frame,80));
    frame[3]=4;sys_put_be32(1,frame+28);
    assert(!link_send(frame,32) && !uplink.frames && controls==2);
    for (int i=2;i<=3;i++) {
        frame[3]=2;write_failed=false;inject=i;
        assert(link_send(frame,80));
        frame[3]=3;assert(!link_send(frame,32));
        assert(write_failed && !uplink.used && count==5 && controls==2);
        assert(failed==(unsigned)(i==2 ? ENOTCONN : ETIMEDOUT));
        assert(!link_send(frame,32));
    }
    frame[3]=2;write_failed=false;inject=4;
    assert(link_send(frame,80));
    frame[3]=3;
    if (CONFIG_DMIS31_SEND_MS > 1001) {
        assert(link_send(frame,32) && count==6 && controls==3 && !uplink.used);
    } else {
        assert(!link_send(frame,32) && count==5 && controls==2 && failed==ETIMEDOUT);
    }
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test"
            for deadline in (1000, 2200):
                source = unit.replace("#define CONFIG_DMIS31_SEND_MS 1000",
                                      f"#define CONFIG_DMIS31_SEND_MS {deadline}")
                subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-x", "c",
                            "-I", APP / "include/audio", "-I", APP / "include/network",
                            "-", "-o", exe], input=source, check=True, text=True)
                subprocess.run([exe], check=True, timeout=5)
