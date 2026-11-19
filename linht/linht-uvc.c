/*
 * linht-uvc: feed the USB UVC gadget (f_uvc via configfs) with frames from
 * ioquake3's shared-memory ring (/dev/shm/q3frame), or a test pattern when
 * the game is not running.
 *
 * usage: linht-uvc [-d /dev/videoN] [-W 320] [-H 240] [-f 30]
 *
 * Single format (YUYV), single frame size, matching the configfs descriptors
 * created by linht-gadget.sh.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>

#include <linux/usb/ch9.h>
#include <linux/usb/g_uvc.h>
#include <linux/usb/video.h>
#include <linux/videodev2.h>

#include "q3frame_shm.h"

#define NBUFS 4

static int W = 320, H = 240, FPS = 30, MAXPAYLOAD = 3072;
static volatile sig_atomic_t quit;

struct buf { void *p; size_t len; };

static int fd = -1;
static struct buf bufs[NBUFS];
static int nbufs, streaming;
static int freebuf[NBUFS], nfree, inflight;	/* dequeued buffers ready to fill; buffers owned by the driver */
static struct uvc_streaming_control probe, commit;
static int pending_cs;	/* control selector awaiting a SET_CUR data stage */

static q3frame_shm_t *shm;
static size_t shm_size;
static uint32_t last_seq;
static unsigned pattern_t;

static void on_sig(int s) { (void)s; quit = 1; }

static uint64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000u + ts.tv_nsec / 1000;
}

static int find_uvc_node(char *out, size_t n)
{
	DIR *d = opendir("/dev");
	struct dirent *e;
	if (!d) return -1;
	while ((e = readdir(d))) {
		char path[300];
		struct v4l2_capability cap;
		int f;
		if (strncmp(e->d_name, "video", 5)) continue;
		snprintf(path, sizeof(path), "/dev/%s", e->d_name);
		f = open(path, O_RDWR | O_NONBLOCK);
		if (f < 0) continue;
		if (!ioctl(f, VIDIOC_QUERYCAP, &cap) && strstr((char *)cap.driver, "uvc") &&
		    (cap.device_caps & V4L2_CAP_VIDEO_OUTPUT)) {
			close(f); closedir(d);
			snprintf(out, n, "%s", path);
			return 0;
		}
		close(f);
	}
	closedir(d);
	return -1;
}

static void fill_ctrl(struct uvc_streaming_control *c)
{
	memset(c, 0, sizeof(*c));
	c->bmHint = 1;
	c->bFormatIndex = 1;
	c->bFrameIndex = 1;
	c->dwFrameInterval = 10000000 / FPS;
	c->dwMaxVideoFrameSize = W * H * 2;
	c->dwMaxPayloadTransferSize = MAXPAYLOAD;
	c->bmFramingInfo = 3;
	c->bPreferedVersion = 1;
	c->bMaxVersion = 1;
}

/* ---- shared memory ---- */

static void shm_try_attach(void)
{
	int f;
	struct stat st;
	if (shm) {
		/* re-attach if the writer resized or recreated the ring */
		if (stat(Q3FRAME_SHM_PATH, &st) < 0 || (size_t)st.st_size != shm_size) {
			munmap(shm, shm_size); shm = NULL;
		} else return;
	}
	f = open(Q3FRAME_SHM_PATH, O_RDONLY);
	if (f < 0) return;
	if (fstat(f, &st) == 0 && (size_t)st.st_size >= sizeof(q3frame_shm_t)) {
		void *p = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, f, 0);
		if (p != MAP_FAILED) { shm = p; shm_size = st.st_size; }
	}
	close(f);
}

/* newest published game frame number, 0 if no game is exporting */
static uint32_t game_seq(void)
{
	shm_try_attach();
	if (shm && __atomic_load_n(&shm->magic, __ATOMIC_ACQUIRE) == Q3FRAME_MAGIC &&
	    shm_size >= Q3FRAME_SHM_SIZE(shm->width, shm->height))
		return __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
	return 0;
}

