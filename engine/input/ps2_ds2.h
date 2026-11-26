/* DualShock 2 controller as seen by the pad driver: the commands it answers
 * on its serial link and its replies (DEC-025). This is a description of the
 * peripheral, fed by host input; no console hardware (SIO2, DMA) is modelled.
 * Reply bytes come from public descriptions of the protocol (psx-spx
 * "Controllers", CuriousInventor "Interfacing a PS2 controller"); see
 * docs/technical/PAD_PHASE5.md for the table and the points marked ⚠. */
#ifndef PS2_DS2_H
#define PS2_DS2_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* buttons: bit set = pressed, in the order of the two reply bytes
 * (low byte first, the controller sends them active low) */
enum {
    PS2_DS2_SELECT = 1u << 0, PS2_DS2_L3 = 1u << 1, PS2_DS2_R3 = 1u << 2, PS2_DS2_START = 1u << 3,
    PS2_DS2_UP = 1u << 4, PS2_DS2_RIGHT = 1u << 5, PS2_DS2_DOWN = 1u << 6, PS2_DS2_LEFT = 1u << 7,
    PS2_DS2_L2 = 1u << 8, PS2_DS2_R2 = 1u << 9, PS2_DS2_L1 = 1u << 10, PS2_DS2_R1 = 1u << 11,
    PS2_DS2_TRIANGLE = 1u << 12, PS2_DS2_CIRCLE = 1u << 13, PS2_DS2_CROSS = 1u << 14, PS2_DS2_SQUARE = 1u << 15,
};
/* pressure bytes, in reply order */
enum {
    PS2_DS2_P_RIGHT, PS2_DS2_P_LEFT, PS2_DS2_P_UP, PS2_DS2_P_DOWN, PS2_DS2_P_TRIANGLE, PS2_DS2_P_CIRCLE,
    PS2_DS2_P_CROSS, PS2_DS2_P_SQUARE, PS2_DS2_P_L1, PS2_DS2_P_R1, PS2_DS2_P_L2, PS2_DS2_P_R2, PS2_DS2_PRESSURES
};

#define PS2_DS2_STICK_CENTRE 0x80u  /* choice of this project ⚠ (a real stick rests near the middle) */
#define PS2_DS2_MAX_REPLY 21        /* header (3) + 18 data bytes */

typedef struct Ps2Ds2Input {
    uint16_t buttons;                    /* PS2_DS2_* bits, 1 = pressed */
    uint8_t rx, ry, lx, ly;              /* 0x00 = left / up, 0xff = right / down */
    uint8_t pressure[PS2_DS2_PRESSURES]; /* 0x00 released .. 0xff fully pressed */
} Ps2Ds2Input;

typedef struct Ps2Ds2 {
    uint8_t connected;   /* 0: nothing on the port (no reply at all) */
    uint8_t analog;      /* 0: digital (LED off, ID 0x41), 1: analog (LED on) */
    uint8_t locked;      /* analog button locked by 0x44 (key 3) */
    uint8_t config;      /* in configuration mode (ID 0xf3) */
    uint8_t mask[3];     /* 0x4f reply mask: bits 0-1 buttons, 2-5 sticks, 6-17 pressures */
    uint8_t motor_map[6];/* 0x4d: what each poll command byte drives (0 small, 1 large, 0xff nothing) */
    uint8_t attr[12];    /* 0x40 values (meaning not documented) */
    Ps2Ds2Input in;
    uint8_t small_motor; /* on (1) / off (0), from the last poll */
    uint8_t large_motor; /* 0x00-0xff, from the last poll */
    uint64_t transfers, per_cmd[0x10]; /* diagnostics: commands 0x40-0x4f */
} Ps2Ds2;

/* power-on state: digital mode, unlocked, sticks centred, nothing pressed */
void ps2_ds2_reset(Ps2Ds2* d, int connected);
/* ID byte (second reply byte) in the current mode */
uint8_t ps2_ds2_id(const Ps2Ds2* d);
/* One exchange: tx = {0x01, command, 0x00, arguments...} (n bytes). Writes
 * the reply into rx (PS2_DS2_MAX_REPLY bytes at most: 0xff, ID, 0x5a, data)
 * and returns its length, or 0 when nothing is connected. */
int ps2_ds2_transfer(Ps2Ds2* d, const uint8_t* tx, int n, uint8_t* rx);

#ifdef __cplusplus
}
#endif
#endif
