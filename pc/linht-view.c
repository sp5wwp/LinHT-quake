/*
 * linht-view: laptop-side client for the LinHT Quake setup.
 *  - shows the LinHT UVC gadget stream (YUYV) from /dev/videoN
 *  - captures keyboard/mouse and sends them to ioquake3 on the LinHT (UDP)
 *
 * usage: linht-view [-d /dev/videoN | -n addr] [-t target-addr] [-p port] [-s scale]
 *   -n: the pictures over TCP from linht-video on the LinHT, not from the webcam
 *   -t default: 10.17.17.17, the LinHT on its USB network
 *
 * Click into the window to grab the mouse; Right Ctrl releases it.
 * Esc and all other keys go to the game while the window has focus.
 *
 * Upscaling (OpenGL, on the PC's GPU), -F 0..3 or F9 to cycle at runtime:
 *   0 nearest, 1 bilinear, 2 Lanczos-2 (anti-ringing), 3 Lanczos-2 + CAS
 *   (AMD FidelityFX contrast adaptive sharpening). F10/F11: sharpness -/+.
 *   F9-F11 are not forwarded to the game.
 */
#define _GNU_SOURCE
#include <SDL.h>
#include <SDL_opengl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include <linux/videodev2.h>

#include "../linht/linht_input.h"

#define NBUF 4

static int vfd = -1, W, H;
static struct { void *p; size_t len; } vb[NBUF];
static int nvb;

static int sock = -1;
static struct sockaddr_storage dst;
static socklen_t dstlen;

/* ---- V4L2 capture ---- */

static int find_linht_cam(char *out, size_t n)
{
	DIR *d = opendir("/dev");
	struct dirent *e;
	if (!d) return -1;
	while ((e = readdir(d))) {
		char p[280];
		struct v4l2_capability cap;
		int f;
		if (strncmp(e->d_name, "video", 5)) continue;
		snprintf(p, sizeof(p), "/dev/%s", e->d_name);
		if ((f = open(p, O_RDWR | O_NONBLOCK)) < 0) continue;
		if (!ioctl(f, VIDIOC_QUERYCAP, &cap) && strstr((char *)cap.card, "LinHT") &&
		    (cap.device_caps & V4L2_CAP_VIDEO_CAPTURE)) {
			close(f); closedir(d); snprintf(out, n, "%s", p); return 0;
		}
		close(f);
	}
	closedir(d);
	return -1;
}

static int cam_open(const char *dev)
{
	struct v4l2_format f = {0};
	struct v4l2_requestbuffers rb = {0};
	int i, type = V4L2_BUF_TYPE_VIDEO_CAPTURE;

	if ((vfd = open(dev, O_RDWR | O_NONBLOCK)) < 0) { perror(dev); return -1; }
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	if (ioctl(vfd, VIDIOC_G_FMT, &f) < 0) { perror("G_FMT"); return -1; }
	f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
	if (ioctl(vfd, VIDIOC_S_FMT, &f) < 0) { perror("S_FMT"); return -1; }
	W = f.fmt.pix.width; H = f.fmt.pix.height;

	rb.count = NBUF; rb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(vfd, VIDIOC_REQBUFS, &rb) < 0) { perror("REQBUFS"); return -1; }
	nvb = rb.count;
	for (i = 0; i < nvb; i++) {
		struct v4l2_buffer b = {0};
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP; b.index = i;
		if (ioctl(vfd, VIDIOC_QUERYBUF, &b) < 0) { perror("QUERYBUF"); return -1; }
		vb[i].len = b.length;
		vb[i].p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, vfd, b.m.offset);
		if (vb[i].p == MAP_FAILED) { perror("mmap"); return -1; }
		if (ioctl(vfd, VIDIOC_QBUF, &b) < 0) { perror("QBUF"); return -1; }
	}
	if (ioctl(vfd, VIDIOC_STREAMON, &type) < 0) { perror("STREAMON"); return -1; }
	fprintf(stderr, "linht-view: %s %dx%d YUYV\n", dev, W, H);
	return 0;
}

static uint8_t *rgba;	/* W*H*4, newest frame converted from YUYV */

