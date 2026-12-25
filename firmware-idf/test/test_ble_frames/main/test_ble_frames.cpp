/**
 * Reference frames of the BLE protocol (docs/ble-protocol.md).
 *
 * Compiles the production GATT services, fills a park for each case, reads
 * every readable characteristic through its access callback and:
 *   - decodes the bytes field by field and compares with values derived here
 *     from the inputs of the case;
 *   - writes bytes and fields to JSON and compares it with the versioned
 *     frames/ble_frames_v1.json, which the iOS application tests against.
 * `make frames` rewrites that file after a deliberate protocol change.
 */
#include <unity.h>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "ble_fakes.h"
#include "bmu_ble_wire.h"

#define VERSIONED "frames/ble_frames_v1.json"

enum { BAT, SYS, CTL, VIC, PARK, NB_SVC };
static const struct ble_gatt_svc_def *s_svc[NB_SVC];

/* ── Champs attendus ───────────────────────────────────────────────── */
enum type_t { U8, I8, U16, I16, U32, I32, STR, HEX };
struct field_t {
    std::string name;
    type_t type;
    long long num;
    std::string text; /* STR, HEX */
    int size;         /* STR, HEX */
};
typedef std::vector<field_t> fields_t;

static void num(fields_t &f, const std::string &n, type_t t, long long v) { f.push_back({n, t, v, "", 0}); }
static void str(fields_t &f, const std::string &n, const std::string &v, int size) { f.push_back({n, STR, 0, v, size}); }
static void hex(fields_t &f, const std::string &n, const std::string &v) { f.push_back({n, HEX, 0, v, (int)v.size() / 2}); }
static std::string nth(const char *prefix, int i, const char *name)
{
    return std::string(prefix) + std::to_string(i) + "." + name;
}
static std::string to_hex(const uint8_t *d, int n)
{
    static const char *H = "0123456789ABCDEF";
    std::string s;
    for (int i = 0; i < n; i++) { s += H[d[i] >> 4]; s += H[d[i] & 15]; }
    return s;
}

/* ── JSON ──────────────────────────────────────────────────────────── */
static std::string s_json;
static bool s_first_case = true, s_first_chr;
static const char *s_case = "";

static std::string uuid_of(const ble_uuid_t *u)
{
    const uint8_t *v = reinterpret_cast<const ble_uuid128_t *>(u)->value;
    std::string s;
    for (int i = 15; i >= 0; i--) {
        s += to_hex(&v[i], 1);
        if (i == 12 || i == 10 || i == 8 || i == 6) s += '-';
    }
    return s;
}

