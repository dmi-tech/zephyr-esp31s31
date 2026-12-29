#!/usr/bin/env python3
"""Compile the actual transport-selection function against bounded host stubs.

The WSS protocol is tested separately in wss_bio; this checks integration policy
and ownership. No network, provisioning, signing or flash operation is performed.
"""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def production_function(name):
    source = (ROOT / "apps/ota/transport/src/ota_transport.c").read_text()
    start = source.index("static int " + name + "(")
    body = source.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <limits.h>
#include <errno.h>
#include <string.h>
#define CONFIG_OTAFLEET_OTA_PUBLIC_RELAY 1
#define CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION ".bss"
struct otafleet_ota_provisioning {
 const char *control_relay_host, *control_host, *control_port;
 int tls_ca_tag, tls_identity_tag, relay_ca_tag, artifact_ca_tag;
};
struct http_request { int unused; };
static int https_stage_error(const char *stage, int result) {
 (void)stage; return result;
}
struct otafleet_ota_wss_session { bool owns; };
static int connects, direct, requests, opens, closed, unlocked, clears;
static int connection_result, session_result, http_result;
static uint32_t budget;
static bool sent_identity;
static const char *connected_host;
static void reset(void) {
 connects=direct=requests=opens=closed=unlocked=clears=0;
 connection_result=11; session_result=0; http_result=31;
 budget=5000; sent_identity=true; connected_host=NULL;
}
static int otafleet_wss_validate_host(const char *host) {
 return host && host[0] && !strchr(host,'/') ? 0 : -EINVAL;
}
static int https_connect_with_identity(const struct otafleet_ota_provisioning *p,
 const char *host,const char *port,int64_t deadline,int32_t ca_tag,bool identity) {
 (void)p; assert(!strcmp(port,"443")); assert(deadline==60000);
 assert(ca_tag==4101 || ca_tag==4103);
 connects++; sent_identity=identity; connected_host=host;
 return connection_result;
}
static int https_connect(const struct otafleet_ota_provisioning *p,
 const char *host,const char *port,int64_t deadline) {
 direct++; return https_connect_with_identity(p,host,port,deadline,p->tls_ca_tag,true);
}
static void https_disconnect(int fd) { assert(fd==11); closed++; unlocked++; }
static void transport_tls_unlock(void) { unlocked++; }
static void clear_control_buffer(void) { clears++; }
static void transport_progress(void) {}
static uint32_t request_budget_remaining_ms(int64_t d) { assert(d==60000); return budget; }
static uint32_t request_io_timeout_ms(int64_t d) { return request_budget_remaining_ms(d); }
static int http_client_req(int fd, struct http_request *r,uint32_t t,void *u) {
 assert(fd==11 && r && u && t==budget); requests++; return http_result;
}
static void otafleet_ota_wss_session_init(struct otafleet_ota_wss_session *s) { s->owns=false; }
static void otafleet_ota_wss_session_close(struct otafleet_ota_wss_session *s) {
 if(s->owns) {closed++; s->owns=false;}
}
static int otafleet_ota_wss_session_open_verified(struct otafleet_ota_wss_session *s,
 int fd,const char *relay,const char *host,int ca,int id,int32_t t,void (*progress)(void)) {
 assert(fd==11 && !strcmp(relay,"public.example") && !strcmp(host,"gateway.example"));
 assert(ca==4101 && id==4102 && t==(int32_t)budget && progress);
 opens++; s->owns=true;
 if(session_result) otafleet_ota_wss_session_close(s);
 return session_result;
}
static int otafleet_ota_wss_http_request(struct otafleet_ota_wss_session *s,
 struct http_request *r,int32_t t,void *u,void (*progress)(void)) {
 assert(s->owns && r && u && t==(int32_t)budget && progress);
 requests++; otafleet_ota_wss_session_close(s); return http_result;
}
'''

CASES = r'''
int main(void) {
 struct otafleet_ota_provisioning p={"","gateway.example","443",4101,4102,4103,4104};
 struct http_request request={0}; int user=1;
 reset();
 assert(control_http_request(&p,&request,60000,&user)==31);
 assert(direct==1 && opens==0 && sent_identity && closed==1 && unlocked==1 && clears==1);
 p.control_relay_host="public.example";
 reset();
 assert(control_http_request(&p,&request,60000,&user)==31);
 assert(direct==0 && opens==1 && !sent_identity && !strcmp(connected_host,"public.example"));
 assert(requests==1 && closed==1 && unlocked==1 && clears==1);
 reset(); session_result=-EACCES;
 assert(control_http_request(&p,&request,60000,&user)==-EACCES);
 assert(direct==0 && requests==0 && closed==1 && unlocked==1);
 reset(); http_result=-EPROTO;
 assert(control_http_request(&p,&request,60000,&user)==-EPROTO);
 assert(direct==0 && requests==1 && closed==1 && unlocked==1);
 reset(); budget=0;
 assert(control_http_request(&p,&request,60000,&user)==-ETIMEDOUT);
 assert(opens==0 && requests==0 && closed==1 && unlocked==1);
 reset(); connection_result=-ETIMEDOUT;
 assert(control_http_request(&p,&request,60000,&user)==-ETIMEDOUT);
 assert(opens==0 && direct==0 && closed==0 && unlocked==0);
 reset(); p.control_relay_host="https://invalid.example";
 assert(control_http_request(&p,&request,60000,&user)==-EINVAL && connects==0);
 reset(); p.control_relay_host="public.example"; p.tls_identity_tag=0;
 assert(control_http_request(&p,&request,60000,&user)==-EINVAL && connects==0);
 return 0;
}
'''


class PublicControlTests(unittest.TestCase):
    def test_control_requests_do_not_race_empty_status_with_relay_close(self):
        source = (ROOT / "apps/ota/transport/src/ota_transport.c").read_text()
        control = source[:source.index("int otafleet_ota_download_artifact")]
        # Poll, Wi-Fi provisioning, durable-event reconciliation and event
        # submission all use the same persistent control connection contract.
        self.assertEqual(control.count('"Connection: keep-alive\\r\\n"'), 4)
        self.assertNotIn('"Connection: close\\r\\n"', control)

    def test_positive_http_byte_count_is_not_reported_as_relay_failure(self):
        source = production_function("control_http_request")
        call = source.index("otafleet_ota_wss_http_request")
        guard = source.index("if (result", call)
        self.assertEqual(source[guard:source.index("{", guard)].strip(),
                         "if (result < 0)")

    def test_relay_failures_name_the_failed_transport_boundary(self):
        source = (ROOT / "apps/ota/transport/src/ota_transport.c").read_text()
        self.assertIn('"relay-upgrade-or-inner-mtls"', source)
        self.assertIn('"control-http-over-relay"', source)

    def test_runtime_reports_the_exact_failed_network_stage(self):
        source = (ROOT / "apps/device_runtime/src/main.c").read_text()
        self.assertNotIn("Network time is unavailable", source)
        for stage in (
            '"network readiness"',
            '"DNS policy"',
            '"network time synchronization"',
            '"authenticated control-plane proof"',
        ):
            self.assertIn("network_attempt_stage = " + stage, source)
        self.assertIn('"%s failed; HTTPS remains fail-closed: %d"', source)

    def test_public_firmware_hostname_with_network_and_tls_failures(self):
        failures = r'''
