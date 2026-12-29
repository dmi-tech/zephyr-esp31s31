"""Compile the actual artifact downloader to check credential selection and errors."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#define PSA_HASH_OPERATION_INIT 0
#define PSA_ALG_SHA_256 1
#define PSA_SUCCESS 0
#define CONTROL_REQUEST_TIMEOUT_MS 1000
#define ARTIFACT_HTTP_TIMEOUT_MS 5000
#define HTTP_GET 0
struct otafleet_ota_provisioning { const char *control_relay_host, *artifact_host; int artifact_ca_tag; };
struct otafleet_ota_artifact { const char *url, *sha256; uint32_t size; };
struct https_url { char host[128], port[6], path[512]; };
struct artifact_stream { int flash, hash; uint32_t expected_size, received; uint16_t status; int error; };
struct flash_img_check { uint8_t *match; size_t clen; };
struct http_request { int method; const char *url,*host,*port,*protocol; const char **header_fields;
 int (*response)(void); uint8_t *recv_buf; size_t recv_buf_len; };
static uint8_t http_rx_buffer[1024];
static bool identity;
static int connects,closed,aborts,connect_result=11,parse_result;
static int parse_https_url(const char *url,struct https_url *p) {
 (void)url; strcpy(p->host,"fw.example"); strcpy(p->port,"443"); strcpy(p->path,"/artifact"); return parse_result;
}
static bool otafleet_ota_artifact_url_allowed(const char *url,const char *host) {
 return !strcmp(url,"https://fw.example/artifact") && !strcmp(host,"fw.example");
}
static int hex_digest(const char *hex,uint8_t *out) { (void)hex; memset(out,0,32); return 0; }
static int flash_img_init(int *f) { *f=0; return 0; }
static int psa_hash_setup(int *h,int alg) { assert(alg==PSA_ALG_SHA_256); *h=0; return 0; }
static int psa_hash_abort(int *h) { (void)h; aborts++; return 0; }
static int64_t request_deadline_from_timeout(int timeout) { assert(timeout==1000); return 123; }
static int https_connect_with_identity(const struct otafleet_ota_provisioning *p,const char *host,
 const char *port,int64_t deadline,int ca,bool include_identity) {
 assert(!strcmp(host,"fw.example") && !strcmp(port,"443") && deadline==123 && ca==p->artifact_ca_tag);
 connects++; identity=include_identity; return connect_result;
}
static void https_disconnect(int fd) { assert(fd==11); closed++; }
static int stream_artifact(void) { return 0; }
static int http_client_req(int fd,struct http_request *r,int timeout,void *user) {
 assert(fd==11 && timeout==5000 && r->response==stream_artifact);
 struct artifact_stream *s=user; s->status=200; s->received=s->expected_size; return 1;
}
static int flash_img_buffered_write(int *f,const void *b,size_t n,bool final) {
 (void)f; assert(!b && !n && final); return 0;
}
static int psa_hash_finish(int *h,uint8_t *out,size_t cap,size_t *size) {
 (void)h; assert(cap==32); memset(out,0,32); *size=32; return 0;
}
static int flash_img_get_upload_slot(void) { return 1; }
static int flash_img_check(int *f,struct flash_img_check *c,int slot) {
 (void)f; assert(c->clen==1234 && slot==1); return 0;
}
'''
CASES = r'''
int main(void) {
 struct otafleet_ota_provisioning p={"public.example","fw.example",4104};
 struct otafleet_ota_artifact a={"https://fw.example/artifact","00",1234};
 assert(otafleet_ota_download_artifact(&p,&a)==0 && !identity && connects==1 && closed==1);
 p.control_relay_host="";
 assert(otafleet_ota_download_artifact(&p,&a)==0 && identity && connects==2 && closed==2);
 p.control_relay_host="public.example"; connect_result=-EACCES;
 assert(otafleet_ota_download_artifact(&p,&a)==-EACCES && !identity && aborts==1 && closed==2);
 parse_result=-EINVAL;
 assert(otafleet_ota_download_artifact(&p,&a)==-EINVAL && connects==3);
 a.size=0;
 assert(otafleet_ota_download_artifact(&p,&a)==-EINVAL && connects==3);
 return 0;
}
'''


class ArtifactIdentityTests(unittest.TestCase):
    def test_public_uses_ca_without_device_identity_and_private_keeps_mtls(self):
        source = (ROOT / 'apps/ota/transport/src/ota_transport.c').read_text()
        start = source.index('int otafleet_ota_download_artifact(')
        body = source.index('{', start)
        depth, end = 1, body + 1
        while depth:
            depth += (source[end] == '{') - (source[end] == '}')
            end += 1
        with tempfile.TemporaryDirectory() as tmp:
            file = Path(tmp) / 'test.c'
            file.write_text(HARNESS + source[start:end] + CASES)
            executable = Path(tmp) / 'test'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(file), '-o', str(executable)],
                           capture_output=True, check=True, timeout=15)
            subprocess.run([str(executable)], capture_output=True, check=True, timeout=15)


if __name__ == '__main__':
    unittest.main()
