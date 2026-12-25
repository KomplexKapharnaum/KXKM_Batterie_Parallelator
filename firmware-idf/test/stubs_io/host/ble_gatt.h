#pragma once
/* Subset of NimBLE host/ble_gatt.h; field order follows the real structs so
 * that designated initialisers compile. */
#include <stddef.h>
#include <stdint.h>
#include "os/os_mbuf.h"
typedef struct { uint8_t type; } ble_uuid_t;
typedef struct { ble_uuid_t u; uint8_t value[16]; } ble_uuid128_t;
#define BLE_UUID128_INIT(...) { { 128 }, { __VA_ARGS__ } }

#define BLE_GATT_ACCESS_OP_READ_CHR  0
#define BLE_GATT_ACCESS_OP_WRITE_CHR 1
#define BLE_GATT_CHR_F_READ          0x0002
#define BLE_GATT_CHR_F_WRITE         0x0008
#define BLE_GATT_CHR_F_NOTIFY        0x0010
#define BLE_GATT_CHR_F_READ_ENC      0x0200
#define BLE_GATT_CHR_F_READ_AUTHEN   0x0400
#define BLE_GATT_CHR_F_WRITE_ENC     0x1000
#define BLE_GATT_CHR_F_WRITE_AUTHEN  0x2000
#define BLE_GATT_SVC_TYPE_PRIMARY    1
#define BLE_ATT_ERR_INVALID_HANDLE          0x01
#define BLE_ATT_ERR_WRITE_NOT_PERMITTED     0x03
#define BLE_HS_CONN_HANDLE_NONE             0xffff
#define BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN  0x0d
#define BLE_ATT_ERR_UNLIKELY                0x0e
#define BLE_ATT_ERR_INSUFFICIENT_RES        0x11

struct ble_gatt_access_ctxt {
    uint8_t op;
    struct os_mbuf *om;
};
typedef int ble_gatt_access_fn(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg);
struct ble_gatt_chr_def {
    const ble_uuid_t *uuid;
    ble_gatt_access_fn *access_cb;
    void *arg;
    const void *descriptors;
    uint32_t flags;
    uint8_t min_key_size;
    uint16_t *val_handle;
    const void *cpfd;
};
struct ble_gatt_svc_def {
    uint8_t type;
    const ble_uuid_t *uuid;
    const struct ble_gatt_svc_def **includes;
    const struct ble_gatt_chr_def *characteristics;
};
void ble_gatts_chr_updated(uint16_t handle);
int ble_gatts_notify_custom(uint16_t conn, uint16_t handle, struct os_mbuf *om);
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len);
int os_mbuf_free_chain(struct os_mbuf *om);
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len,
                        uint16_t *out_copy_len);
