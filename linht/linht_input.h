/*
 * LinHT remote input: linht-view (USB host) -> ioquake3 (LinHT), UDP.
 * The ioq3 side binds to in_udpDev (default usb0) only, so nothing on the
 * radio/TUN side can inject input. One event per datagram, little-endian.
 */
#ifndef LINHT_INPUT_H
#define LINHT_INPUT_H

#include <stdint.h>

#define LINHT_INPUT_MAGIC 0x4e49514cu	/* "LQIN" */
#define LINHT_INPUT_PORT  27961

enum {
	LI_KEY = 1,	/* a = SDL scancode, b = SDL keycode, mod = SDL keymod, down */
	LI_MOTION = 2,	/* a = dx, b = dy (relative) */
	LI_MBUTTON = 3,	/* a = SDL button index (1..5), down */
	LI_WHEEL = 4,	/* b = dy (>0 up) */
	LI_CHAR = 5,	/* a = unicode code point (text input) */
	LI_RELEASE_ALL = 6	/* host lost focus: release every held key */
};

typedef struct {
	uint32_t magic;
	uint8_t type;
	uint8_t down;
	uint16_t pad;
	int32_t a;
	int32_t b;
	uint32_t mod;
} linht_input_t;

#endif