int main(void) {
 struct otafleet_ota_provisioning p={"public.example","gateway.example","443",4101,4102,4103,4104};
 struct http_request request={0}; int user=1;
 int failures[]={-ETIMEDOUT,-EHOSTUNREACH,-ECONNRESET,-EACCES,-EPROTO};
 reset();
 assert(control_http_request(&p,&request,60000,&user)==31);
 assert(!strcmp(connected_host,"public.example") && direct==0 && !sent_identity);
 for(unsigned int i=0;i<sizeof(failures)/sizeof(failures[0]);i++) {
  reset(); connection_result=failures[i];
  assert(control_http_request(&p,&request,60000,&user)==failures[i]);
  assert(direct==0 && opens==0 && requests==0 && closed==0);
  reset(); session_result=failures[i];
  assert(control_http_request(&p,&request,60000,&user)==failures[i]);
  assert(direct==0 && requests==0 && closed==1 && unlocked==1);
  reset(); http_result=failures[i];
  assert(control_http_request(&p,&request,60000,&user)==failures[i]);
  assert(direct==0 && requests==1 && closed==1 && unlocked==1);
 }
 return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="public-control-faults-") as tmp:
            source = Path(tmp) / "test.c"
            binary = Path(tmp) / "test"
            source.write_text((HARNESS + production_function("control_http_request") + failures)
                              .replace("public.example", "fw.dmi.io.vn"))
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-g", str(source),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_runtime_large_buffers_use_external_psram(self):
        board_config = (
            ROOT
            / "apps/device_runtime/boards/esp32s3_devkitc_esp32s3_procpu.conf"
        ).read_text(encoding="utf-8")

        self.assertIn(
            'CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFERS_IN_EXTERNAL_RAM=y',
            board_config,
        )
        self.assertIn(
            'CONFIG_OTAFLEET_RUNTIME_LARGE_BUFFER_MEMORY_REGION=".ext_ram.bss"',
            board_config,
        )

    def test_transport_selection_and_cleanup(self):
        with tempfile.TemporaryDirectory(prefix="mcxn947-public-control-") as tmp:
            source = Path(tmp) / "test.c"
            binary = Path(tmp) / "test"
            source.write_text(HARNESS + production_function("control_http_request") + CASES)
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-fsanitize=address,undefined", "-g", str(source),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)

    def test_relay_configuration_never_falls_back_when_feature_is_disabled(self):
        case = r'''
int main(void) {
 struct otafleet_ota_provisioning p={"public.example","gateway.example","443",4101,4102,4103,4104};
 struct http_request request={0}; int user=1;
 reset();
 assert(control_http_request(&p,&request,60000,&user)==-ENOTSUP);
 assert(connects==0 && direct==0 && requests==0);
 p.control_relay_host="";
 assert(control_http_request(&p,&request,60000,&user)==31);
 assert(direct==1 && sent_identity && closed==1 && unlocked==1);
 return 0;
}
'''
        with tempfile.TemporaryDirectory(prefix="mcxn947-private-control-") as tmp:
            source = Path(tmp) / "test.c"
            binary = Path(tmp) / "test"
            source.write_text(HARNESS + "\n#undef CONFIG_OTAFLEET_OTA_PUBLIC_RELAY\n"
                              + production_function("control_http_request") + case)
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                            "-Wno-unused-function", "-fsanitize=address,undefined",
                            "-g", str(source), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