/* Lit la caractéristique, vérifie chaque champ et l'ajoute au cas. */
static void frame(int svc, uint16_t suffix, const fields_t &expected)
{
    const struct ble_gatt_chr_def *c = NULL;
    if (svc == VIC) {
        for (c = s_svc[VIC][0].characteristics; c->uuid; c++) {
            if (reinterpret_cast<const ble_uuid128_t *>(c->uuid)->value[12] == suffix) break;
        }
        if (!c->uuid) c = NULL;
    } else {
        c = find_chr(s_svc[svc], suffix);
    }
    char where[96];
    snprintf(where, sizeof(where), "%s 0x%04X", s_case, suffix);
    TEST_ASSERT_NOT_NULL_MESSAGE(c, where);
    TEST_ASSERT_EQUAL_MESSAGE(0, gatt_read(c), where);

    std::string json = std::string(s_first_chr ? "" : ",\n") + "    {\"uuid\": \"" + uuid_of(c->uuid) +
                       "\", \"bytes\": \"" + to_hex(f_om.data, f_om.len) + "\", \"fields\": {";
    s_first_chr = false;
    int off = 0;
    bool first = true;
    for (const field_t &f : expected) {
        const int size = f.type == U8 || f.type == I8 ? 1 : f.type == U16 || f.type == I16 ? 2
                         : f.type == U32 || f.type == I32 ? 4 : f.size;
        const std::string what = std::string(where) + " " + f.name;
        TEST_ASSERT_TRUE_MESSAGE(off + size <= f_om.len, what.c_str());
        const uint8_t *d = f_om.data + off;
        std::string value;
        if (f.type == STR) {
            const std::string got((const char *)d, strnlen((const char *)d, size));
            TEST_ASSERT_EQUAL_STRING_MESSAGE(f.text.c_str(), got.c_str(), what.c_str());
            value = "\"" + got + "\"";
        } else if (f.type == HEX) {
            TEST_ASSERT_EQUAL_STRING_MESSAGE(f.text.c_str(), to_hex(d, size).c_str(), what.c_str());
            value = "\"" + f.text + "\"";
        } else {
            uint32_t raw = 0;
            for (int i = 0; i < size; i++) raw |= (uint32_t)d[i] << (8 * i);
            const long long got = f.type == I8 ? (int8_t)raw : f.type == I16 ? (int16_t)raw
                                  : f.type == I32 ? (long long)(int32_t)raw : (long long)raw;
            TEST_ASSERT_EQUAL_INT64_MESSAGE(f.num, got, what.c_str());
            value = std::to_string(got);
        }
        json += std::string(first ? "" : ", ") + "\"" + f.name + "\": " + value;
        first = false;
        off += size;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(f_om.len, off, where); /* aucun octet non décrit */
    s_json += json + "}}";
}

static void begin_case(const char *name)
{
    s_case = name;
    s_json += std::string(s_first_case ? "" : ",\n") + "  {\"name\": \"" + name +
              "\", \"characteristics\": [\n";
    s_first_case = false;
    s_first_chr = true;
}
static void end_case(void) { s_json += "\n  ]}"; }

/* ── Attendu, caractéristique par caractéristique ──────────────────── */
/* Dernier statut et dernier refus attendus : ils survivent d'un cas à l'autre. */
static uint8_t x_status[3] = {0, 0xFF, 0};
static uint8_t x_refusal[4] = {0, 0xFF, 0xFF, 0};

static int nb(void) { return f_prot.nb_ina; }

static void status_frame(void)
{
    fields_t f;
    num(f, "last_cmd", U8, x_status[0]);
    num(f, "battery_idx", U8, x_status[1]);
    num(f, "result", U8, x_status[2]);
    frame(CTL, 0x33, f);
}

static void session_frame(void)
{
    fields_t f;
    num(f, "version", U8, 1);
    num(f, "refusal_count", U8, x_refusal[0]);
    num(f, "refusal_cmd", U8, x_refusal[1]);
    num(f, "refusal_channel", U8, x_refusal[2]);
    num(f, "refusal_cause", U8, x_refusal[3]);
    num(f, "window_open", U8, f_pairing.window_open);
    num(f, "window_remaining_s", U16, f_pairing.window_remaining_s);
    num(f, "code_failures", U8, f_pairing.failures);
    num(f, "bonds", U8, f_pairing.bonds);
    num(f, "bond_capacity", U8, f_pairing.capacity);
    frame(PARK, 0x3E, f);
}

static void battery_frames(void)
{
    for (int i = 0; i < nb(); i++) {
        fields_t f;
        num(f, "voltage_mv", I32, (long long)f_prot.battery_voltages[i]);
        num(f, "current_ma", I32, llroundf(f_prot.battery_currents[i] * 1000));
        num(f, "state", U8, (int)f_prot.battery_state[i]);
        num(f, "ah_discharge_mah", I32, llroundf(f_ah_d[i] * 1000));
        num(f, "ah_charge_mah", I32, llroundf(f_ah_c[i] * 1000));
        num(f, "nb_switch", U8, f_prot.nb_switch[i] < 0 ? 0xFF : f_prot.nb_switch[i]);
        frame(BAT, 0x10 + i, f);
    }
    fields_t rint, soh, bal;
    for (int i = 0; i < nb(); i++) {
        const bmu_rint_result_t &r = f_rint[i];
        const int ohmic = (int)(r.r_ohmic_mohm * 10), total = (int)(r.r_total_mohm * 10);
        num(rint, nth("ch", i, "r_ohmic_mohm_x10"), U16, ohmic);
        num(rint, nth("ch", i, "r_total_mohm_x10"), U16, total);
        num(rint, nth("ch", i, "v_load_mv"), U16, (int)r.v_load_mv);
        num(rint, nth("ch", i, "v_ocv_mv"), U16, (int)r.v_ocv_stable_mv);
        num(rint, nth("ch", i, "i_load_ma"), I16, llroundf(r.i_load_a * 1000));
        num(rint, nth("ch", i, "valid"), U8, r.valid);
        num(soh, nth("ch", i, "soh_pct"), U8, f_soh[i] < 0 ? 0 : (int)(f_soh[i] * 100));
        num(soh, nth("ch", i, "r_ohmic_mohm_x10"), U16, ohmic);
        num(soh, nth("ch", i, "r_total_mohm_x10"), U16, total);
        num(soh, nth("ch", i, "rint_valid"), U8, r.valid);
        num(soh, nth("ch", i, "soh_confidence"), U8, f_soh[i] < 0 ? 0 : 100);
    }
    num(bal, "nb", U8, nb());
    for (int i = 0; i < nb(); i++) {
        num(bal, nth("ch", i, "flags"), U8, f_prot.stray_current[i] ? 0x04 : 0);
        num(bal, nth("ch", i, "duty_pct"), U8, 100);
    }
    frame(BAT, 0x39, rint);
    frame(BAT, 0x3A, soh);
    frame(BAT, 0x3B, bal);
}

static void system_frames(void)
{
    fields_t ver, heap, up, ip, topo, solar, vic;
    str(ver, "version", "2.0.0", 5);
    frame(SYS, 0x20, ver);
    num(heap, "free_heap", U32, f_heap);
    frame(SYS, 0x21, heap);
    num(up, "uptime_s", U32, f_now_us / 1000000);
    frame(SYS, 0x22, up);
    str(ip, "ip_neutral", "disconnected", 12);
    frame(SYS, 0x23, ip);
    num(topo, "nb_ina", U8, f_prot.nb_ina);
    num(topo, "nb_tca", U8, f_prot.nb_tca);
    num(topo, "valid", U8, f_topology_ok);
    frame(SYS, 0x24, topo);
    const bool on = f_solar_on;
    num(solar, "battery_voltage_mv", I16, on ? llroundf(f_solar.battery_voltage_v * 1000) : 0);
    num(solar, "battery_current_ma", I16, on ? llroundf(f_solar.battery_current_a * 1000) : 0);
    num(solar, "panel_voltage_mv", U16, on ? llroundf(f_solar.panel_voltage_v * 1000) : 0);
    num(solar, "panel_power_w", U16, on ? f_solar.panel_power_w : 0);
    num(solar, "charge_state", U8, on ? f_solar.charge_state : 0);
    num(solar, "error_code", U8, on ? f_solar.error_code : 0);
    num(solar, "yield_today_wh", U32, on ? f_solar.yield_today_wh : 0);
    num(solar, "valid", U8, on);
    frame(SYS, 0x25, solar);
    const int n = f_nb_vic < 4 ? f_nb_vic : 4;
    num(vic, "nb", U8, n);
    for (int i = 0; i < n; i++) {
        num(vic, nth("dev", i, "record_type"), U8, f_vic[i].record_type);
        hex(vic, nth("dev", i, "mac"), to_hex(f_vic[i].mac, 6));
        num(vic, nth("dev", i, "decrypted"), U8, f_vic[i].decrypted);
        hex(vic, nth("dev", i, "data"), to_hex(f_vic[i].raw_decrypted, 10));
        num(vic, nth("dev", i, "rssi"), I8, 0);
    }
    frame(SYS, 0x26, vic);
}

static void control_frames(void)
{
    status_frame();
    fields_t wifi, labels, mqtt, name;
    hex(wifi, "neutral", std::string(100, '0'));
    frame(CTL, 0x35, wifi);
    num(labels, "nb", U8, nb());
    for (int i = 0; i < nb(); i++) str(labels, nth("ch", i, "label"), f_label[i], 9);
    frame(CTL, 0x36, labels);
    hex(mqtt, "neutral", std::string(96, '0'));
    frame(CTL, 0x37, mqtt);
    str(name, "device_name", f_name, 32);
    frame(CTL, 0x38, name);
}

static void smartshunt_frames(void)
{
    double sum = 0, ah = 0;
    int connected = 0;
    bool error = false, locked = false;
    for (int i = 0; i < nb(); i++) {
        ah += f_ah_d[i];
        if (f_prot.battery_state[i] == BMU_STATE_ERROR) error = true;
        if (f_prot.battery_state[i] == BMU_STATE_LOCKED) locked = true;
        if (f_prot.battery_state[i] != BMU_STATE_CONNECTED) continue;
        sum += f_prot.battery_voltages[i];
        connected++;
    }
    const double avg = connected ? sum / connected : 0;
    double soc = (avg - BMU_MIN_VOLTAGE_MV) / (BMU_MAX_VOLTAGE_MV - BMU_MIN_VOLTAGE_MV);
    soc = soc < 0 ? 0 : soc > 1 ? 1 : soc;
    int alarm = 0;
    if (connected && avg < BMU_MIN_VOLTAGE_MV) alarm |= 0x01;
    if (connected && avg > BMU_MAX_VOLTAGE_MV) alarm |= 0x02;
    if (f_climate_on && f_temp > 60) alarm |= 0x08;
    if (error) alarm |= 0x10;
    if (locked) alarm |= 0x20;
    double ck = f_climate_on ? f_temp * 100.0 + 27315 : 0;
    if (ck > 32767) ck = 32767;

    fields_t v, i, s, c, t, temp, al, model, serial;
    num(v, "voltage_cv", U16, (long long)(avg / 10));
    frame(VIC, 0x11, v);
    num(i, "current", I16, 0);
    frame(VIC, 0x12, i);
    num(s, "soc_x100", U16, llround(soc * 10000));
    frame(VIC, 0x13, s);
    num(c, "consumed_dah", I32, (long long)(ah * 10));
    frame(VIC, 0x14, c);
    num(t, "time_to_go", U16, 0xFFFF);
    frame(VIC, 0x15, t);
    num(temp, "temperature_ck", I16, (long long)ck);
    frame(VIC, 0x16, temp);
    num(al, "alarm", U16, alarm);
    frame(VIC, 0x17, al);
    str(model, "model", "KXKM BMU", 8);
    frame(VIC, 0x20, model);
    str(serial, "serial", f_name, (int)strlen(f_name));
    frame(VIC, 0x21, serial);
}

static uint16_t crc16(const uint8_t *d, int n)
{
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < n; i++) {
        crc ^= (uint16_t)(d[i] << 8);
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

static void park_frames(void)
{
    fields_t ch;
    std::vector<uint8_t> raw = {1, (uint8_t)nb()};
    num(ch, "version", U8, 1);
    num(ch, "nb_channels", U8, nb());
    bool stray = false, rint = false, lost = false;
    int lost_mask = 0;
    for (int i = 0; i < nb(); i++) {
        stray |= f_prot.stray_current[i];
        rint |= f_prot.rint_open[i];
        const bmu_tca9535_handle_t &tca = f_tca[i / 4];
        if ((tca.lost || tca.dev == NULL) && f_prot.off_unconfirmed[i]) {
            lost = true;
            lost_mask |= 1 << (i / 4);
        }
        int flags = 0;
        if (f_prot.operator_off[i]) flags |= 0x01;
        if (f_prot.off_unconfirmed[i]) flags |= 0x02;
        if (f_prot.close_fail[i] >= 3) flags |= 0x04;
        if (f_prot.stray_current[i]) flags |= 0x08;
        if (f_prot.return_required[i] && f_prot.battery_voltages[i] < BMU_RETURN_VOLTAGE_MV) flags |= 0x10;
        if (f_prot.ov_return_required[i] && f_prot.battery_voltages[i] >= BMU_OV_RETURN_VOLTAGE_MV) flags |= 0x10;
        if (f_prot.pending_mask & (1u << i)) flags |= 0x20;
        if (f_ina[i].ready && !tca.lost && tca.dev != NULL) flags |= 0x40;
        if (f_prot.channel_hold[i]) flags |= 0x80;
        const bool in_error = f_prot.error_latched[i] || f_prot.battery_state[i] == BMU_STATE_ERROR;
        const int n = f_prot.nb_switch[i];
        const int v[5] = {(int)f_prot.battery_state[i], flags, (int)f_prot.cut_cause[i],
                          in_error ? (int)f_prot.error_cause[i] : 0, n < 0 ? 0 : n > 255 ? 255 : n};
        const char *names[5] = {"state", "flags", "cut_cause", "error_cause", "reconnects"};
        for (int k = 0; k < 5; k++) {
            num(ch, nth("ch", i, names[k]), U8, v[k]);
            raw.push_back((uint8_t)v[k]);
        }
    }

    int flags = 0;
    if (f_prot.fleet_overload) flags |= 0x01;
    if (!f_prot.store_ok) flags |= 0x02;
    if (lost) flags |= 0x04;
    if (stray) flags |= 0x08;
    if (f_pairing.window_open) flags |= 0x10;
    if (rint) flags |= 0x20;
    fields_t sum;
    num(sum, "version", U8, 1);
    num(sum, "flags", U8, flags);
    num(sum, "lost_boards", U8, lost_mask);
    num(sum, "overload_worst", U8, f_prot.fleet_overload && f_prot.overload_worst >= 0 ? f_prot.overload_worst : 0xFF);
    num(sum, "chemistry", U8, (int)BMU_CHEMISTRY);
    num(sum, "low_cut_mv", U16, BMU_MIN_VOLTAGE_MV);
    num(sum, "high_cut_mv", U16, BMU_MAX_VOLTAGE_MV);
    num(sum, "return_mv", U16, BMU_RETURN_VOLTAGE_MV);
    num(sum, "reversible_ma", U16, 10000);
    num(sum, "error_ma", U16, 14000);
    num(sum, "nb_channels", U8, nb());
    num(sum, "channels_crc16", U16, crc16(raw.data(), (int)raw.size()));
    frame(PARK, 0x3C, sum);
    frame(PARK, 0x3D, ch);
    session_frame();
}

static void all_frames(void)
{
    battery_frames();
    system_frames();
    control_frames();
    smartshunt_frames();
    park_frames();
}

/* ── Parcs ─────────────────────────────────────────────────────────── */
static void park(int n)
{
    fakes_reset(n);
    for (int i = 0; i < n; i++) {
        f_prot.battery_voltages[i] = 26700;
        f_prot.battery_currents[i] = 1.5f;
        f_ah_d[i] = 1.5f;
        f_ah_c[i] = 0.25f;
        f_soh[i] = 0.75f;
        f_rint[i].r_ohmic_mohm = 15.5f;
        f_rint[i].r_total_mohm = 18.5f;
        f_rint[i].v_load_mv = 26500;
        f_rint[i].v_ocv_stable_mv = 26750;
        f_rint[i].i_load_a = 1.5f;
        f_rint[i].valid = true;
    }
    f_solar_on = true;
    f_solar.battery_voltage_v = 27.25f;
    f_solar.battery_current_a = 5.25f;
    f_solar.panel_voltage_v = 41.5f;
    f_solar.panel_power_w = 150;
    f_solar.charge_state = 3;
    f_solar.yield_today_wh = 1250;
    f_pairing.bonds = 1;
}

static void write_chr(uint16_t suffix, const void *data, uint16_t len)
{
    TEST_ASSERT_TRUE(gatt_write(find_chr(s_svc[CTL], suffix), 1, data, len) != BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN);
}

static void refuse(uint8_t cmd, uint8_t channel, uint8_t cause, uint8_t status_idx, uint8_t result)
{
    x_refusal[0]++;
    x_refusal[1] = cmd;
    x_refusal[2] = channel;
    x_refusal[3] = cause;
    x_status[0] = cmd;
    x_status[1] = status_idx;
    x_status[2] = result;
}

static void build_frames(void)
{
    s_json = std::string("{\n \"format\": \"kxkm-bmu-ble-frames\",\n \"version\": 1,\n") +
             " \"chemistry\": \"" + BMU_CHEMISTRY_NAME + "\",\n \"cases\": [\n";
    s_first_case = true;

    const int sizes[3] = {1, 4, 16};
    const char *names[3] = {"healthy_1", "healthy_4", "healthy_16"};
    for (int k = 0; k < 3; k++) {
        park(sizes[k]);
        if (sizes[k] == 16) {
            f_nb_vic = 2;
            f_vic[0].record_type = 1;
            f_vic[0].decrypted = true;
            for (int b = 0; b < 6; b++) f_vic[0].mac[b] = (uint8_t)(0xA0 + b);
            for (int b = 0; b < 10; b++) f_vic[0].raw_decrypted[b] = (uint8_t)(b + 1);
            f_vic[1].record_type = 2; /* clé inconnue : données à zéro */
            f_vic[1].mac[0] = 0x11;
        }
        begin_case(names[k]);
        all_frames();
        end_case();
    }

    park(4);
    f_prot.battery_state[1] = BMU_STATE_ERROR;
    f_prot.error_latched[1] = true;
    f_prot.cut_cause[1] = f_prot.error_cause[1] = BMU_CUT_OVERCURRENT;
    begin_case("error_with_cause"); all_frames(); end_case();

    park(4);
    f_prot.battery_state[2] = BMU_STATE_LOCKED;
    f_prot.locked[2] = true;
    f_prot.cut_cause[2] = BMU_CUT_SWITCH_COUNT;
    f_prot.nb_switch[2] = 5;
    begin_case("locked"); all_frames(); end_case();

    park(4);
    f_prot.battery_state[0] = BMU_STATE_DISCONNECTED;
    f_prot.operator_off[0] = true;
    f_prot.cut_cause[0] = BMU_CUT_OPERATOR;
    begin_case("operator_off"); all_frames(); end_case();

    park(4);
    for (int i = 0; i < 4; i++) {
        f_prot.battery_state[i] = BMU_STATE_DISCONNECTED;
        f_prot.cut_cause[i] = BMU_CUT_FLEET_OVERLOAD;
    }
    f_prot.fleet_overload = true;
    f_prot.overload_worst = 2;
    begin_case("fleet_overload"); all_frames(); end_case();

    park(4);
    for (int i = 0; i < 4; i++) f_prot.battery_state[i] = BMU_STATE_DISCONNECTED;
    f_prot.store_ok = false;
    begin_case("store_lost"); all_frames(); end_case();

    park(8);
    f_tca[1].lost = true;
    f_topology_ok = false;
    for (int i = 4; i < 8; i++) {
        f_prot.battery_state[i] = BMU_STATE_DISCONNECTED;
        f_prot.off_unconfirmed[i] = true;
        f_prot.cut_cause[i] = BMU_CUT_HOLD;
        f_prot.channel_hold[i] = true;
    }
    begin_case("board_lost"); all_frames(); end_case();

    park(4);
    f_prot.battery_state[3] = BMU_STATE_DISCONNECTED;
    f_prot.stray_current[3] = true;
    f_prot.battery_currents[3] = 12.0f;
    begin_case("stray_channel"); all_frames(); end_case();

    park(4);
    f_prot.battery_state[1] = BMU_STATE_DISCONNECTED;
    f_prot.battery_voltages[1] = BMU_RETURN_VOLTAGE_MV - 100;
    f_prot.return_required[1] = true;
    f_prot.cut_cause[1] = BMU_CUT_UNDERVOLTAGE;
    begin_case("waiting_return"); all_frames(); end_case();

    park(4);
    for (int i = 0; i < 4; i++) f_prot.battery_state[i] = BMU_STATE_DISCONNECTED;
    f_wait_ret = ESP_ERR_NOT_FINISHED;
    const uint8_t on1[2] = {1, 1};
    write_chr(0x30, on1, 2);
    f_prot.pending_mask = 1u << 1;
    x_status[0] = 0; x_status[1] = 1; x_status[2] = 4;
    begin_case("on_pending"); all_frames(); end_case();

    /* Toutes les valeurs d'énumération, les bornes et le « non disponible » */
    park(32);
    for (int i = 0; i < 32; i++) {
        f_prot.battery_state[i] = (bmu_battery_state_t)(i % 5);
        f_prot.cut_cause[i] = (bmu_cut_cause_t)(i % 14);
        f_prot.error_cause[i] = (bmu_cut_cause_t)((i + 3) % 14);
    }
    f_prot.operator_off[0] = f_prot.off_unconfirmed[0] = f_prot.stray_current[0] = true;
    f_prot.close_fail[0] = 3;
    f_prot.return_required[0] = f_prot.channel_hold[0] = f_prot.rint_open[0] = true;
    f_prot.pending_mask = 1u << 0;
    f_prot.battery_voltages[0] = 0; /* pas de mesure */
    f_prot.battery_voltages[1] = 30000;
    f_prot.battery_currents[1] = -12.5f;
    f_prot.nb_switch[1] = -1; /* compteur illisible */
    f_prot.nb_switch[2] = 254;
    f_ina[31].ready = false;
    f_soh[0] = -1;
    f_rint[0] = {};
    f_solar_on = false;
    f_temp = 61.0f;
    begin_case("extremes_32"); all_frames(); end_case();

    park(4);
    f_climate_on = false;
    f_solar_on = false;
    for (int i = 0; i < 4; i++) {
        f_prot.battery_state[i] = BMU_STATE_DISCONNECTED;
        f_prot.battery_voltages[i] = 0;
        f_prot.battery_currents[i] = 0;
        f_soh[i] = -1;
        f_rint[i] = {};
    }
    begin_case("unavailable"); all_frames(); end_case();

    park(4);
    f_pairing = {true, 42, 2, 2, 3};
    begin_case("pairing_window_open"); park_frames(); end_case();
    f_pairing = {false, 0, 3, 3, 3};
    begin_case("pairing_closed_after_failures"); park_frames(); end_case();

    /* Un refus par motif qu'une commande BLE peut provoquer. BMU_REFUSAL_STRAY
     * ne l'est pas : seules les refermetures R_int le reçoivent. */
    park(4);
    const struct { const char *name; bmu_refusal_t cause; uint8_t wire; esp_err_t ret; uint8_t result; } on[] = {
        {"refused_error", BMU_REFUSAL_ERROR, 1, ESP_ERR_NOT_ALLOWED, 2},
        {"refused_locked", BMU_REFUSAL_LOCKED, 2, ESP_ERR_NOT_ALLOWED, 2},
        {"refused_fleet_overload", BMU_REFUSAL_FLEET_OVERLOAD, 3, ESP_ERR_NOT_ALLOWED, 2},
        {"refused_store_lost", BMU_REFUSAL_STORE_LOST, 4, ESP_ERR_INVALID_STATE, 3},
        {"refused_topology", BMU_REFUSAL_TOPOLOGY, 5, ESP_ERR_INVALID_STATE, 3},
        {"refused_voltage_range", BMU_REFUSAL_VOLTAGE_RANGE, 6, ESP_ERR_INVALID_STATE, 3},
        {"refused_bus_gap", BMU_REFUSAL_BUS_GAP, 7, ESP_ERR_INVALID_STATE, 3},
        {"refused_reconnect_delay", BMU_REFUSAL_RECONNECT_DELAY, 8, ESP_ERR_INVALID_STATE, 3},
        {"refused_set_aside", BMU_REFUSAL_SET_ASIDE, 9, ESP_ERR_NOT_ALLOWED, 2},
        {"refused_hold", BMU_REFUSAL_HOLD, 10, ESP_ERR_INVALID_STATE, 3},
        {"refused_rint_busy", BMU_REFUSAL_RINT_BUSY, 11, ESP_ERR_INVALID_STATE, 3},
        {"refused_unknown", BMU_REFUSAL_UNKNOWN, 15, ESP_ERR_TIMEOUT, 3},
        {"refused_current_range", BMU_REFUSAL_CURRENT_RANGE, 16, ESP_ERR_INVALID_STATE, 3},
    };
    for (const auto &r : on) {
        f_wait_ret = r.ret;
        f_refusal = r.cause;
        f_refusal_channel = 2;
        const uint8_t w[2] = {2, 1};
        write_chr(0x30, w, 2);
        refuse(0, 2, r.wire, 2, r.result);
        begin_case(r.name); status_frame(); session_frame(); end_case();
    }
    f_wait_ret = ESP_OK;
    f_rate_ok = false;
    const uint8_t on2[2] = {2, 1}, charge[2] = {0xFF, 4}, bad[2] = {9, 1};
    write_chr(0x30, on2, 2);
    refuse(0, 2, 13, 2, 3);
    begin_case("refused_rate_limit"); status_frame(); session_frame(); end_case();
    f_rate_ok = true;
    f_wait_ret = ESP_ERR_NOT_FOUND;
    f_refusal = BMU_REFUSAL_NOTHING_CONCERNED;
    f_refusal_channel = BMU_REFUSAL_NO_CHANNEL;
    write_chr(0x31, charge, 2);
    refuse(1, 0xFF, 14, 0, 3); /* octet 1 du statut : nombre de voies */
    begin_case("refused_charge_nothing_concerned"); status_frame(); session_frame(); end_case();
    f_wait_ret = ESP_OK;
    write_chr(0x30, bad, 2);
    refuse(0, 9, 17, 9, 1);
    begin_case("refused_invalid_request"); status_frame(); session_frame(); end_case();

    /* Commandes acceptées : le dernier refus reste, inchangé */
    f_charge_count = 3;
    write_chr(0x31, charge, 2);
    x_status[0] = 1; x_status[1] = 3; x_status[2] = 0;
    begin_case("charge_fleet_accepted"); status_frame(); session_frame(); end_case();

    park(4);
    f_prot.battery_state[1] = BMU_STATE_DISCONNECTED;
    f_prot.battery_voltages[1] = BMU_OV_RETURN_VOLTAGE_MV + 100;
    f_prot.ov_return_required[1] = true;
    f_prot.cut_cause[1] = BMU_CUT_OVERVOLTAGE;
    begin_case("waiting_overvoltage"); all_frames(); end_case();

    s_json += "\n ]\n}\n";
}

/* ── Tests ─────────────────────────────────────────────────────────── */
void setUp(void) {}
void tearDown(void) {}

static std::string read_file(const char *path)
{
    std::string s;
    FILE *f = fopen(path, "rb");
    if (!f) return s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}
static void write_file(const char *path, const std::string &s)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    TEST_ASSERT_EQUAL(s.size(), fwrite(s.data(), 1, s.size(), f));
    fclose(f);
}

void test_every_field_of_every_case_matches_its_inputs(void)
{
    build_frames();
    write_file(TEST_OUT_DIR "/ble_frames_v1.json", s_json);
}

void test_frames_are_those_of_the_versioned_file(void)
{
    TEST_ASSERT_TRUE_MESSAGE(s_json.find("waiting_overvoltage") != std::string::npos,
                             "génération incomplète");
    if (getenv("FRAMES_WRITE") != NULL) {
        write_file(VERSIONED, s_json);
        return;
    }
    const std::string ref = read_file(VERSIONED);
    if (ref == s_json) return;
    size_t i = 0, line = 1;
    while (i < ref.size() && i < s_json.size() && ref[i] == s_json[i]) line += ref[i++] == '\n';
    char msg[200];
    snprintf(msg, sizeof(msg), "BLE protocol differs from " VERSIONED " at line %zu "
             "(see " TEST_OUT_DIR "/ble_frames_v1.json; `make frames` if intended)", line);
    TEST_FAIL_MESSAGE(msg);
}

int main(void)
{
    s_svc[BAT] = bmu_ble_battery_svc_defs();
    s_svc[SYS] = bmu_ble_system_svc_defs();
    s_svc[CTL] = bmu_ble_control_svc_defs();
    s_svc[VIC] = bmu_ble_victron_gatt_svc_defs();
    s_svc[PARK] = bmu_ble_park_svc_defs();
    assign_handles(s_svc, NB_SVC);

    UNITY_BEGIN();
    RUN_TEST(test_every_field_of_every_case_matches_its_inputs);
    RUN_TEST(test_frames_are_those_of_the_versioned_file);
    return UNITY_END();
}
