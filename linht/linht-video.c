// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * linht-video: the game's pictures over TCP, for linht-view -n, in place of
 * the USB webcam (linht-uvc), whose stream stops for good now and then when
 * FART runs beside the game.
 *
 * Reads the frames that ioquake3 publishes in /dev/shm/q3frame and sends each
 * new one to the one viewer that is connected: "QVID", width, height (32 bit,
 * little endian), then width * height * 2 bytes YUYV. The newest frame wins,
 * a viewer that is slow gets fewer. Listens on the USB network only.
 *
 * usage: linht-video [-i usb0] [-p 27962]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "q3frame_shm.h"

static q3frame_shm_t *shm;
static size_t len;
static struct stat id;

/* the game makes the file anew at each start */
static void attach(void)
{
	struct stat st;
	int f;

	if (shm && stat(Q3FRAME_SHM_PATH, &st) == 0 && st.st_ino == id.st_ino && st.st_size == id.st_size &&
	    st.st_ctim.tv_sec == id.st_ctim.tv_sec)
		return;
	if (shm) { munmap(shm, len); shm = NULL; }
	if ((f = open(Q3FRAME_SHM_PATH, O_RDONLY | O_CLOEXEC)) < 0) return;
	if (fstat(f, &id) == 0 && (size_t)id.st_size > sizeof(q3frame_shm_t)) {
		void *p = mmap(NULL, len = (size_t)id.st_size, PROT_READ, MAP_SHARED, f, 0);
		if (p != MAP_FAILED) shm = p;
	}
	close(f);
}

static int put(int s, const void *b, size_t n)
{
	const char *p = b;
	while (n) {
		ssize_t r = send(s, p, n, MSG_NOSIGNAL);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		p += r; n -= (size_t)r;
	}
	return 0;
}

int main(int argc, char **argv)
{
	const char *dev = "usb0";
	int port = 27962, o, one = 1, l;
	struct sockaddr_in a = { .sin_family = AF_INET };
	static unsigned char frame[1024 * 768 * 2];

	while ((o = getopt(argc, argv, "i:p:")) != -1)
		if (o == 'i') dev = optarg;
		else if (o == 'p') port = atoi(optarg);
		else { fprintf(stderr, "usage: %s [-i dev] [-p port]\n", argv[0]); return 2; }
	l = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	a.sin_port = htons((uint16_t)port);
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	if (l < 0 || setsockopt(l, SOL_SOCKET, SO_BINDTODEVICE, dev, strlen(dev)) < 0 ||
	    bind(l, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(l, 1) < 0) { perror("linht-video"); return 1; }
	for (;;) {
		int s = accept4(l, NULL, NULL, SOCK_CLOEXEC), buf = 2 * 320 * 240 * 2;
		struct timeval t = { 3, 0 };
		uint32_t sent = 0;
		unsigned n = 0;

		if (s < 0) { sleep(1); continue; }
		/* little buffered: a frame waits here, not in the socket */
		setsockopt(s, SOL_SOCKET, SO_SNDBUF, &buf, sizeof(buf));
		setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		fprintf(stderr, "linht-video: viewer connected\n");
		for (;;) {
			uint32_t h[3], seq;
			size_t sz;
			struct timespec w = { 0, 2000000 };

			if (n++ % 256 == 0 || !shm) attach();
			if (!shm || __atomic_load_n(&shm->magic, __ATOMIC_ACQUIRE) != Q3FRAME_MAGIC ||
			    (seq = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE)) == 0 || seq == sent) {
				char c;
				if (recv(s, &c, 1, MSG_DONTWAIT) == 0) break;	/* the viewer has gone */
				nanosleep(&w, NULL);
				continue;
			}
			memcpy(h, "QVID", 4); h[1] = shm->width; h[2] = shm->height;
			sz = Q3FRAME_FRAME_SIZE(h[1], h[2]);
			if (sz > sizeof(frame) || Q3FRAME_SHM_SIZE(h[1], h[2]) > len) { nanosleep(&w, NULL); shm = NULL; continue; }
			memcpy(frame, Q3FRAME_BUF(shm, seq), sz);
			sent = seq;
			if (__atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE) - seq >= Q3FRAME_NBUF - 1)
				continue;	/* overwritten meanwhile */
			if (put(s, h, sizeof(h)) < 0 || put(s, frame, sz) < 0) break;
		}
		close(s);
		fprintf(stderr, "linht-video: viewer gone\n");
	}
}
