"""Compile the production terminal-proof predicate and reject unrelated evidence."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HARNESS = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define OTAFLEET_OTA_SHA256_HEX_LEN 64
enum { OTAFLEET_OTA_PHASE_ACCEPTED=1, OTAFLEET_OTA_PHASE_DOWNLOADING,
 OTAFLEET_OTA_PHASE_ARTIFACT_VERIFIED, OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING };
struct otafleet_ota_request { char transaction_id[64], request_sha256[65], route_sha256[65]; };
struct otafleet_ota_durable_state { unsigned phase, next_event_sequence; struct otafleet_ota_request active_request; };
struct otafleet_ota_event_reconciliation { unsigned sequence; char transaction_id[64], event_id[64],
 request_sha256[65], route_sha256[65], type[64], status[64], last_code[64], event_sha256[65]; };
'''
CASES = r'''
int main(void) {
 struct otafleet_ota_durable_state state={.phase=OTAFLEET_OTA_PHASE_DOWNLOADING,.next_event_sequence=2};
 struct otafleet_ota_event_reconciliation event={.sequence=2};
 strcpy(state.active_request.transaction_id,"b9aa3d7b-6fe4-5a1b-97cc-b97f785fc7d5");
 memset(state.active_request.request_sha256,'a',64); memset(state.active_request.route_sha256,'b',64);
 strcpy(event.transaction_id,state.active_request.transaction_id);
 strcpy(event.request_sha256,state.active_request.request_sha256);
 strcpy(event.route_sha256,state.active_request.route_sha256);
 strcpy(event.event_id,"83591752-5d7c-446a-9103-84381491a383");
 strcpy(event.type,"transaction.expired"); strcpy(event.status,"expired");
 strcpy(event.last_code,"command_timeout"); memset(event.event_sha256,'c',64);
 assert(server_timeout_matches(&state,&event,"expired"));
 assert(!server_timeout_matches(&state,&event,"committed"));
 for(unsigned phase=1;phase<=3;phase++) { state.phase=phase; assert(server_timeout_matches(&state,&event,"expired")); }
 state.phase=OTAFLEET_OTA_PHASE_TEST_BOOT_PENDING;
 assert(!server_timeout_matches(&state,&event,"expired")); state.phase=OTAFLEET_OTA_PHASE_DOWNLOADING;
 struct otafleet_ota_event_reconciliation wrong;
#define REJECT(field,value) wrong=event; strcpy(wrong.field,value); assert(!server_timeout_matches(&state,&wrong,"expired"));
 REJECT(transaction_id,"another"); REJECT(request_sha256,""); REJECT(route_sha256,"");
 REJECT(type,"transaction.committed"); REJECT(status,"failed"); REJECT(last_code,"expired");
 REJECT(event_sha256,""); REJECT(event_id,"not-a-uuid");
 wrong=event; wrong.event_sha256[1]='g'; assert(!server_timeout_matches(&state,&wrong,"expired"));
 wrong=event; wrong.sequence=1; assert(!server_timeout_matches(&state,&wrong,"expired"));
 wrong=event; wrong.event_id[8]='a'; assert(!server_timeout_matches(&state,&wrong,"expired"));
 state.next_event_sequence=1; assert(server_timeout_matches(&state,&event,"expired"));
 return 0;
}
'''


def function(source, name):
    start = source.index('static bool ' + name + '(')
    body = source.index('{', start)
    depth, end = 1, body + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


class ServerTimeoutTests(unittest.TestCase):
    def test_only_bound_authoritative_timeout_releases_a_pre_arm_transaction(self):
        source = (ROOT / 'apps/ota/transport/src/ota_transport.c').read_text()
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / 'test.c'
            path.write_text(HARNESS + function(source, 'reconciliation_digest_valid') +
                            function(source, 'server_timeout_matches') + CASES)
            binary = Path(temporary) / 'test'
            subprocess.run(['cc', '-std=c11', '-Wall', '-Wextra', '-Werror', str(path), '-o', str(binary)],
                           capture_output=True, check=True, timeout=15)
            subprocess.run([str(binary)], capture_output=True, check=True, timeout=15)


if __name__ == '__main__':
    unittest.main()
