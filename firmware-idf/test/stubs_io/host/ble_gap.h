#pragma once
/* Subset of NimBLE host/ble_gap.h; functions are defined by the test. */
#include <stdint.h>
#define BLE_GAP_EVENT_DISC      7
#define BLE_GAP_SCAN_ITVL_MS(t) ((t) * 1000 / 625)
#define BLE_GAP_SCAN_WIN_MS(t)  ((t) * 1000 / 625)
#define BLE_OWN_ADDR_PUBLIC     0
#define BLE_HS_ADV_F_DISC_GEN   0x02
#define BLE_HS_ADV_F_BREDR_UNSUP 0x04
#define BLE_HS_ENOTCONN         7
typedef struct { uint8_t type; uint8_t val[6]; } ble_addr_t;
struct ble_gap_event {
    uint8_t type;
    struct {
        ble_addr_t addr;
        const uint8_t *data;
        uint8_t length_data;
    } disc;
};
struct ble_gap_disc_params {
    uint16_t itvl, window;
    uint8_t passive, filter_duplicates;
};
struct ble_hs_adv_fields {
    uint8_t flags;
    const uint8_t *name;
    uint8_t name_len;
    unsigned name_is_complete;
    const uint8_t *mfg_data;
    uint8_t mfg_data_len;
};
struct ble_gap_sec_state { unsigned encrypted:1, authenticated:1, bonded:1, key_size:5; };
struct ble_gap_conn_desc { struct ble_gap_sec_state sec_state; uint16_t conn_handle; };
int ble_gap_conn_find(uint16_t handle, struct ble_gap_conn_desc *out_desc);
typedef int ble_gap_event_fn(struct ble_gap_event *event, void *arg);
int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms, const struct ble_gap_disc_params *params,
                 ble_gap_event_fn *cb, void *arg);
int ble_hs_adv_parse_fields(struct ble_hs_adv_fields *fields, const uint8_t *src, uint8_t len);
int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *fields);
