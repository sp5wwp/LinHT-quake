/*
 * LinHT: shared-memory frame ring between ioquake3 (writer, r_uvcOut 1)
 * and linht-uvc (reader). Triple buffer of YUYV 4:2:2 frames.
 *
 * Writer: fills Q3FRAME_BUF(shm, seq+1), then stores seq+1 (release).
 * Reader: loads seq (acquire), copies Q3FRAME_BUF(shm, seq).
 * The writer would have to publish two more frames during one copy to
 * collide; at <=60 fps vs ~0.1 ms copy that does not happen.
 */
#ifndef Q3FRAME_SHM_H
#define Q3FRAME_SHM_H

#include <stdint.h>
#include <stddef.h>

#define Q3FRAME_SHM_PATH "/dev/shm/q3frame"
#define Q3FRAME_MAGIC    0x4d524651u	/* "QFRM" */
#define Q3FRAME_NBUF     3

typedef struct {
	uint32_t magic;		/* set last by the writer */
	uint32_t width;
	uint32_t height;
	uint32_t stride;	/* bytes per line = width * 2 */
	uint32_t seq;		/* last published frame number */
	uint32_t pad[11];	/* header = 64 bytes */
} q3frame_shm_t;

#define Q3FRAME_FRAME_SIZE(w, h)  ((size_t)(w) * (h) * 2)
#define Q3FRAME_SHM_SIZE(w, h)    (sizeof(q3frame_shm_t) + Q3FRAME_NBUF * Q3FRAME_FRAME_SIZE(w, h))
#define Q3FRAME_BUF(shm, seq) \
	((unsigned char *)(shm) + sizeof(q3frame_shm_t) + \
	 ((seq) % Q3FRAME_NBUF) * Q3FRAME_FRAME_SIZE((shm)->width, (shm)->height))

#endif