static inline uint8_t clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* BT.601 limited range YUYV -> RGBA (matches the LinHT-side conversion) */
static void yuyv_to_rgba(const uint8_t *s, uint8_t *d, int n)
{
	for (int i = 0; i < n; i += 2, s += 4, d += 8) {
		int u = s[1] - 128, v = s[3] - 128;
		int rv = 409 * v, guv = -100 * u - 208 * v, bu = 516 * u;
		for (int k = 0; k < 2; k++) {
			int y = 298 * (s[k * 2] - 16) + 128;
			d[k * 4 + 0] = clamp8((y + rv) >> 8);
			d[k * 4 + 1] = clamp8((y + guv) >> 8);
			d[k * 4 + 2] = clamp8((y + bu) >> 8);
			d[k * 4 + 3] = 255;
		}
	}
}

/* ---- video over TCP (linht-video) ---- */

static int over_net;
static uint8_t *nbuf;
static size_t nfill;

static int vnet_open(const char *host)
{
	struct addrinfo hints = {0}, *ai;
	uint32_t h[3];
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, "27962", &hints, &ai)) { fprintf(stderr, "linht-view: %s?\n", host); return -1; }
	vfd = socket(ai->ai_family, SOCK_STREAM, 0);
	if (vfd < 0 || connect(vfd, ai->ai_addr, ai->ai_addrlen) < 0) { perror("linht-video on the LinHT"); return -1; }
	freeaddrinfo(ai);
	/* the first header has the size, the frame after it follows below */
	if (recv(vfd, h, sizeof(h), MSG_WAITALL) != sizeof(h) || memcmp(h, "QVID", 4) || h[1] < 16 || h[1] > 1024 ||
	    h[2] < 16 || h[2] > 768) { fprintf(stderr, "linht-view: no picture from %s\n", host); return -1; }
	W = h[1]; H = h[2];
	if (!(nbuf = malloc(12 + (size_t)W * H * 2))) return -1;
	memcpy(nbuf, h, 12); nfill = 12;
	over_net = 1;
	fprintf(stderr, "linht-view: %s %dx%d YUYV over the network\n", host, W, H);
	return 0;
}

static int vnet_poll(void)
{
	size_t all = 12 + (size_t)W * H * 2;
	int got = 0;
	for (;;) {
		ssize_t r = recv(vfd, nbuf + nfill, all - nfill, MSG_DONTWAIT);
		if (r < 0) return got;
		if (r == 0) { fprintf(stderr, "linht-view: the LinHT closed the video\n"); return -1; }
		nfill += (size_t)r;
		if (nfill < all) continue;
		if (memcmp(nbuf, "QVID", 4)) { fprintf(stderr, "linht-view: bad video data\n"); return -1; }
		yuyv_to_rgba(nbuf + 12, rgba, W * H);
		nfill = 0; got = 1;
	}
}

/* newest frame wins: drain the queue, convert the last one */
static int cam_poll(void)
{
	if (over_net) return vnet_poll();
	struct v4l2_buffer b, last;
	int got = 0;
	for (;;) {
		memset(&b, 0, sizeof(b));
		b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_MMAP;
		if (ioctl(vfd, VIDIOC_DQBUF, &b) < 0) break;
		if (got) ioctl(vfd, VIDIOC_QBUF, &last);
		last = b; got = 1;
	}
	if (!got) return 0;
	yuyv_to_rgba(vb[last.index].p, rgba, W * H);
	ioctl(vfd, VIDIOC_QBUF, &last);
	return 1;
}

/* ---- OpenGL upscaler ---- */

/* GL 1.1 entry points have no PFN typedefs in glext.h */
typedef void (APIENTRY *PFNGLGENTEXTURESPROC)(GLsizei, GLuint *);
typedef void (APIENTRY *PFNGLBINDTEXTUREPROC)(GLenum, GLuint);
typedef void (APIENTRY *PFNGLTEXIMAGE2DPROC)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *);
typedef void (APIENTRY *PFNGLTEXSUBIMAGE2DPROC)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *);
typedef void (APIENTRY *PFNGLTEXPARAMETERIPROC)(GLenum, GLenum, GLint);
typedef void (APIENTRY *PFNGLVIEWPORTPROC)(GLint, GLint, GLsizei, GLsizei);
typedef void (APIENTRY *PFNGLCLEARCOLORPROC)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (APIENTRY *PFNGLCLEARPROC)(GLbitfield);
typedef void (APIENTRY *PFNGLDRAWARRAYSPROC)(GLenum, GLint, GLsizei);
typedef void (APIENTRY *PFNGLPIXELSTOREIPROC)(GLenum, GLint);
typedef const GLubyte *(APIENTRY *PFNGLGETSTRINGPROC_LV)(GLenum);