/* copy (centered/cropped) game frame or draw a test pattern into dst */
static int produce_frame(uint8_t *dst)
{
	uint32_t seq;
	shm_try_attach();
	if (shm && __atomic_load_n(&shm->magic, __ATOMIC_ACQUIRE) == Q3FRAME_MAGIC &&
	    shm_size >= Q3FRAME_SHM_SIZE(shm->width, shm->height)) {
		seq = __atomic_load_n(&shm->seq, __ATOMIC_ACQUIRE);
		if (seq != 0) {
			const uint8_t *src = Q3FRAME_BUF(shm, seq);
			int sw = shm->width, sh = shm->height;
			int cw = sw < W ? sw : W, ch = sh < H ? sh : H;
			int dx = (W - cw) / 2 & ~1, dy = (H - ch) / 2;
			int sx = (sw - cw) / 2 & ~1, sy = (sh - ch) / 2;
			int y;
			if (cw != W || ch != H)	/* letterbox: black in YUYV */
				for (y = 0; y < W * H; y++) { dst[2*y] = 16; dst[2*y+1] = 128; }
			for (y = 0; y < ch; y++)
				memcpy(dst + ((dy + y) * W + dx) * 2, src + ((sy + y) * sw + sx) * 2, cw * 2);
			if (seq != last_seq) { last_seq = seq; return 1; }
			return 0;
		}
	}
	/* test pattern: moving vertical bars + "no game" grey */
	{
		int x, y;
		pattern_t++;
		for (y = 0; y < H; y++)
			for (x = 0; x < W; x += 2) {
				uint8_t *d = dst + (y * W + x) * 2;
				int bar = ((x + pattern_t * 2) / 40) & 7;
				static const uint8_t yv[8] = {235, 210, 170, 145, 106, 81, 41, 16};
				static const uint8_t uv[8] = {128, 16, 166, 54, 202, 90, 240, 128};
				static const uint8_t vv[8] = {128, 146, 16, 34, 222, 240, 110, 128};
				d[0] = d[2] = yv[bar]; d[1] = uv[bar]; d[3] = vv[bar];
			}
	}
	return 1;
}

/* ---- V4L2 buffer handling ---- */

static void stream_off(void)
{
	int type = V4L2_BUF_TYPE_VIDEO_OUTPUT, i;
	struct v4l2_requestbuffers rb = {0};
	if (!streaming && !nbufs) return;
	ioctl(fd, VIDIOC_STREAMOFF, &type);
	for (i = 0; i < nbufs; i++) munmap(bufs[i].p, bufs[i].len);
	rb.count = 0; rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; rb.memory = V4L2_MEMORY_MMAP;
	ioctl(fd, VIDIOC_REQBUFS, &rb);
	nbufs = 0; streaming = 0;
	fprintf(stderr, "linht-uvc: stream off\n");
}

static int queue_buf(int i)
{
	struct v4l2_buffer b = {0};
	produce_frame(bufs[i].p);
	b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	b.memory = V4L2_MEMORY_MMAP;
	b.index = i;
	b.bytesused = W * H * 2;
	return ioctl(fd, VIDIOC_QBUF, &b);
}

