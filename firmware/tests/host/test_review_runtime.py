"""Compile actual production functions with bounded fault-injection fakes."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def section(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]


def checked_run(command):
    result = subprocess.run(command, capture_output=True, text=True)
    if result.returncode:
        raise AssertionError(f"{command}:\n{result.stdout}\n{result.stderr}")


def run_c(source):
    with tempfile.TemporaryDirectory() as directory:
        c = Path(directory) / 'probe.c'
        binary = Path(directory) / 'probe'
        c.write_text(source)
        flags = shlex.split(os.environ.get('REVIEW_CFLAGS', '-fsanitize=address,undefined -fno-omit-frame-pointer'))
        checked_run([os.environ.get('CC', 'cc'), '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-function', *flags, str(c), '-o', str(binary)])
        if os.environ.get('REVIEW_ANALYZE') == '1':
            checked_run(['clang', '--analyze', '-std=c11', '-Xclang', '-analyzer-werror',
                            str(c), '-o', os.devnull])
        checked_run([str(binary)])


class RuntimeReviewTests(unittest.TestCase):
    def test_persistent_storage_uids_are_unique(self):
        owners = {}
        for relative in (
            'apps/ota/core/include/ota_durable_state.h',
            'apps/ota/core/include/ota_wifi_config.h',
            'apps/ota/provisioning/include/ota_provisioning.h',
            'apps/device_runtime/include/network/ota_wifi_setup.h',
            'apps/device_runtime/src/recovery/ota_recovery.c',
        ):
            source = (ROOT / relative).read_text()
            for name, raw in re.findall(
                r'^#define\s+(\w*UID)\s+.*?UINT64_C\((0x[0-9a-fA-F]+)\)',
                source, re.MULTILINE,
            ):
                uid = int(raw, 16)
                self.assertNotIn(uid, owners, f'{name} overlaps {owners.get(uid)}')
                owners[uid] = name
        self.assertGreaterEqual(len(owners), 6)

    def test_websocket_teardown_reconnect_1000_cycles(self):
        source = (ROOT / 'apps/web_fw/src/http/web_app.c').read_text()
        structs = section(source, 'enum websocket_kind {', 'static struct websocket_client websocket_clients')
        functions = section(source, 'static void websocket_worker(', '/* Zephyr stores user_data')
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#define K_FOREVER 0
#define K_NO_WAIT 0
#define WEB_WS_MAX_CLIENTS 1
#define WEB_WS_PRIORITY 7
#define K_THREAD_STACK_SIZEOF(x) sizeof(x)
#define ARG_UNUSED(x) (void)(x)
#define LOG_WRN(...) ((void)0)
#define LOG_INF(...) teardown_hook()
struct k_thread { bool running; };
struct http_request_ctx { int unused; };
static int websocket_clients_lock;
static struct k_thread websocket_threads[1];
static char websocket_stacks[1][128];
static int closed, created;
static void teardown_hook(void);
static void k_mutex_lock(int *lock, int timeout) {(void)lock;(void)timeout;}
static void k_mutex_unlock(int *lock) {(void)lock;}
static int k_thread_join(struct k_thread *thread, int timeout)
{ (void)timeout; return thread->running ? -EBUSY : 0; }
static void k_thread_create(struct k_thread *thread, void *stack, size_t size,
 void (*entry)(void *,void *,void *),void *a,void *b,void *c,int priority,int options,int delay)
{ (void)stack;(void)size;(void)entry;(void)a;(void)b;(void)c;(void)priority;(void)options;(void)delay;
 assert(!thread->running);thread->running=true;++created; }
static int websocket_unregister(int socket) { assert(socket==42);++closed;return 0; }
'''
        stubs = r'''
static struct websocket_client websocket_clients[1];
static void websocket_wifi_loop(struct websocket_client *c) {(void)c;}
static void websocket_command_loop(struct websocket_client *c) {(void)c;}
static void websocket_periodic_loop(struct websocket_client *c) {(void)c;}
'''
        cases = r'''
static void teardown_hook(void)
{
 if (!websocket_clients[0].active) {
  struct websocket_resource_context context={.kind=WEBSOCKET_WIFI};
  assert(websocket_threads[0].running);
  assert(websocket_setup(42,NULL,&context)==-ENOMEM);
 }
}
int main(void)
{
 struct websocket_resource_context context={.kind=WEBSOCKET_WIFI};
 for(int i=0;i<1000;++i) {
  assert(websocket_setup(42,NULL,&context)==0);
  assert(websocket_setup(42,NULL,&context)==-EBUSY);
  websocket_worker(&websocket_clients[0],NULL,NULL);
  assert(closed==i+1 && created==i+1);
  websocket_threads[0].running=false;
 }
 return 0;
}
'''
        run_c(harness + structs + stubs + functions + cases)

    def test_recovery_receipt_reset_migration_and_target_binding(self):
        source = (ROOT / 'apps/device_runtime/src/recovery/ota_recovery.c').read_text()
        structs = section(source, 'struct recovery_replay_v1 {', 'static struct otafleet_ota_provisioning')
        functions = section(source, 'static uint32_t state_crc32(', 'static int64_t realtime_ms(')
        functions += section(source, 'enum otafleet_recovery_action otafleet_ota_recovery_take_action(', 'int otafleet_ota_recovery_validate_target(')
        harness = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#define OTAFLEET_RECOVERY_UUID_MAX 37
#define OTAFLEET_ROLLBACK_FINGERPRINT_SIZE 32
#define RECOVERY_STATE_UID 1
#define RECOVERY_LEGACY_UID 2
#define OTAFLEET_WIFI_CREDENTIAL_MAGIC 0x57494649U
#define OTAFLEET_WIFI_CREDENTIAL_SCHEMA 1
#define OTAFLEET_WIFI_PSK_MAX 63
struct otafleet_wifi_credential_record { uint32_t magic; uint16_t schema; uint8_t psk_length,reserved,psk[63]; };
typedef int psa_storage_uid_t;
#define RECOVERY_STATE_MAGIC 0x52454331U
#define RECOVERY_STATE_SCHEMA 2U
#define PSA_SUCCESS 0
#define PSA_ERROR_DOES_NOT_EXIST -1
#define PSA_STORAGE_FLAG_NONE 0
#define PARTITION_ID(x) 0
enum otafleet_recovery_action { OTAFLEET_RECOVERY_ACTION_NONE=0,
 OTAFLEET_RECOVERY_ACTION_HEALTH, OTAFLEET_RECOVERY_ACTION_REBOOT,
 OTAFLEET_RECOVERY_ACTION_ROLLBACK };
#define OTAFLEET_OTA_PHASE_IDLE 0
#define OTAFLEET_OTA_PHASE_ACCEPTED 1
#define K_FOREVER 0
static bool recovery_state_ready=true;
static int recovery_lock,current_ota_phase;
static void k_mutex_lock(int *lock,int timeout) {(void)lock;(void)timeout;}
static void k_mutex_unlock(int *lock) {(void)lock;}
static int atomic_get(const int *value) {return *value;}
#define boot_get_image_start_offset(x) 0
struct otafleet_recovery_command { uint64_t sequence; char request_id[37]; int action; };
struct otafleet_rollback_record { uint8_t primary_fingerprint[32], recovery_fingerprint[32]; };
struct psa_storage_info_t { size_t size; };
typedef int psa_status_t;
typedef int atomic_val_t;
enum otafleet_recovery_action otafleet_ota_recovery_take_action(void);
int otafleet_ota_recovery_begin_ota(void);
static int pending_action;
static int atomic_set(int *value,int next) {int previous=*value;*value=next;return previous;}
static uint8_t media[512],fake_running[32];
static size_t media_size,legacy_size;
static uint8_t legacy_media[512];
static bool fail_write,ambiguous_write;
static int psa_its_set(int uid,size_t size,const void *data,int flags)
{ assert(uid==RECOVERY_STATE_UID);(void)flags;if(fail_write)return -2;assert(size<=sizeof(media));memcpy(media,data,size);media_size=size;return ambiguous_write?-2:0; }
static int psa_its_get_info(int uid,struct psa_storage_info_t *info)
{ info->size=uid==RECOVERY_STATE_UID?media_size:legacy_size;return info->size?0:-1; }
static int psa_its_get(int uid,size_t offset,size_t size,void *data,size_t *read)
{ assert(offset==0 && size<=(uid==RECOVERY_STATE_UID?media_size:legacy_size));memcpy(data,uid==RECOVERY_STATE_UID?media:legacy_media,size);*read=size;return 0; }
static int otafleet_image_fingerprint_flash(int area,size_t offset,uint8_t *out)
{ (void)area;(void)offset;memcpy(out,fake_running,32);return 0; }
static int otafleet_rollback_runtime_validate_manual_recovery(void) {return 0;}
static int otafleet_rollback_flash_load(struct otafleet_rollback_record *record)
{memset(record->primary_fingerprint,1,32);memset(record->recovery_fingerprint,2,32);return 0;}
'''
        cases = r'''
static void reboot(void)
{ memset(&recovery_replay,0,sizeof(recovery_replay));pending_action=0;assert(load_replay_state()==0);recovery_state_ready=true; }
int main(void)
{
 struct otafleet_recovery_command cmd={.sequence=42,.request_id="request",.action=OTAFLEET_RECOVERY_ACTION_ROLLBACK};
 memset(fake_running,1,sizeof(fake_running));assert(load_replay_state()==0);
 /* Failed receipt: neither sequence nor action is consumed. */
 fail_write=true;assert(save_replay_state(&cmd)==-EIO);assert(!recovery_state_ready);fail_write=false;
 reboot();assert(recovery_replay.replay.last_sequence==0 && recovery_replay.action==0);
 /* A commit followed by a storage error blocks further admissions until
  * startup recovers the authoritative accepted receipt. */
 ambiguous_write=true;assert(save_replay_state(&cmd)==-EIO);
 assert(!recovery_state_ready && otafleet_ota_recovery_begin_ota()==-EIO);
 ambiguous_write=false;reboot();assert(reconcile_pending_action()==0 && pending_action==3);
 /* Power cut immediately after atomic receipt, before RAM queue. */
 assert(save_replay_state(&cmd)==0);reboot();assert(reconcile_pending_action()==0);
 assert(recovery_replay.replay.last_sequence==42 && pending_action==3);
 assert(otafleet_ota_recovery_take_action()==OTAFLEET_RECOVERY_ACTION_ROLLBACK);
 assert(otafleet_ota_recovery_take_action()==OTAFLEET_RECOVERY_ACTION_ROLLBACK);
 assert(otafleet_ota_recovery_begin_ota()==-EBUSY);
 /* Cuts after queue/dequeue/before boot leave the same target pending. */
 for(int i=0;i<8;++i){reboot();assert(reconcile_pending_action()==0);assert(pending_action==3);}
 /* An unrelated image cannot fulfill or redirect the receipt. */
 memset(fake_running,9,32);assert(reconcile_pending_action()==-ESTALE);
 memset(fake_running,2,32);fail_write=true;assert(reconcile_pending_action()==-EIO);fail_write=false;
 reboot();assert(reconcile_pending_action()==0);assert(recovery_replay.action==0);
 reboot();assert(reconcile_pending_action()==0 && pending_action==0);
 assert(recovery_replay.replay.last_sequence==42);
 assert(otafleet_ota_recovery_begin_ota()==0);
 assert(current_ota_phase==OTAFLEET_OTA_PHASE_ACCEPTED);
 assert(otafleet_ota_recovery_begin_ota()==-EBUSY);
 current_ota_phase=OTAFLEET_OTA_PHASE_IDLE;
 recovery_state_ready=false;assert(otafleet_ota_recovery_begin_ota()==-EIO);recovery_state_ready=true;
 /* Any subsequent boot fulfills an accepted reboot without a reboot loop. */
 cmd.action=2;cmd.sequence=43;assert(save_replay_state(&cmd)==0);
 reboot();assert(reconcile_pending_action()==0 && recovery_replay.action==0);
 /* v1 migration preserves anti-replay floor; corrupt legacy receipt fails. */
 struct recovery_replay_v1 old={.magic=RECOVERY_STATE_MAGIC,.schema=1,.last_sequence=99,.last_request_id="legacy"};
 old.crc32=legacy_crc32(old);memcpy(media,&old,sizeof(old));media_size=sizeof(old);
 reboot();assert(recovery_replay.replay.last_sequence==99 && recovery_replay.replay.schema==2);
 old.crc32^=1;memcpy(media,&old,sizeof(old));media_size=sizeof(old);
 assert(load_replay_state()==-EBADMSG);
 /* An old UID holding Wi-Fi must remain byte-identical after recovery init. */
 struct otafleet_wifi_credential_record wifi={.magic=OTAFLEET_WIFI_CREDENTIAL_MAGIC,.schema=1,.psk_length=8};
 memset(wifi.psk,0x5a,sizeof(wifi.psk));memcpy(legacy_media,&wifi,sizeof(wifi));legacy_size=sizeof(wifi);media_size=0;
 reboot();assert(recovery_replay.replay.last_sequence==0);
 assert(legacy_size==sizeof(wifi) && memcmp(legacy_media,&wifi,sizeof(wifi))==0);
 /* Failed migration cannot consume the legacy anti-replay floor. */
 old.crc32=legacy_crc32(old);memcpy(legacy_media,&old,sizeof(old));legacy_size=sizeof(old);media_size=0;
 fail_write=true;assert(load_replay_state()==-EIO);assert(media_size==0);fail_write=false;
 reboot();assert(recovery_replay.replay.last_sequence==99);
 assert(memcmp(legacy_media,&old,sizeof(old))==0);
 /* A pending v2 rollback survives moving out of the colliding UID. */
 cmd.action=3;cmd.sequence=100;assert(save_replay_state(&cmd)==0);
 memcpy(legacy_media,media,media_size);legacy_size=media_size;media_size=0;
 reboot();assert(recovery_replay.replay.last_sequence==100 && recovery_replay.action==3);
 /* Invalid old/new records must fail closed, never reset replay protection. */
 media_size=0;legacy_media[0]^=1;assert(load_replay_state()==-EBADMSG);
 memcpy(legacy_media,&wifi,sizeof(wifi));legacy_size=sizeof(wifi);legacy_media[0]^=1;
 assert(load_replay_state()==-EBADMSG);
 return 0;
}
'''
        run_c(harness + structs + '\nstatic struct recovery_replay_state recovery_replay;\n' + functions + cases)

    def test_client_timeout_setup_always_closes_and_unlocks(self):
        source = (ROOT / 'apps/device_runtime/src/recovery/ota_recovery.c').read_text()
        function = section(source, 'static void serve_recovery_client(', 'static int create_listener(')
        harness = r'''
#include <assert.h>
#include <stddef.h>
#include <errno.h>
#include <sys/time.h>
#define RECOVERY_SOCKET_TIMEOUT_SECONDS 5
#define SOL_SOCKET 1
#define SO_RCVTIMEO 2
#define SO_SNDTIMEO 3
#define LOG_WRN(...) ((void)0)
struct sockaddr_in { int unused; };
static int options,fail_at,closed,unlocked,handled;
static int zsock_setsockopt(int fd,int level,int option,const void *data,size_t size)
{(void)fd;(void)level;(void)option;(void)data;(void)size;return ++options==fail_at?-1:0;}
static void handle_client(int fd,const struct sockaddr_in *peer) {(void)fd;(void)peer;++handled;}
static int zsock_close(int fd) {assert(fd==42);++closed;return 0;}
static void otafleet_ota_tls_unlock(void) {++unlocked;}
'''
        cases = r'''
int main(void) {
 struct sockaddr_in peer={0};
 for(int failure=0;failure<=2;++failure){
  options=closed=unlocked=handled=0;fail_at=failure;
  serve_recovery_client(42,&peer);
  assert(closed==1 && unlocked==1 && handled==(failure==0));
 }
 return 0;
}
'''
        run_c(harness + function + cases)

    def test_command_read_deadline_and_timeout_failures(self):
        source = (ROOT / 'apps/device_runtime/src/recovery/ota_recovery.c').read_text()
        function = section(source, 'static int read_command_line(', 'static void send_response(')
        harness = r'''
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/types.h>
#define RECOVERY_SOCKET_TIMEOUT_SECONDS 5
#define SOL_SOCKET 1
#define SO_RCVTIMEO 2
static int64_t now;
static int mode,reads,options;
static int64_t k_uptime_get(void) {return now;}
static int zsock_setsockopt(int fd,int level,int option,const void *data,size_t size)
{(void)fd;(void)level;(void)option;(void)data;(void)size;++options;if(mode==1){errno=ENOTSUP;return -1;}return 0;}
static ssize_t zsock_recv(int fd,void *data,size_t size,int flags)
{(void)fd;(void)flags;assert(size);++reads;
 if(mode==2){now+=5000;errno=EAGAIN;return -1;}
 now+=mode==3?999:1;*(char *)data=mode==4?'\n':'a';return 1;}
'''
        cases = r'''
int main(void)
{
 uint8_t line[128];size_t length=0;
 mode=1;assert(read_command_line(1,line,sizeof(line),&length)==-ENOTSUP && reads==0);
 mode=2;assert(read_command_line(1,line,sizeof(line),&length)==-ETIMEDOUT);
 now=0;reads=0;mode=3;assert(read_command_line(1,line,sizeof(line),&length)==-ETIMEDOUT);assert(reads==6);
 mode=4;assert(read_command_line(1,line,sizeof(line),&length)==0 && length==1);
 return 0;
}
'''
        run_c(harness + function + cases)


if __name__ == '__main__':
    unittest.main()
