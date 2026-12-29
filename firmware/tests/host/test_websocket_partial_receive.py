#!/usr/bin/env python3
"""Exercise the pinned WebSocket parser when TCP pauses inside a frame.

Compile the real parser and receive function; only sockets and the clock are
stubbed. A partial payload must retain its opcode, FIN bit and remaining bytes
so an inner TLS BIO can consume it without treating it as a new continuation.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ZEPHYR = ROOT.parent / "zephyr"


def function(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#define LOG_LEVEL 0
#define LOG_LEVEL_DBG 4
#define NET_DBG(...) ((void)0)
#define MIN(a,b) ((a)<(b)?(a):(b))
#define PART_OF_ARRAY(a,p) ((p)==&(a)[0])
#define ZSOCK_MSG_DONTWAIT 1
#define SYS_FOREVER_MS (-1)
#define WEBSOCKET_FLAG_FINAL 1U
#define WEBSOCKET_FLAG_TEXT 2U
#define WEBSOCKET_FLAG_BINARY 4U
#define WEBSOCKET_FLAG_CLOSE 8U
#define WEBSOCKET_FLAG_PING 16U
#define WEBSOCKET_FLAG_PONG 32U
#define WEBSOCKET_OPCODE_CONTINUE 0
#define WEBSOCKET_OPCODE_DATA_TEXT 1
#define WEBSOCKET_OPCODE_DATA_BINARY 2
#define WEBSOCKET_OPCODE_CLOSE 8
#define WEBSOCKET_OPCODE_PING 9
#define WEBSOCKET_OPCODE_PONG 10
typedef int k_timeout_t;
typedef int k_timepoint_t;
#define K_FOREVER (-1)
#define K_MSEC(n) (n)
static int sys_timepoint_calc(int n) { return n; }
static int sys_timepoint_timeout(int n) { return n; }
static int timeout_to_ms(int *n) { return *n; }
enum websocket_parser_state {
 WEBSOCKET_PARSER_STATE_OPCODE, WEBSOCKET_PARSER_STATE_LENGTH,
 WEBSOCKET_PARSER_STATE_EXT_LEN, WEBSOCKET_PARSER_STATE_MASK,
 WEBSOCKET_PARSER_STATE_PAYLOAD
};
struct websocket_buffer { uint8_t *buf; size_t size, count; };
struct websocket_context {
 struct websocket_buffer recv_buf;
 int real_sock;
 uint32_t masking_value, message_type;
 uint64_t message_len, parser_remaining;
 enum websocket_parser_state parser_state;
 bool masked, owner_driven_close, peer_closed;
};
static struct websocket_context contexts[1];
static const uint8_t *input;
static size_t input_len, input_pos, gap_at;
static bool gap_pending;
static uint8_t storage[64];
static void *zvfs_get_fd_obj(int fd, void *unused, int flags) {
 (void)unused; (void)flags; return fd==3 ? &contexts[0] : NULL;
}
static int wait_rx(int fd, int timeout) {
 assert(fd==4 && timeout==1000);
 if (gap_pending && input_pos==gap_at) { gap_pending=false; return -EAGAIN; }
 return input_pos<input_len ? 0 : -EAGAIN;
}
static int zsock_recv(int fd, void *out, size_t size, int flags) {
 assert(fd==4 && flags==ZSOCK_MSG_DONTWAIT);
 size_t count=MIN(size,input_len-input_pos);
 if(gap_pending) count=MIN(count,gap_at-input_pos);
 memcpy(out,input+input_pos,count); input_pos+=count; return (int)count;
}
static void setup(const uint8_t *bytes,size_t count,size_t gap) {
 memset(contexts,0,sizeof(contexts));
 contexts[0].real_sock=4; contexts[0].owner_driven_close=true;
 contexts[0].recv_buf=(struct websocket_buffer){storage,sizeof(storage),0};
 input=bytes;input_len=count;input_pos=0;gap_at=gap;gap_pending=true;
}
'''

CASES = r'''
int main(int argc,char **argv) {
 assert(argc==2); int test=atoi(argv[1]);
 uint8_t out[64]; uint32_t flags=0xdeadbeefU; uint64_t remaining=999;
 const uint8_t plain[]={0x82,6,'a','b','c','d','e','f'};
 const uint8_t masked[]={0x82,0x86,1,2,3,4,'a'^1,'b'^2,'c'^3,'d'^4,'e'^1,'f'^2};
 if(test==1 || test==2) {
  setup(test==1 ? plain : masked,test==1 ? sizeof(plain) : sizeof(masked),test==1 ? 5 : 9);
  assert(websocket_recv_msg(3,out,sizeof(out),&flags,&remaining,1000)==3);
  assert(flags==(WEBSOCKET_FLAG_BINARY|WEBSOCKET_FLAG_FINAL) && remaining==3);
  assert(memcmp(out,"abc",3)==0);
  assert(websocket_recv_msg(3,out,sizeof(out),&flags,&remaining,1000)==3);
  assert(flags==(WEBSOCKET_FLAG_BINARY|WEBSOCKET_FLAG_FINAL) && remaining==0);
  assert(memcmp(out,"def",3)==0);
 } else if(test==3) {
  setup(plain,sizeof(plain),1);
  assert(websocket_recv_msg(3,out,sizeof(out),&flags,&remaining,1000)==-EAGAIN);
  assert(websocket_recv_msg(3,out,sizeof(out),&flags,&remaining,1000)==6);
  assert(flags==(WEBSOCKET_FLAG_BINARY|WEBSOCKET_FLAG_FINAL) && remaining==0);
  assert(memcmp(out,"abcdef",6)==0);
 } else if(test==4) {
  setup(plain,sizeof(plain),sizeof(plain));
  assert(websocket_recv_msg(3,out,sizeof(out),NULL,NULL,1000)==6);
  assert(memcmp(out,"abcdef",6)==0);
 } else { assert(!"unknown test"); }
 return 0;
}
'''


class PartialReceiveTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        source = (ZEPHYR / "subsys/net/lib/websocket/websocket.c").read_text()
        functions = "\n".join(function(source, signature) for signature in (
            "static uint32_t websocket_opcode2flag(",
            "static int websocket_parse(",
            "int websocket_recv_msg(",
        ))
        cls.directory = tempfile.TemporaryDirectory(prefix="esp32-websocket-partial-")
        cls.addClassCleanup(cls.directory.cleanup)
        file = Path(cls.directory.name) / "receive.c"
        cls.binary = file.with_suffix("")
        file.write_text(HARNESS + functions + CASES)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-g", str(file), "-o", str(cls.binary)], check=True)

    def check_case(self, case):
        subprocess.run([str(self.binary), str(case)], check=True)

    def test_partial_unmasked_frame_retains_metadata(self):
        self.check_case(1)

    def test_partial_masked_frame_retains_metadata_and_mask_offset(self):
        self.check_case(2)

    def test_pause_in_header_does_not_report_payload(self):
        self.check_case(3)

    def test_metadata_pointers_remain_optional(self):
        self.check_case(4)


if __name__ == "__main__":
    unittest.main()