static void stream_on(void)
{
	struct v4l2_format fmt = {0};
	struct v4l2_requestbuffers rb = {0};
	int i, type = V4L2_BUF_TYPE_VIDEO_OUTPUT;

	stream_off();
	fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	fmt.fmt.pix.width = W;
	fmt.fmt.pix.height = H;
	fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
	fmt.fmt.pix.field = V4L2_FIELD_NONE;
	fmt.fmt.pix.sizeimage = W * H * 2;
	if (ioctl(fd, VIDIOC_S_FMT, &fmt) < 0) { perror("S_FMT"); return; }

	rb.count = NBUFS; rb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(fd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return; }
	nbufs = rb.count;
	for (i = 0; i < nbufs; i++) {
		struct v4l2_buffer b = {0};
		b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; b.memory = V4L2_MEMORY_MMAP; b.index = i;
		if (ioctl(fd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return; }
		bufs[i].len = b.length;
		bufs[i].p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
		if (bufs[i].p == MAP_FAILED) { perror("mmap"); return; }
	}
	/* low latency: one buffer on the wire, the rest free; the pump sends each
	 * new game frame as soon as it is published */
	nfree = 0;
	for (i = 1; i < nbufs; i++)
		freebuf[nfree++] = i;
	inflight = 0;
	if (queue_buf(0) < 0) { perror("QBUF"); return; }
	inflight = 1;
	if (ioctl(fd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return; }
	streaming = 1;
	fprintf(stderr, "linht-uvc: stream on %dx%d YUYV @%d fps, %d bufs\n", W, H, FPS, nbufs);
}

/* ---- UVC control requests ---- */

static void handle_streaming_req(uint8_t req, uint8_t cs, struct uvc_request_data *r)
{
	struct uvc_streaming_control *c = (void *)r->data;
	if (cs != UVC_VS_PROBE_CONTROL && cs != UVC_VS_COMMIT_CONTROL) return;	/* stall */
	r->length = sizeof(*c);
	switch (req) {
	case UVC_SET_CUR: pending_cs = cs; r->length = 34; break;
	case UVC_GET_CUR: memcpy(c, cs == UVC_VS_PROBE_CONTROL ? &probe : &commit, sizeof(*c)); break;
	case UVC_GET_MIN: case UVC_GET_MAX: case UVC_GET_DEF: fill_ctrl(c); break;
	case UVC_GET_RES: memset(c, 0, sizeof(*c)); break;
	case UVC_GET_LEN: r->data[0] = 0; r->data[1] = 34; r->length = 2; break;
	case UVC_GET_INFO: r->data[0] = 3; r->length = 1; break;
	default: r->length = -EL2HLT;
	}
}

static void handle_setup(struct usb_ctrlrequest *ctrl)
{
	struct uvc_request_data r;
	uint8_t cs = ctrl->wValue >> 8, entity = ctrl->wIndex >> 8;
	memset(&r, 0, sizeof(r));
	r.length = -EL2HLT;	/* default: stall */

	if ((ctrl->bRequestType & USB_TYPE_MASK) == USB_TYPE_CLASS &&
	    (ctrl->bRequestType & USB_RECIP_MASK) == USB_RECIP_INTERFACE) {
		/* entity 0 = interface itself. Probe/commit live on the VS interface;
		 * VC-interface requests with entity 0 are power-mode/error-code. */
		if (entity == 0 && (cs == UVC_VS_PROBE_CONTROL || cs == UVC_VS_COMMIT_CONTROL) &&
		    (ctrl->wIndex & 0xff) != 0 /* VC interface is first in our gadget */)
			handle_streaming_req(ctrl->bRequest, cs, &r);
		else if (entity == 0 && cs == UVC_VC_REQUEST_ERROR_CODE_CONTROL && ctrl->bRequest == UVC_GET_CUR) {
			r.data[0] = 0; r.length = 1;
		}
	}
	if (r.length > 0 && r.length > ctrl->wLength) r.length = ctrl->wLength;
	if (ioctl(fd, UVCIOC_SEND_RESPONSE, &r) < 0) perror("SEND_RESPONSE");
}

static void handle_data(struct uvc_request_data *d)
{
	struct uvc_streaming_control *tgt = pending_cs == UVC_VS_COMMIT_CONTROL ? &commit : &probe;
	struct uvc_streaming_control in;
	memset(&in, 0, sizeof(in));
	memcpy(&in, d->data, d->length > (int)sizeof(in) ? sizeof(in) : (size_t)d->length);
	/* we offer exactly one format/frame/interval: clamp everything to it */
	fill_ctrl(tgt);
	(void)in;
	if (pending_cs == UVC_VS_COMMIT_CONTROL)
		fprintf(stderr, "linht-uvc: commit\n");
	pending_cs = 0;
}

static void handle_event(void)
{
	struct v4l2_event ev;
	struct uvc_event *u = (void *)&ev.u.data;
	if (ioctl(fd, VIDIOC_DQEVENT, &ev) < 0) return;
	switch (ev.type) {
	case UVC_EVENT_CONNECT: fprintf(stderr, "linht-uvc: host connected\n"); break;
	case UVC_EVENT_DISCONNECT: fprintf(stderr, "linht-uvc: host disconnected\n"); stream_off(); break;
	case UVC_EVENT_SETUP: handle_setup(&u->req); break;
	case UVC_EVENT_DATA: handle_data(&u->data); break;
	case UVC_EVENT_STREAMON: stream_on(); break;
	case UVC_EVENT_STREAMOFF: stream_off(); break;
	}
}

int main(int argc, char **argv)
{
	char dev[64] = "";
	int o, i;
	static const unsigned evs[] = { UVC_EVENT_CONNECT, UVC_EVENT_DISCONNECT, UVC_EVENT_SETUP,
		UVC_EVENT_DATA, UVC_EVENT_STREAMON, UVC_EVENT_STREAMOFF };
	uint64_t last_send = 0;
	uint32_t sent_seq = 0;

	while ((o = getopt(argc, argv, "d:W:H:f:p:")) != -1)
		switch (o) {
		case 'd': snprintf(dev, sizeof(dev), "%s", optarg); break;
		case 'W': W = atoi(optarg) & ~1; break;
		case 'H': H = atoi(optarg); break;
		case 'f': FPS = atoi(optarg); break;
		case 'p': MAXPAYLOAD = atoi(optarg); break;
		default: fprintf(stderr, "usage: %s [-d dev] [-W w] [-H h] [-f fps] [-p maxpayload]\n", argv[0]); return 2;
		}
	if (!dev[0] && find_uvc_node(dev, sizeof(dev)) < 0) { fprintf(stderr, "no UVC gadget video node\n"); return 1; }
	fd = open(dev, O_RDWR | O_NONBLOCK);
	if (fd < 0) { perror(dev); return 1; }
	for (i = 0; i < (int)(sizeof(evs) / sizeof(evs[0])); i++) {
		struct v4l2_event_subscription s = { .type = evs[i] };
		if (ioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &s) < 0) perror("SUBSCRIBE_EVENT");
	}
	fill_ctrl(&probe); fill_ctrl(&commit);
	signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
	fprintf(stderr, "linht-uvc: %s, %dx%d YUYV, %d fps max\n", dev, W, H, FPS);

	while (!quit) {
		struct pollfd p = { .fd = fd, .events = POLLPRI | (streaming ? POLLOUT : 0) };
		uint64_t t;
		uint32_t seq;
		if (poll(&p, 1, 2) < 0 && errno != EINTR) { perror("poll"); break; }
		if (p.revents & POLLPRI) handle_event();
		if (!streaming) continue;

		/* reclaim every buffer the host has finished with */
		for (;;) {
			struct v4l2_buffer b = {0};
			b.type = V4L2_BUF_TYPE_VIDEO_OUTPUT; b.memory = V4L2_MEMORY_MMAP;
			if (ioctl(fd, VIDIOC_DQBUF, &b) < 0) break;
			if (nfree < NBUFS) freebuf[nfree++] = b.index;
			if (inflight > 0) inflight--;
		}

		/* send a new game frame immediately (at most one waiting behind the
		 * one on the wire); otherwise keep the stream alive at 10 fps */
		t = now_us();
		seq = game_seq();
		if (nfree > 0 &&
		    ((seq && seq != sent_seq && inflight < 2) ||
		     (inflight == 0 && t - last_send > 100000))) {
			int i = freebuf[--nfree];
			if (queue_buf(i) == 0) { inflight++; sent_seq = seq; last_send = t; }
			else freebuf[nfree++] = i;
		}
	}
	stream_off();
	close(fd);
	return 0;
}