#define GLF(t, n) static t p##n;
#define GL_FUNCS \
	GLF(PFNGLCREATESHADERPROC, CreateShader) GLF(PFNGLSHADERSOURCEPROC, ShaderSource) \
	GLF(PFNGLCOMPILESHADERPROC, CompileShader) GLF(PFNGLGETSHADERIVPROC, GetShaderiv) \
	GLF(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) GLF(PFNGLCREATEPROGRAMPROC, CreateProgram) \
	GLF(PFNGLATTACHSHADERPROC, AttachShader) GLF(PFNGLBINDATTRIBLOCATIONPROC, BindAttribLocation) \
	GLF(PFNGLLINKPROGRAMPROC, LinkProgram) GLF(PFNGLUSEPROGRAMPROC, UseProgram) \
	GLF(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) GLF(PFNGLUNIFORM1IPROC, Uniform1i) \
	GLF(PFNGLUNIFORM1FPROC, Uniform1f) GLF(PFNGLUNIFORM2FPROC, Uniform2f) \
	GLF(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
	GLF(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) \
	GLF(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) GLF(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
	GLF(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
	GLF(PFNGLGENTEXTURESPROC, GenTextures) GLF(PFNGLBINDTEXTUREPROC, BindTexture) \
	GLF(PFNGLTEXIMAGE2DPROC, TexImage2D) GLF(PFNGLTEXSUBIMAGE2DPROC, TexSubImage2D) \
	GLF(PFNGLTEXPARAMETERIPROC, TexParameteri) GLF(PFNGLVIEWPORTPROC, Viewport) \
	GLF(PFNGLCLEARCOLORPROC, ClearColor) GLF(PFNGLCLEARPROC, Clear) \
	GLF(PFNGLDRAWARRAYSPROC, DrawArrays) GLF(PFNGLPIXELSTOREIPROC, PixelStorei)
GL_FUNCS
#undef GLF

static const char *vs_src =
	"#version 120\n"
	"attribute vec2 a_pos; uniform float u_flip; varying vec2 uv;\n"
	"void main() { uv = vec2(a_pos.x * 0.5 + 0.5, a_pos.y * 0.5 * u_flip + 0.5);\n"
	"  gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

static const char *fs_plain =
	"#version 120\n"
	"uniform sampler2D tex; varying vec2 uv;\n"
	"void main() { gl_FragColor = vec4(texture2D(tex, uv).rgb, 1.0); }\n";

/* Lanczos-2, 4x4 taps, clamped to the 2x2 nearest source pixels (no ringing halos) */
static const char *fs_lanczos =
	"#version 120\n"
	"uniform sampler2D tex; uniform vec2 srcSize; varying vec2 uv;\n"
	"float L(float x) { x = abs(x); if (x < 1e-5) return 1.0; if (x >= 2.0) return 0.0;\n"
	"  float p = 3.14159265 * x; return 2.0 * sin(p) * sin(p * 0.5) / (p * p); }\n"
	"void main() {\n"
	"  vec2 p = uv * srcSize - 0.5; vec2 f = fract(p); vec2 base = (floor(p) + 0.5) / srcSize;\n"
	"  vec3 sum = vec3(0.0); float wsum = 0.0; vec3 mn = vec3(1.0); vec3 mx = vec3(0.0);\n"
	"  for (int j = -1; j <= 2; j++) for (int i = -1; i <= 2; i++) {\n"
	"    vec3 c = texture2D(tex, base + vec2(float(i), float(j)) / srcSize).rgb;\n"
	"    float w = L(float(i) - f.x) * L(float(j) - f.y);\n"
	"    sum += c * w; wsum += w;\n"
	"    if (i >= 0 && i <= 1 && j >= 0 && j <= 1) { mn = min(mn, c); mx = max(mx, c); }\n"
	"  }\n"
	"  gl_FragColor = vec4(clamp(sum / wsum, mn, mx), 1.0); }\n";

/* AMD FidelityFX CAS (non-scaling form), applied at output resolution */
static const char *fs_cas =
	"#version 120\n"
	"uniform sampler2D tex; uniform vec2 px; uniform float sharp; varying vec2 uv;\n"
	"vec3 T(float x, float y) { return texture2D(tex, uv + vec2(x, y) * px).rgb; }\n"
	"void main() {\n"
	"  vec3 a = T(-1.0,-1.0), b = T(0.0,-1.0), c = T(1.0,-1.0);\n"
	"  vec3 d = T(-1.0, 0.0), e = T(0.0, 0.0), f = T(1.0, 0.0);\n"
	"  vec3 g = T(-1.0, 1.0), h = T(0.0, 1.0), i = T(1.0, 1.0);\n"
	"  vec3 mn = min(min(min(d, e), min(f, b)), h); vec3 mn2 = min(min(min(mn, a), min(c, g)), i); mn += mn2;\n"
	"  vec3 mx = max(max(max(d, e), max(f, b)), h); vec3 mx2 = max(max(max(mx, a), max(c, g)), i); mx += mx2;\n"
	"  vec3 amp = sqrt(clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0));\n"
	"  vec3 w = amp * (-1.0 / mix(8.0, 5.0, sharp));\n"
	"  vec3 o = (b * w + d * w + f * w + h * w + e) / (1.0 + 4.0 * w);\n"
	"  gl_FragColor = vec4(clamp(o, 0.0, 1.0), 1.0); }\n";

static GLuint prog_plain, prog_lanczos, prog_cas, tex_src, tex_fbo, fbo;
static GLuint out_fbo;	/* 0 = window; test mode renders into an offscreen target */
static int test_w, test_h;
static int fbo_w, fbo_h;
static int filter_mode = 3;
static float sharpness = 0.5f;
static const char *filter_names[4] = { "nearest", "bilinear", "Lanczos", "Lanczos+CAS" };

static GLuint gl_prog(const char *fs)
{
	const char *src[2] = { vs_src, fs };
	GLuint p = pCreateProgram();
	for (int k = 0; k < 2; k++) {
		GLuint sh = pCreateShader(k ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
		GLint ok = 0;
		pShaderSource(sh, 1, &src[k], NULL);
		pCompileShader(sh);
		pGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
		if (!ok) { char log[1024]; pGetShaderInfoLog(sh, sizeof(log), NULL, log); fprintf(stderr, "shader: %s\n", log); return 0; }
		pAttachShader(p, sh);
	}
	pBindAttribLocation(p, 0, "a_pos");
	pLinkProgram(p);
	return p;
}

static int gl_init(void)
{
#define GLF(t, n) if (!(p##n = (t)SDL_GL_GetProcAddress("gl" #n))) { fprintf(stderr, "missing gl%s\n", #n); return -1; }
	GL_FUNCS
#undef GLF
	if (!(prog_plain = gl_prog(fs_plain)) || !(prog_lanczos = gl_prog(fs_lanczos)) || !(prog_cas = gl_prog(fs_cas)))
		return -1;
	pGenTextures(1, &tex_src);
	pBindTexture(GL_TEXTURE_2D, tex_src);
	pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	pGenTextures(1, &tex_fbo);
	pGenFramebuffers(1, &fbo);
	return 0;
}

static void gl_quad(GLuint prog, float flip)
{
	static const float q[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
	pUseProgram(prog);
	pUniform1i(pGetUniformLocation(prog, "tex"), 0);
	pUniform1f(pGetUniformLocation(prog, "u_flip"), flip);
	pEnableVertexAttribArray(0);
	pVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, q);
	pDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

static void gl_draw(SDL_Window *win, int new_frame)
{
	int ww, wh, vw, vh, vx, vy;
	if (new_frame) {
		pBindTexture(GL_TEXTURE_2D, tex_src);
		pPixelStorei(GL_UNPACK_ALIGNMENT, 4);
		pTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	}
	/* letterbox to the source aspect ratio */
	if (out_fbo) { ww = test_w; wh = test_h; }
	else SDL_GL_GetDrawableSize(win, &ww, &wh);
	if ((long)ww * H > (long)wh * W) { vh = wh; vw = wh * W / H; } else { vw = ww; vh = ww * H / W; }
	vx = (ww - vw) / 2; vy = (wh - vh) / 2;

	pBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
	pViewport(0, 0, ww, wh);
	pClearColor(0, 0, 0, 1);
	pClear(GL_COLOR_BUFFER_BIT);

	pBindTexture(GL_TEXTURE_2D, tex_src);
	pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter_mode == 1 ? GL_LINEAR : GL_NEAREST);
	pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter_mode == 1 ? GL_LINEAR : GL_NEAREST);

	if (filter_mode <= 1) {
		pViewport(vx, vy, vw, vh);
		gl_quad(prog_plain, -1.0f);
	} else if (filter_mode == 2) {
		pViewport(vx, vy, vw, vh);
		pUseProgram(prog_lanczos);
		pUniform2f(pGetUniformLocation(prog_lanczos, "srcSize"), (float)W, (float)H);
		gl_quad(prog_lanczos, -1.0f);
	} else {
		/* pass 1: Lanczos into an output-sized texture, pass 2: CAS to the window */
		if (fbo_w != vw || fbo_h != vh) {
			pBindTexture(GL_TEXTURE_2D, tex_fbo);
			pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, vw, vh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
			pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			pTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			pBindFramebuffer(GL_FRAMEBUFFER, fbo);
			pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_fbo, 0);
			fbo_w = vw; fbo_h = vh;
			pBindTexture(GL_TEXTURE_2D, tex_src);
		}
		pBindFramebuffer(GL_FRAMEBUFFER, fbo);
		pViewport(0, 0, vw, vh);
		pUseProgram(prog_lanczos);
		pUniform2f(pGetUniformLocation(prog_lanczos, "srcSize"), (float)W, (float)H);
		gl_quad(prog_lanczos, -1.0f);

		pBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
		pViewport(vx, vy, vw, vh);
		pBindTexture(GL_TEXTURE_2D, tex_fbo);
		pUseProgram(prog_cas);
		pUniform2f(pGetUniformLocation(prog_cas, "px"), 1.0f / vw, 1.0f / vh);
		pUniform1f(pGetUniformLocation(prog_cas, "sharp"), sharpness);
		gl_quad(prog_cas, 1.0f);
	}
	if (!out_fbo)
		SDL_GL_SwapWindow(win);
}

typedef void (APIENTRY *PFNGLREADPIXELSPROC_LV)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *);

/* -T in.rgba -O out.rgba: run one frame through the current filter offscreen (self-test) */
static int self_test(SDL_Window *win, const char *in, const char *out, int scale)
{
	FILE *f = fopen(in, "rb");
	GLuint t;
	uint8_t *buf;
	if (!f || fread(rgba, 4, (size_t)W * H, f) != (size_t)W * H) { fprintf(stderr, "cannot read %s\n", in); return 1; }
	fclose(f);
	test_w = W * scale; test_h = H * scale;
	pGenTextures(1, &t);
	pBindTexture(GL_TEXTURE_2D, t);
	pTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, test_w, test_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	pGenFramebuffers(1, &out_fbo);
	pBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
	pFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
	gl_draw(win, 1);
	buf = malloc((size_t)test_w * test_h * 4);
	pBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
	((PFNGLREADPIXELSPROC_LV)SDL_GL_GetProcAddress("glReadPixels"))(0, 0, test_w, test_h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
	f = fopen(out, "wb");
	for (int y = test_h - 1; y >= 0; y--)	/* GL bottom-up -> file top-down */
		fwrite(buf + (size_t)y * test_w * 4, 4, test_w, f);
	fclose(f);
	fprintf(stderr, "wrote %s (%dx%d, %s)\n", out, test_w, test_h, filter_names[filter_mode]);
	return 0;
}

/* ---- input forwarding ---- */

static int default_target(char *out, size_t n)
{
	/* the fixed address of the LinHT on its USB network, with g_ether and with
	 * the NCM gadget of newer images. ioquake3 listens on IPv6 with IPv4 mapped */
	snprintf(out, n, "10.17.17.17");
	return 0;
}

static int net_open(const char *host, const char *port)
{
	struct addrinfo hints = {0}, *ai;
	int r;
	hints.ai_socktype = SOCK_DGRAM;
	if ((r = getaddrinfo(host, port, &hints, &ai))) {
		fprintf(stderr, "linht-view: %s: %s\n", host, gai_strerror(r)); return -1;
	}
	sock = socket(ai->ai_family, SOCK_DGRAM, 0);
	memcpy(&dst, ai->ai_addr, ai->ai_addrlen); dstlen = ai->ai_addrlen;
	freeaddrinfo(ai);
	fprintf(stderr, "linht-view: input -> [%s]:%s\n", host, port);
	return sock < 0 ? -1 : 0;
}

static void send_ev(int type, int down, int a, int b, unsigned mod)
{
	linht_input_t m = { LINHT_INPUT_MAGIC, (uint8_t)type, (uint8_t)down, 0, a, b, mod };
	sendto(sock, &m, sizeof(m), 0, (struct sockaddr *)&dst, dstlen);
}

int main(int argc, char **argv)
{
	char dev[280] = "", target[128] = "", port[16], vhost[128] = "";
	int o, scale = 3, grabbed = 0, quit = 0;
	SDL_Window *win; SDL_GLContext glc;
	char title[160];

	snprintf(port, sizeof(port), "%d", LINHT_INPUT_PORT);
	char test_in[256] = "", test_out[256] = "";
	while ((o = getopt(argc, argv, "d:n:t:p:s:F:T:O:")) != -1)
		switch (o) {
		case 'd': snprintf(dev, sizeof(dev), "%s", optarg); break;
		case 'n': snprintf(vhost, sizeof(vhost), "%s", optarg); break;
		case 't': snprintf(target, sizeof(target), "%s", optarg); break;
		case 'p': snprintf(port, sizeof(port), "%s", optarg); break;
		case 's': scale = atoi(optarg); break;
		case 'F': filter_mode = atoi(optarg) & 3; break;
		case 'T': snprintf(test_in, sizeof(test_in), "%s", optarg); W = 320; H = 240; break;
		case 'O': snprintf(test_out, sizeof(test_out), "%s", optarg); break;
		default: fprintf(stderr, "usage: %s [-d /dev/videoN | -n addr] [-t addr] [-p port] [-s scale] [-F 0..3 filter]\n", argv[0]); return 2;
		}
	if (!test_in[0]) {
		if (!vhost[0] && !dev[0] && find_linht_cam(dev, sizeof(dev)) < 0) { fprintf(stderr, "LinHT camera not found (use -d)\n"); return 1; }
		if (!target[0] && default_target(target, sizeof(target)) < 0) { fprintf(stderr, "LinHT link not found (use -t)\n"); return 1; }
		if ((vhost[0] ? vnet_open(vhost) : cam_open(dev)) < 0 || net_open(target, port) < 0) return 1;
	}

	if (SDL_Init(SDL_INIT_VIDEO) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
	win = SDL_CreateWindow("LinHT Q3", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
	                       W * scale, H * scale, SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI |
	                       (test_in[0] ? SDL_WINDOW_HIDDEN : 0));
	if (!win || !(glc = SDL_GL_CreateContext(win))) { fprintf(stderr, "GL: %s\n", SDL_GetError()); return 1; }
	SDL_GL_SetSwapInterval(0);	/* no vsync wait: show each frame as soon as it arrives */
	rgba = calloc((size_t)W * H, 4);
	if (gl_init() < 0) return 1;
	if (test_in[0])
		return self_test(win, test_in, test_out[0] ? test_out : "/dev/null", scale);
	fprintf(stderr, "linht-view: GL %s, filter %s (F9 cycles, F10/F11 sharpness)\n",
	        (const char *)((PFNGLGETSTRINGPROC_LV)SDL_GL_GetProcAddress("glGetString"))(GL_RENDERER),
	        filter_names[filter_mode]);
	SDL_StartTextInput();

	while (!quit) {
		SDL_Event e;
		struct pollfd p = { .fd = vfd, .events = POLLIN };
		poll(&p, 1, 2);
		while (SDL_PollEvent(&e)) {
			switch (e.type) {
			case SDL_QUIT: quit = 1; break;
			case SDL_MOUSEBUTTONDOWN:
				if (!grabbed) { SDL_SetRelativeMouseMode(SDL_TRUE); grabbed = 1; break; }
				send_ev(LI_MBUTTON, 1, e.button.button, 0, 0); break;
			case SDL_MOUSEBUTTONUP:
				if (grabbed) send_ev(LI_MBUTTON, 0, e.button.button, 0, 0);
				break;
			case SDL_MOUSEMOTION:
				if (grabbed) send_ev(LI_MOTION, 0, e.motion.xrel, e.motion.yrel, 0);
				break;
			case SDL_MOUSEWHEEL:
				if (grabbed) send_ev(LI_WHEEL, 0, 0, e.wheel.y, 0);
				break;
			case SDL_KEYDOWN:
			case SDL_KEYUP:
				if (e.key.keysym.scancode == SDL_SCANCODE_RCTRL) {
					if (e.type == SDL_KEYDOWN && grabbed) {
						SDL_SetRelativeMouseMode(SDL_FALSE); grabbed = 0;
						send_ev(LI_RELEASE_ALL, 0, 0, 0, 0);
					}
					break;
				}
				if (e.key.keysym.scancode == SDL_SCANCODE_F9 || e.key.keysym.scancode == SDL_SCANCODE_F10 ||
				    e.key.keysym.scancode == SDL_SCANCODE_F11) {
					if (e.type == SDL_KEYDOWN) {
						if (e.key.keysym.scancode == SDL_SCANCODE_F9) filter_mode = (filter_mode + 1) & 3;
						else if (e.key.keysym.scancode == SDL_SCANCODE_F10) sharpness = sharpness > 0.05f ? sharpness - 0.1f : 0.0f;
						else sharpness = sharpness < 0.95f ? sharpness + 0.1f : 1.0f;
						gl_draw(win, 0);
					}
					break;	/* viewer keys, not forwarded */
				}
				if (e.key.repeat) break;	/* the engine does its own repeat */
				send_ev(LI_KEY, e.type == SDL_KEYDOWN, e.key.keysym.scancode, e.key.keysym.sym, e.key.keysym.mod);
				break;
			case SDL_TEXTINPUT: {
				/* decode UTF-8 to code points */
				const unsigned char *c = (const unsigned char *)e.text.text;
				while (*c) {
					int cp = *c, n = 0;
					if (cp >= 0xF0) { cp &= 0x07; n = 3; } else if (cp >= 0xE0) { cp &= 0x0F; n = 2; }
					else if (cp >= 0xC0) { cp &= 0x1F; n = 1; }
					c++;
					while (n-- && (*c & 0xC0) == 0x80) cp = (cp << 6) | (*c++ & 0x3F);
					send_ev(LI_CHAR, 0, cp, 0, 0);
				}
				break; }
			case SDL_WINDOWEVENT:
				if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_EXPOSED)
					gl_draw(win, 0);
				if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
					if (grabbed) { SDL_SetRelativeMouseMode(SDL_FALSE); grabbed = 0; }
					send_ev(LI_RELEASE_ALL, 0, 0, 0, 0);
				}
				break;
			}
		}
		int fresh = cam_poll();
		if (fresh < 0) break;
		if (fresh)
			gl_draw(win, 1);
		snprintf(title, sizeof(title), "LinHT Q3 - %s%s%.1f [F9/F10/F11] - %s", filter_names[filter_mode],
		         filter_mode == 3 ? " sharp " : " ", filter_mode == 3 ? sharpness : 0.0f,
		         grabbed ? "mouse grabbed (Right Ctrl releases)" : "click to grab mouse");
		SDL_SetWindowTitle(win, title);
	}
	send_ev(LI_RELEASE_ALL, 0, 0, 0, 0);
	SDL_Quit();
	return 0;
}
