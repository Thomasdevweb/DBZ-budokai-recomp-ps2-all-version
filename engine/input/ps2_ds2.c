/* FR : DualShock 2 présentée au jeu (protocole de la manette). */
/* DualShock 2 controller (DEC-025): see ps2_ds2.h. */
#include "input/ps2_ds2.h"

#include <string.h>

void ps2_ds2_reset(Ps2Ds2* d, int connected) {
    memset(d, 0, sizeof *d);
    d->connected = (uint8_t)(connected != 0);
    d->mask[0] = 0x3f; /* buttons + sticks: what analog mode returns without 0x4f */
    memset(d->motor_map, 0xff, sizeof d->motor_map); /* psx-spx: initial state all 0xff */
    memset(d->attr, 0x02, sizeof d->attr);           /* psx-spx: default value 2 */
    d->in.rx = d->in.ry = d->in.lx = d->in.ly = PS2_DS2_STICK_CENTRE;
}

static int mask_bit(const Ps2Ds2* d, int i) { return (d->mask[i >> 3] >> (i & 7)) & 1; }

/* normal-mode data bytes, in reply order */
static int data_bytes(const Ps2Ds2* d, uint8_t* out) {
    uint8_t all[20];
    all[0] = (uint8_t)~d->in.buttons;        /* active low */
    all[1] = (uint8_t)~(d->in.buttons >> 8);
    all[2] = d->in.rx; all[3] = d->in.ry; all[4] = d->in.lx; all[5] = d->in.ly;
    memcpy(all + 6, d->in.pressure, PS2_DS2_PRESSURES);
    if (!d->analog) { out[0] = all[0]; out[1] = all[1]; return 2; }
    int n = 0;
    for (int i = 0; i < 18; ++i)
        if (mask_bit(d, i)) out[n++] = all[i];
    return n;
}

uint8_t ps2_ds2_id(const Ps2Ds2* d) {
    if (d->config) return 0xf3;
    if (!d->analog) return 0x41;
    uint8_t tmp[20];
    int n = data_bytes(d, tmp);
    return (uint8_t)(0x70 | ((n + 1) / 2)); /* low nibble: number of halfwords (0x73, 0x79) */
}

static uint8_t arg(const uint8_t* tx, int n, int i) { return 3 + i < n ? tx[3 + i] : 0; }

static void motors(Ps2Ds2* d, const uint8_t* tx, int n) {
    d->small_motor = 0;
    d->large_motor = 0;
    for (int j = 0; j < 6; ++j) {
        uint8_t v = arg(tx, n, j);
        if (d->motor_map[j] == 0) d->small_motor = v == 0xff; /* small motor: on only for 0xff */
        else if (d->motor_map[j] == 1) d->large_motor = v;
    }
}

int ps2_ds2_transfer(Ps2Ds2* d, const uint8_t* tx, int n, uint8_t* rx) {
    if (!d->connected || n < 2) return 0;
    ++d->transfers;
    uint8_t cmd = tx[1];
    if (cmd >= 0x40 && cmd <= 0x4f) ++d->per_cmd[cmd - 0x40];
    uint8_t* o = rx + 3; /* data bytes */
    memset(rx, 0, PS2_DS2_MAX_REPLY);
    rx[0] = 0xff;
    rx[2] = 0x5a;

    if (!d->config) {
        /* normal mode: 0x42 polls (and drives the motors), 0x43 polls and can
         * enter configuration mode. Other commands answer like a poll ⚠
         * (not documented by the sources). */
        rx[1] = ps2_ds2_id(d);
        int len = 3 + 2 * (rx[1] & 0xf);
        data_bytes(d, o);
        if (cmd == 0x42) motors(d, tx, n);
        if (cmd == 0x43 && arg(tx, n, 0) == 1) d->config = 1;
        return len;
    }

    rx[1] = 0xf3;
    switch (cmd) {
    case 0x42: { /* psx-spx: buttons and sticks, even in digital mode */
        uint8_t all[20];
        Ps2Ds2 t = *d;
        t.analog = 1; t.mask[0] = 0x3f; t.mask[1] = t.mask[2] = 0;
        data_bytes(&t, all);
        memcpy(o, all, 6);
        motors(d, tx, n);
        break;
    }
    case 0x43:
        if (arg(tx, n, 0) == 0) d->config = 0;
        break;
    case 0x44: { /* Led, Key */
        uint8_t led = arg(tx, n, 0), key = arg(tx, n, 1);
        if (led <= 1) {
            d->analog = led;
            d->mask[0] = 0x3f; d->mask[1] = d->mask[2] = 0; /* psx-spx: 0x44 resets the 0x4f setting */
        } else {
            o[2] = 0xff; /* Err */
        }
        d->locked = (key & 3) == 3;
        break;
    }
    case 0x45: /* Typ 03 (PS2 controller), Led */
        o[0] = 0x03; o[1] = 0x02; o[2] = d->analog; o[3] = 0x02; o[4] = 0x01; o[5] = 0x00;
        break;
    case 0x46: /* actuator information: last byte = current drawn */
        if (arg(tx, n, 0) == 0) { o[2] = 0x01; o[3] = 0x02; o[4] = 0x00; o[5] = 0x0a; }
        else if (arg(tx, n, 0) == 1) { o[2] = 0x01; o[3] = 0x01; o[4] = 0x01; o[5] = 0x14; }
        break;
    case 0x47: /* other arguments: zeros ⚠ */
        if (arg(tx, n, 0) == 0) { o[2] = 0x02; o[3] = 0x00; o[4] = 0x01; o[5] = 0x00; }
        break;
    case 0x4c: /* mode table */
        if (arg(tx, n, 0) == 0) o[3] = 0x04;
        else if (arg(tx, n, 0) == 1) o[3] = 0x07;
        break;
    case 0x4d: /* reply: previous mapping */
        for (int j = 0; j < 6; ++j) { o[j] = d->motor_map[j]; d->motor_map[j] = arg(tx, n, j); }
        break;
    case 0x4f:
        for (int j = 0; j < 3; ++j) d->mask[j] = arg(tx, n, j);
        break;
    case 0x41: /* reply mask capability: zeros in digital mode (CuriousInventor); last byte 0x5a ⚠ */
        if (d->analog) { o[0] = 0xff; o[1] = 0xff; o[2] = 0x03; o[5] = 0x5a; }
        break;
    case 0x40: { /* Idx, Val: reply = previous Val (0xff past index 0x0b) */
        uint8_t i = arg(tx, n, 0);
        if (i <= 0x0b) { o[2] = d->attr[i]; d->attr[i] = arg(tx, n, 1); }
        else o[2] = 0xff;
        break;
    }
    default: /* undocumented: zeros ⚠ */
        break;
    }
    return 9;
}
