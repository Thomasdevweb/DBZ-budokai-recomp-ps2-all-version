/* Tests of the DualShock 2 description (engine/input/ps2_ds2.c, DEC-025):
 * replies to each command against the public protocol descriptions (psx-spx
 * "Controllers", CuriousInventor "Interfacing a PS2 controller"), see
 * docs/technical/PAD_PHASE5.md. */
#include "input/ps2_ds2.h"

#include <stdio.h>
#include <string.h>

static int checks, failures;
#define CHECK(x) do { ++checks; if (!(x)) { ++failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long a_ = (unsigned long long)(a), b_ = (unsigned long long)(b); ++checks; \
    if (a_ != b_) { ++failures; printf("FAIL %s:%d: %s = %llx, expected %llx\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

static Ps2Ds2 d;
static uint8_t rx[PS2_DS2_MAX_REPLY];

/* sends {01, cmd, 00, a0..a5} with n bytes in all; returns the reply length */
static int xf(uint8_t cmd, int n, uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3, uint8_t a4, uint8_t a5) {
    uint8_t tx[21] = {0x01, cmd, 0x00, a0, a1, a2, a3, a4, a5};
    return ps2_ds2_transfer(&d, tx, n, rx);
}
static void data_is(const uint8_t* want, int n) {
    for (int i = 0; i < n; ++i) CHECK_EQ(rx[3 + i], want[i]);
}
static void cfg_reply(uint8_t cmd, uint8_t a0, uint8_t a1, const uint8_t* want) {
    CHECK_EQ(xf(cmd, 9, a0, a1, 0, 0, 0, 0), 9);
    CHECK_EQ(rx[0], 0xff); CHECK_EQ(rx[1], 0xf3); CHECK_EQ(rx[2], 0x5a);
    data_is(want, 6);
}

int main(void) {
    /* nothing plugged in */
    ps2_ds2_reset(&d, 0);
    CHECK_EQ(xf(0x42, 5, 0, 0, 0, 0, 0, 0), 0);
    CHECK_EQ(d.transfers, 0);

    /* power-on: digital, ID 0x41, two button bytes, active low */
    ps2_ds2_reset(&d, 1);
    CHECK_EQ(ps2_ds2_id(&d), 0x41);
    CHECK_EQ(xf(0x42, 5, 0, 0, 0, 0, 0, 0), 5);
    CHECK_EQ(rx[0], 0xff); CHECK_EQ(rx[1], 0x41); CHECK_EQ(rx[2], 0x5a);
    CHECK_EQ(rx[3], 0xff); CHECK_EQ(rx[4], 0xff);
    d.in.buttons = PS2_DS2_START | PS2_DS2_LEFT | PS2_DS2_CROSS | PS2_DS2_L2;
    xf(0x42, 5, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(rx[3], 0x77); /* ~(bit 3 | bit 7) */
    CHECK_EQ(rx[4], 0xbe); /* ~(bit 6 | bit 0) */
    CHECK_EQ(rx[5], 0x00); /* nothing past the digital reply */
    d.in.buttons = 0;

    /* 0x43 01 in normal mode: answers like a poll, then configuration mode */
    CHECK_EQ(xf(0x43, 5, 1, 0, 0, 0, 0, 0), 5);
    CHECK_EQ(rx[1], 0x41); CHECK_EQ(rx[3], 0xff);
    CHECK_EQ(d.config, 1);
    CHECK_EQ(ps2_ds2_id(&d), 0xf3);

    static const uint8_t z[6] = {0};
    static const uint8_t st_dig[6] = {0x03, 0x02, 0x00, 0x02, 0x01, 0x00};
    static const uint8_t act0[6] = {0x00, 0x00, 0x01, 0x02, 0x00, 0x0a};
    static const uint8_t act1[6] = {0x00, 0x00, 0x01, 0x01, 0x01, 0x14};
    static const uint8_t comb0[6] = {0x00, 0x00, 0x02, 0x00, 0x01, 0x00};
    static const uint8_t mode0[6] = {0x00, 0x00, 0x00, 0x04, 0x00, 0x00};
    static const uint8_t mode1[6] = {0x00, 0x00, 0x00, 0x07, 0x00, 0x00};
    cfg_reply(0x45, 0, 0, st_dig);
    cfg_reply(0x46, 0, 0, act0);
    cfg_reply(0x46, 1, 0, act1);
    cfg_reply(0x46, 2, 0, z);
    cfg_reply(0x47, 0, 0, comb0);
    cfg_reply(0x4c, 0, 0, mode0);
    cfg_reply(0x4c, 1, 0, mode1);
    cfg_reply(0x4c, 2, 0, z);
    cfg_reply(0x41, 0, 0, z); /* digital mode: zeros */
    /* config-mode poll: buttons and sticks even in digital mode */
    d.in.lx = 0x12;
    static const uint8_t cpoll[6] = {0xff, 0xff, 0x80, 0x80, 0x12, 0x80};
    cfg_reply(0x42, 0, 0, cpoll);
    d.in.lx = PS2_DS2_STICK_CENTRE;

    /* 0x4d: reply = previous mapping (initially all 0xff) */
    {
        uint8_t tx[9] = {0x01, 0x4d, 0x00, 0x00, 0x01, 0xff, 0xff, 0xff, 0xff};
        CHECK_EQ(ps2_ds2_transfer(&d, tx, 9, rx), 9);
        static const uint8_t ff[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        data_is(ff, 6);
        CHECK_EQ(ps2_ds2_transfer(&d, tx, 9, rx), 9);
        static const uint8_t m01[6] = {0x00, 0x01, 0xff, 0xff, 0xff, 0xff};
        data_is(m01, 6);
    }
    /* 0x40: previous value (default 2), 0xff past index 0x0b */
    static const uint8_t v2[6] = {0, 0, 0x02, 0, 0, 0}, v5[6] = {0, 0, 0x05, 0, 0, 0}, vff[6] = {0, 0, 0xff, 0, 0, 0};
    cfg_reply(0x40, 3, 5, v2);
    cfg_reply(0x40, 3, 2, v5);
    cfg_reply(0x40, 0x0c, 2, vff);

    /* 0x44: analog + lock; bad Led value: Err 0xff, mode kept */
    static const uint8_t err[6] = {0, 0, 0xff, 0, 0, 0};
    cfg_reply(0x44, 1, 3, z);
    CHECK_EQ(d.analog, 1); CHECK_EQ(d.locked, 1);
    cfg_reply(0x44, 2, 0, err);
    CHECK_EQ(d.analog, 1); CHECK_EQ(d.locked, 0);
    cfg_reply(0x44, 1, 1, z); /* lock only for key 3 */
    CHECK_EQ(d.locked, 0);
    cfg_reply(0x44, 1, 2, z);
    CHECK_EQ(d.locked, 0);
    cfg_reply(0x44, 1, 7, z); /* key AND 3 */
    CHECK_EQ(d.locked, 1);
    static const uint8_t st_ana[6] = {0x03, 0x02, 0x01, 0x02, 0x01, 0x00};
    cfg_reply(0x45, 0, 0, st_ana); /* LED on */
    static const uint8_t caps[6] = {0xff, 0xff, 0x03, 0x00, 0x00, 0x5a};
    cfg_reply(0x41, 0, 0, caps);
    cfg_reply(0x43, 1, 0, z); /* stays in configuration mode */
    CHECK_EQ(d.config, 1);
    cfg_reply(0x43, 0, 0, z); /* leaves */
    CHECK_EQ(d.config, 0);

    /* analog: ID 0x73, buttons + RX RY LX LY */
    CHECK_EQ(ps2_ds2_id(&d), 0x73);
    d.in.rx = 0x01; d.in.ry = 0x02; d.in.lx = 0x03; d.in.ly = 0x04;
    d.in.buttons = PS2_DS2_R1;
    CHECK_EQ(xf(0x42, 9, 0, 0, 0, 0, 0, 0), 9);
    CHECK_EQ(rx[1], 0x73);
    static const uint8_t ana[6] = {0xff, 0xf7, 0x01, 0x02, 0x03, 0x04};
    data_is(ana, 6);
    /* motors through the mapping 00 01: small on only for 0xff, large = value */
    xf(0x42, 9, 0xff, 0x40, 0, 0, 0, 0);
    CHECK_EQ(d.small_motor, 1); CHECK_EQ(d.large_motor, 0x40);
    xf(0x42, 9, 0xfe, 0x00, 0, 0, 0, 0);
    CHECK_EQ(d.small_motor, 0); CHECK_EQ(d.large_motor, 0);
    xf(0x43, 9, 0xff, 0x40, 0, 0, 0, 0); /* 0x43 does not drive the motors */
    CHECK_EQ(d.small_motor, 0);
    CHECK_EQ(d.config, 0); /* argument 0xff: not "enter" */

    /* 0x4f: all 18 bytes -> ID 0x79, pressures after the sticks */
    xf(0x43, 9, 1, 0, 0, 0, 0, 0);
    {
        uint8_t tx[9] = {0x01, 0x4f, 0x00, 0xff, 0xff, 0x03, 0x00, 0x00, 0x00};
        ps2_ds2_transfer(&d, tx, 9, rx);
    }
    xf(0x43, 9, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(ps2_ds2_id(&d), 0x79);
    for (int i = 0; i < PS2_DS2_PRESSURES; ++i) d.in.pressure[i] = (uint8_t)(0x10 + i);
    CHECK_EQ(xf(0x42, 21, 0, 0, 0, 0, 0, 0), 21);
    CHECK_EQ(rx[1], 0x79);
    CHECK_EQ(rx[3], 0xff); CHECK_EQ(rx[4], 0xf7); CHECK_EQ(rx[5], 0x01); CHECK_EQ(rx[8], 0x04);
    for (int i = 0; i < PS2_DS2_PRESSURES; ++i) CHECK_EQ(rx[9 + i], 0x10 + i);
    /* odd number of bytes (buttons, sticks, one pressure): rounded up to
     * halfwords, padding byte 0 ⚠ (choice: the sources only give even masks) */
    xf(0x43, 21, 1, 0, 0, 0, 0, 0);
    {
        uint8_t tx[9] = {0x01, 0x4f, 0x00, 0x7f, 0x00, 0x00, 0x00, 0x00, 0x00};
        ps2_ds2_transfer(&d, tx, 9, rx);
    }
    xf(0x43, 9, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(ps2_ds2_id(&d), 0x74);
    CHECK_EQ(xf(0x42, 21, 0, 0, 0, 0, 0, 0), 11);
    CHECK_EQ(rx[9], 0x10); CHECK_EQ(rx[10], 0x00);
    /* 0x44 resets the mask: back to 0x73 */
    xf(0x43, 21, 1, 0, 0, 0, 0, 0);
    cfg_reply(0x44, 1, 0, z);
    xf(0x43, 9, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(ps2_ds2_id(&d), 0x73);
    /* back to digital: two bytes again */
    xf(0x43, 9, 1, 0, 0, 0, 0, 0);
    cfg_reply(0x44, 0, 0, z);
    xf(0x43, 9, 0, 0, 0, 0, 0, 0);
    CHECK_EQ(ps2_ds2_id(&d), 0x41);
    CHECK_EQ(xf(0x42, 5, 0, 0, 0, 0, 0, 0), 5);
    CHECK_EQ(d.per_cmd[0x02] > 0, 1);
    CHECK(d.transfers > 30);

    printf("ds2: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
