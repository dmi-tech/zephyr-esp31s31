/* Build-only resource probe. This is NOT the provisioning implementation. */
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>

/* Account for the minimum future ITS worker stack established by fault tests.
 * It is not launched. Volatile access retains it in the resource build. */
static volatile unsigned char prospective_its_worker_stack[24576] __attribute__((aligned(16)));

static ssize_t deny_read(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
			 uint16_t len, uint16_t offset)
{
	ARG_UNUSED(conn);
	ARG_UNUSED(attr);
	ARG_UNUSED(buf);
	ARG_UNUSED(len);
	ARG_UNUSED(offset);
	return BT_GATT_ERR(BT_ATT_ERR_AUTHORIZATION);
}

/* Retain a minimal GATT database; do not expose any credentials or mutations.
 * The real provisioner must enforce physical window + authenticated peer. */
BT_GATT_SERVICE_DEFINE(
	resource_probe,
	BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xe2e20001, 0x8e10, 0x4a5d,
								       0x8b7e, 0x175ed0581990))),
	BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xe2e20002, 0x8e10, 0x4a5d,
								      0x8b7e, 0x175ed0581990)),
			       BT_GATT_CHRC_READ, BT_GATT_PERM_READ_AUTHEN, deny_read, NULL, NULL));

static int resource_probe_init(void)
{
	prospective_its_worker_stack[0] = 0;
	/* Force actual controller/host linkage; no advertising or Wi-Fi writes. */
	return bt_enable(NULL);
}
SYS_INIT(resource_probe_init, APPLICATION, 99);
