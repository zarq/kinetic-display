/*
 * zandtafel: the kinetic sand table of ../index.html, in C,
 * full screen on the frame through DRM/KMS: two dumb buffers and page flips,
 * raw ioctls, no libraries beyond libc and libm.
 *
 * The page's script has three parts written to move to C one to one, and they
 * are here in the same order and with the same names: the generator (the
 * ball's path), the sand (a height map, one byte per pixel) and the light
 * (height to colour, only for the area that changed). The generator draws
 * from the same xorshift32 sequence, so --seed 7 makes the patterns that
 * index.html#zaad-7 makes.
 *
 *   zandtafel [--seed N] [--speed PX_PER_S] [--bak rond|vol]
 *             [--kind gemengd|golven|lussen] [--light warm|moon|amber]
 *   zandtafel --dump FILE.ppm [--scenes N] [--ball] [same options]
 *
 * --dump draws N whole patterns without a screen and writes the picture (and
 * FILE.ppm.h, the raw height map): the check against the browser on any
 * machine. On the frame it runs until SIGTERM/SIGINT, or until a key is
 * pressed on a keyboard (any input device with an Esc key); closing the DRM
 * device hands the screen back to the console.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __linux__
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
/* the kernel's DRM uapi headers; on Alpine libdrm-dev ships them (-I/usr/include/libdrm) */
#include <drm.h>
#include <drm_mode.h>
#include <linux/input.h>
#endif

/* which commit of kinetic-display this is: git describe, from the Makefile */
#ifndef ZT_VERSION
#define ZT_VERSION "unknown"
#endif

/* ---------- sizes (all in simulation pixels) ---------- */
#define W 1024
#define HT 768
#define CX (W / 2)
#define CY (HT / 2)
#define H0 128                 /* height of untouched sand */
/*
 * Ball and groove, as the page has them at size 1. --size (and + and - on the
 * keyboard) scales all of them together, depths too, so a groove keeps its
 * shape and shading, only bigger. 1 draws what the page draws; on the frame's
 * 10" panel 2 looked best.
 */
static double size = 2;
#define SIZE_LO 0.7
#define SIZE_HI 2.0
static double GROOVE_DEPTH;          /* how far the ball sinks below the surface: 58 */
static double RIDGE_HEIGHT;          /* how high the pushed-up sand gets: 30 */
static double R_CREST;               /* groove centre to crest: 3.9 */
static double R_OUT;                 /* outside of the crest: 6.5 */
static double R_ZERO;                /* R_CREST * sqrt(GROOVE_DEPTH / (GROOVE_DEPTH + RIDGE_HEIGHT)) */
static int S;                        /* half side of the stamp, ceil(R_OUT): 7 */
static double PITCH_PX;              /* distance between two windings: 8.3 */
static double BALL_R;                /* the ball's radius: 6.4 */
static int BALL_BOX;                 /* half side of the area ball and shadow touch: 12 */
static const double TAU = 6.283185307179586;

enum { BAK_ROND, BAK_VOL };
static const char *const BAK_NAMES[] = { "rond", "vol" };
static int bak = BAK_ROND;
static double RT, RP, HX, HY, PITCH_B;

/* JavaScript's Math.round: halves go up */
static double jsround(double v) { return floor(v + 0.5); }

/* ---------- 2. sand ---------- */
static uint8_t H[W * HT];

#define Q 8
#define LUT_MAX 1600           /* ceil((R_OUT + 1)^2 * Q) + 1 at SIZE_HI */
static int lut_n;              /* the part in use: 451 at size 1 */
static uint8_t CARVE[LUT_MAX];  /* 255 = no digging here */
static uint8_t RIDGE[LUT_MAX];  /* 0 = no crest here */
static double R_OUT2;

static void sand_init(void)
{
	GROOVE_DEPTH = 58 * size;
	RIDGE_HEIGHT = 30 * size;
	R_CREST = 3.9 * size;
	R_OUT = 6.5 * size;
	PITCH_PX = 8.3 * size;
	BALL_R = 6.4 * size;
	BALL_BOX = (int)ceil(12 * size);
	S = (int)ceil(R_OUT);
	lut_n = (int)ceil((R_OUT + 1) * (R_OUT + 1) * Q) + 1;
	R_ZERO = R_CREST * sqrt(GROOVE_DEPTH / (GROOVE_DEPTH + RIDGE_HEIGHT));
	R_OUT2 = R_OUT * R_OUT;
	for (int q = 0; q < lut_n; q++) {
		double d = sqrt((q + 0.5) / Q), r = d / R_CREST;
		CARVE[q] = 255;
		RIDGE[q] = 0;
		if (d < R_ZERO) {
			CARVE[q] = (uint8_t)jsround(H0 - GROOVE_DEPTH + (GROOVE_DEPTH + RIDGE_HEIGHT) * (r * r));
		} else if (d < R_CREST) {
			RIDGE[q] = (uint8_t)jsround(H0 - GROOVE_DEPTH + (GROOVE_DEPTH + RIDGE_HEIGHT) * (r * r));
		} else if (d < R_OUT) {
			double t = 1 - (d - R_CREST) / (R_OUT - R_CREST);
			RIDGE[q] = (uint8_t)jsround(H0 + RIDGE_HEIGHT * t * t);
		}
	}
}

/* area changed since the last relight */
static int dx0 = W, dy0 = HT, dx1 = -1, dy1 = -1;

/*
 * The ball at (x, y), moving in direction (ux, uy). Inside the groove: dig
 * (min). Beside and ahead of it: push sand up (max). Nothing is pushed up
 * behind the ball, or it would fill its own groove.
 */
static void stamp(double x, double y, double ux, double uy)
{
	int cx = (int)jsround(x), cy = (int)jsround(y);
	int x0 = cx - S, x1 = cx + S, y0 = cy - S, y1 = cy + S;
	for (int py = y0; py <= y1; py++) {
		double dy = py - y;
		int row = py * W;
		for (int px = x0; px <= x1; px++) {
			double dx = px - x;
			double d2 = dx * dx + dy * dy;
			if (d2 >= R_OUT2)
				continue;
			int q = (int)(d2 * Q), i = row + px;
			uint8_t c = CARVE[q];
			if (c != 255) {
				if (H[i] > c)
					H[i] = c;
			} else {
				uint8_t r = RIDGE[q];
				if (H[i] < r && (dx * ux + dy * uy > 0 || fabs(dx * uy - dy * ux) >= R_ZERO))
					H[i] = r;
			}
		}
	}
	if (x0 < dx0) dx0 = x0;
	if (y0 < dy0) dy0 = y0;
	if (x1 > dx1) dx1 = x1;
	if (y1 > dy1) dy1 = y1;
}

/* ---------- 3. light ---------- */
/* XRGB8888, the screen's format (the page's ABGR, byte-swapped) */
static uint32_t img[W * HT];
static uint32_t PAL[256];
static int16_t spanL[HT], spanR[HT];   /* per row, where there is sand */
#define BG 0x000f1216u     /* the screen outside the bowl */
#define RIM 0x002e2318u    /* the rim of the round bowl */

static double theta, b, bx, by, ux = 1, uy, travelled;
static int sceneNo;

/* Picks the bowl, smooths the sand and puts the ball in the middle. */
static void setBak(int name)
{
	bak = name;
	for (int i = 0; i < W * HT; i++)
		img[i] = BG;
	if (bak == BAK_ROND) {
		RT = CY - 8;
		RP = RT - R_OUT - 2;
		for (int y = 0; y < HT; y++) {
			double dy = y - CY + 0.5, w2 = RT * RT - dy * dy;
			if (w2 <= 0) {
				spanL[y] = 1;
				spanR[y] = 0;
				continue;
			}
			double w = sqrt(w2);
			spanL[y] = (int16_t)ceil(CX - w);
			spanR[y] = (int16_t)floor(CX + w - 1);
			double o2 = (RT + 6) * (RT + 6) - dy * dy, o = o2 > 0 ? sqrt(o2) : 0;
			for (int x = (int)ceil(CX - o); x <= CX + o - 1; x++)
				img[y * W + x] = RIM;
		}
	} else {
		HX = CX - R_OUT - 3;
		HY = CY - R_OUT - 3;
		RP = hypot(HX, HY);
		RT = RP;
		for (int y = 0; y < HT; y++) {
			int inside = y >= 1 && y <= HT - 2;
			spanL[y] = 1;
			spanR[y] = inside ? W - 2 : 0;
		}
	}
	PITCH_B = PITCH_PX / RP;
	memset(H, H0, sizeof H);
	theta = 0;
	b = 0;
	bx = CX;
	by = CY;
	ux = 1;
	uy = 0;
	sceneNo = 0;
	dx0 = 0;
	dy0 = 0;
	dx1 = W - 1;
	dy1 = HT - 1;
}

static const char *const LIGHT_NAMES[] = { "warm", "moon", "amber" };
static const double LIGHTS[3][3][3] = {
	{ { 46, 36, 28 }, { 203, 183, 150 }, { 255, 247, 226 } },
	{ { 22, 29, 40 }, { 150, 168, 188 }, { 240, 247, 255 } },
	{ { 40, 18, 6 }, { 206, 134, 52 }, { 255, 232, 170 } },
};

static void setLight(int l)
{
	const double (*L)[3] = LIGHTS[l];
	for (int s = 0; s < 256; s++) {
		const double *a = s < 128 ? L[0] : L[1];
		const double *e = s < 128 ? L[1] : L[2];
		double t = s < 128 ? s / 128.0 : (s - 128) / 127.0;
		int r = (int)(a[0] + (e[0] - a[0]) * t);
		int g = (int)(a[1] + (e[1] - a[1]) * t);
		int bl = (int)(a[2] + (e[2] - a[2]) * t);
		PAL[s] = (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)bl;
	}
	dx0 = 0;
	dy0 = 0;
	dx1 = W - 1;
	dy1 = HT - 1;
}

/*
 * Colour = slope towards the light + a little height + grain. The light comes
 * from the top left, with a share from the rim (the LED ring).
 * Returns the area it redrew in *r (x0, y0, x1, y1), or 0 if nothing changed.
 */
static const double LIGHT_X = -0.55, LIGHT_Y = -0.70, EDGE = 0.55, SLOPE = 1.15, LIFT = 0.55;
static int relight(int r[4])
{
	if (dx1 < dx0)
		return 0;
	const double lift = LIFT / size;   /* bigger grooves are deeper too: the same shade at the bottom */
	int x0 = dx0 - 1 > 1 ? dx0 - 1 : 1, x1 = dx1 + 1 < W - 2 ? dx1 + 1 : W - 2;
	int y0 = dy0 - 1 > 1 ? dy0 - 1 : 1, y1 = dy1 + 1 < HT - 2 ? dy1 + 1 : HT - 2;
	for (int y = y0; y <= y1; y++) {
		int a = x0 > spanL[y] ? x0 : spanL[y], e = x1 < spanR[y] ? x1 : spanR[y];
		double ly = (LIGHT_Y + EDGE * (y - CY) / RT) * SLOPE;
		for (int x = a, i = y * W + a; x <= e; x++, i++) {
			double lx = (LIGHT_X + EDGE * (x - CX) / RT) * SLOPE;
			int gx = H[i + 1] - H[i - 1], gy = H[i + W] - H[i - W];
			uint32_t n = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;  /* grain without memory */
			n = (n ^ (n >> 13)) * 1274126177u;
			double s = 128 + (H[i] - H0) * lift - gx * lx - gy * ly + (double)((n >> 24) & 15) - 7;
			img[i] = PAL[s < 0 ? 0 : s > 255 ? 255 : (int)s];
		}
	}
	r[0] = x0;
	r[1] = y0;
	r[2] = x1;
	r[3] = y1;
	dx0 = W;
	dy0 = HT;
	dx1 = -1;
	dy1 = -1;
	return 1;
}

/* ---------- 1. generator ---------- */
/* xorshift32: four bytes of state, repeats after 2^32 - 1 draws */
static uint32_t rng = 1;
static double rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng / 4294967296.0;
}
#define PICK(...) pick((const double[]){ __VA_ARGS__ }, sizeof((const double[]){ __VA_ARGS__ }) / sizeof(double))
static double pick(const double *list, size_t n) { return list[(int)(rnd() * n)]; }

enum { KIND_GEMENGD, KIND_GOLVEN, KIND_LUSSEN };
static const char *const KIND_NAMES[] = { "gemengd", "golven", "lussen" };
static int kind = KIND_GEMENGD;

/* parameters of the current pattern */
static struct {
	double q, n1, n2, m0, c, e, f, bEnd, mEnd, bTaper, eps1, eps2, tau, sigma, reach;
	double k1, k2, ph1, ph2, psi, dir, bdir, epsSum, ds;
	int shape;
} sc;

/*
 * Every pattern is a spiral from the middle to the rim or back, whose radius
 * waves:  rho = b * (1 - m * (1 - wave) / 2). The wave's peaks move out exactly
 * one groove per winding, its troughs less, so all the sand gets rewritten.
 * The draws are in the page's order: a different order is a different pattern.
 */
static void newScene(void)
{
	sceneNo++;
	int outward = b < 0.5;
	double q = rnd() < 0.2 ? 2 : 1;            /* 2 = lobes that alternate */
	int loops = kind == KIND_LUSSEN || (kind == KIND_GEMENGD && rnd() < 0.4);
	double base, n1, m0, tau = 0, sigma = 1;
	int shape;
	if (loops) {
		/* beside the wave on the radius, the ball also swings along the
		 * circle (tau); when that beats the forward motion it runs back a
		 * little and crosses its own track, like a spirograph */
		sigma = rnd() < 0.5 ? 1 : -1;      /* +1 = loop on the inside, -1 = at the tip */
		tau = 0.75 + rnd() * 0.6;
		double lam = 1.25 + rnd() * 1.5;   /* 1 = just no loop, higher = bigger loop */
		base = sigma > 0 ? PICK(2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12) : PICK(5, 6, 7, 8, 9, 10, 12);
		n1 = q == 2 ? base + 0.5 : base;
		shape = 0;
		double v = sigma > 0 ? lam / (n1 * tau / 2 + lam) : 2 * lam / (n1 * tau);
		m0 = v < 0.62 ? v : 0.62;
	} else {
		base = PICK(1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 8, 9, 10, 12);
		n1 = q == 2 ? base + 0.5 : base;
		shape = (int)(rnd() * 3);
		double r1 = rnd(), r2 = rnd();
		m0 = 0.14 + r1 * r2 * 0.5 + (n1 < 3 ? 0.1 : 0);
	}
	/* a second wave on top of the first */
	double c = 0, n2 = 0;
	if (rnd() < (loops ? 0.3 : 0.6)) {
		c = loops ? 0.08 + rnd() * 0.2 : 0.12 + rnd() * 0.33;
		n2 = PICK(1, 1, 2, base * 2, base * 3, base + 1, base - 1 > 1 ? base - 1 : 1);
		if (q == 2 && rnd() < 0.5)
			n2 += 0.5;
	}
	/* breathing: the wave's depth changes slowly with the radius */
	double f = 0.5 + rnd() * 2.5;
	double e = rnd() < 0.7 ? rnd() * (loops ? 0.5 : 0.9) : 0;
	/* the end at the rim: finished round, or the lobes running into the rim */
	double over = rnd() < 0.5 ? 0 : 0.06 + rnd() * (loops ? 0.4 : 0.22);
	double bEnd = 1 + over;
	double mEnd = 1 - 1 / bEnd;
	double bTaper = bEnd * (0.45 + rnd() * 0.35);
	/* twist per winding, bounded so the windings keep closing up */
	double reach = tau > 1 ? tau : 1;          /* largest swing per unit of depth */
	double budget = 0.7 * PITCH_B / q / (M_PI * m0 * bEnd * reach);
	int twisted = rnd() < 0.75;
	double eps1 = twisted ? (rnd() * 2 - 1) * budget : 0;
	double eps2 = c > 0 ? (rnd() * 2 - 1) * budget : 0;

	theta = fmod(theta, TAU);
	sc.q = q;
	sc.n1 = n1;
	sc.n2 = n2;
	sc.shape = shape;
	sc.m0 = m0;
	sc.c = c;
	sc.e = e;
	sc.f = f;
	sc.bEnd = bEnd;
	sc.mEnd = mEnd;
	sc.bTaper = bTaper;
	sc.eps1 = eps1;
	sc.eps2 = eps2;
	sc.tau = tau;
	sc.sigma = sigma;
	sc.reach = reach;
	sc.k1 = n1 + eps1;
	sc.k2 = n2 + eps2;
	sc.ph1 = rnd() * TAU;
	sc.ph2 = rnd() * TAU;
	sc.psi = rnd() * TAU;
	sc.dir = rnd() < 0.5 ? 1 : -1;            /* direction of turning */
	sc.bdir = outward ? 1 : -1;               /* outward or inward */
	sc.epsSum = fabs(eps1) * (1 - c) + fabs(eps2) * c;
	sc.ds = 0.02;                             /* angle step, adapts */
	b = outward ? 0 : bEnd;
	travelled = 0;
}

static double depth(double bb)
{
	double m = sc.m0 * (1 - sc.e * (0.5 + 0.5 * sin(TAU * sc.f * bb + sc.psi)));
	if (bb > sc.bTaper) {
		double t = (bb - sc.bTaper) / (sc.bEnd - sc.bTaper);
		if (t > 1)
			t = 1;
		t = t * t * (3 - 2 * t);
		m += ((m < sc.mEnd ? m : sc.mEnd) - m) * t;
	}
	return m;
}

/*
 * Where the ball is at angle th and spiral radius bb, in (ox, oy). In the
 * turning frame that is b * (gr, gt): gr along the radius, gt across it. The
 * length of (gr, gt) is never more than b, so the outermost point stays on b.
 * In a full-screen bowl b = 1 is the corner of the screen.
 */
static double ox = CX, oy = CY;
static void posAt(double th, double bb)
{
	double p = sc.k1 * th + sc.ph1;
	double m = depth(bb);
	double s;
	if (sc.shape == 0)
		s = sin(p);                             /* wave */
	else if (sc.shape == 1)
		s = 2 * fabs(sin(p * 0.5)) - 1;         /* flower: round peaks, sharp troughs */
	else
		s = 1 - 2 * fabs(sin(p * 0.5));         /* star: sharp peaks */
	double gt = sc.tau > 0 ? -sc.sigma * sc.tau * 0.5 * m * cos(p) : 0;
	if (sc.c > 0) {
		s = s * (1 - sc.c) + sc.c * sin(sc.k2 * th + sc.ph2);
		gt *= 1 - sc.c;
	}
	double gr = bb * (1 - m * (1 - s) * 0.5);
	gt *= bb;
	double co = cos(th), si = sin(th);
	double x = RP * (gr * co - gt * si), y = RP * (gr * si + gt * co);
	/* outside the bowl? then back along the same radius onto the rim */
	if (bak == BAK_ROND) {
		double r2 = gr * gr + gt * gt;
		if (r2 > 1) {
			double k = 1 / sqrt(r2);
			x *= k;
			y *= k;
		}
	} else {
		double fx = fabs(x) / HX, fy = fabs(y) / HY, k = fx > fy ? fx : fy;
		if (k > 1) {
			x /= k;
			y /= k;
		}
	}
	ox = CX + x;
	oy = CY + y;
}

/* One step: the ball moves about one pixel. Returns the distance travelled. */
static double step(void)
{
	/* how much b may grow per radian without leaving sand between windings */
	double m = depth(b);
	double dm = (depth(b + 0.004) - m) / 0.004;
	double room = PITCH_B / sc.q - b * m * M_PI * sc.epsSum * sc.reach;
	if (room < 0.25 * PITCH_B / sc.q)
		room = 0.25 * PITCH_B / sc.q;
	double grow = sc.tau > 0 ? 1 + b * fabs(dm) * sc.reach : 1 - m - b * dm;
	double dbdth = room / (grow > 1 ? grow : 1) / TAU;

	double ds = sc.ds, th2 = 0, b2 = 0, x2 = 0, y2 = 0, dist = 0;
	for (int k = 0; k < 12; k++) {
		th2 = theta + sc.dir * ds;
		b2 = b + sc.bdir * dbdth * ds;
		posAt(th2, b2);
		x2 = ox;
		y2 = oy;
		dist = hypot(x2 - bx, y2 - by);
		if (dist <= 1.5 || ds < 2e-5)
			break;
		ds *= 0.5;
	}
	double nds = dist > 0.02 ? ds / dist : ds * 2;
	sc.ds = nds > 2e-5 ? (nds < 0.1 ? nds : 0.1) : 2e-5;
	if (dist > 0.05) {
		ux = (x2 - bx) / dist;
		uy = (y2 - by) / dist;
	}
	theta = th2;
	b = b2;
	bx = x2;
	by = y2;
	stamp(bx, by, ux, uy);
	travelled += dist;
	if ((sc.bdir > 0 && b >= sc.bEnd) || (sc.bdir < 0 && b <= 0)) {
		b = sc.bdir > 0 ? sc.bEnd : 0;
		newScene();
	}
	return dist;
}

static void finishScene(void)
{
	int n = sceneNo;
	long guard = 3000000;
	while (sceneNo == n && guard-- > 0)
		step();
}

/* A new bowl of smoothed sand, with one pattern in it so it doesn't open empty. */
static void freshTable(int name)
{
	int r[4];
	setBak(name);
	newScene();
	finishScene();
	relight(r);
}

/* ---------- the ball ---------- */
/*
 * As the page draws it: 1.25 % of the width across (12.8 px at size 1), a
 * radial gradient lit from (34 %, 30 %) of its box, and a soft shadow 1.5 px
 * right and 2.5 px down. Drawn over the sand in the output only, never into img.
 */
static uint32_t blend(uint32_t under, double sa, double ba, double br, double bg, double bb_)
{
	double r = (under >> 16 & 255) * (1 - sa), g = (under >> 8 & 255) * (1 - sa), bl = (under & 255) * (1 - sa);
	r = r * (1 - ba) + br * ba;
	g = g * (1 - ba) + bg * ba;
	bl = bl * (1 - ba) + bb_ * ba;
	return (uint32_t)(r + 0.5) << 16 | (uint32_t)(g + 0.5) << 8 | (uint32_t)(bl + 0.5);
}

static void ball_colour(double t, double *r, double *g, double *bl)
{
	static const double st[4] = { 0, 0.22, 0.62, 1 };
	static const double col[4][3] = { { 255, 255, 255 }, { 0xc9, 0xce, 0xd6 }, { 0x6d, 0x73, 0x7d }, { 0x2b, 0x2f, 0x36 } };
	if (t >= 1) t = 1;
	int k = t < st[1] ? 0 : t < st[2] ? 1 : 2;
	double u = (t - st[k]) / (st[k + 1] - st[k]);
	*r = col[k][0] + (col[k + 1][0] - col[k][0]) * u;
	*g = col[k][1] + (col[k + 1][1] - col[k][1]) * u;
	*bl = col[k][2] + (col[k + 1][2] - col[k][2]) * u;
}

/* The ball centred on (x, y) in pixel-centre coordinates, over img, into out. */
static void draw_ball(uint32_t *out, int pitch, double x, double y)
{
	const double box = 2 * BALL_R, gcx = x - BALL_R + 0.34 * box, gcy = y - BALL_R + 0.30 * box;
	const double grad = hypot(box - 0.34 * box, box - 0.30 * box);
	/* the shadow: a disc of radius sr around (shx, shy), blurred over 3 px */
	const double shx = x + 1.5 * size, shy = y + 2.5 * size, sr = BALL_R + 1.5 * size, blur = 3 * size;
	/* squares instead of hypot, which is slow on the A33: 4.9 ms a ball at size 2 */
	const double sr2 = sr * sr, r2 = BALL_R * BALL_R, near2 = (BALL_R + 0.54) * (BALL_R + 0.54);
	int cx = (int)jsround(x), cy = (int)jsround(y);
	for (int py = cy - BALL_BOX; py <= cy + BALL_BOX; py++) {
		if (py < 0 || py >= HT) continue;
		for (int px = cx - BALL_BOX; px <= cx + BALL_BOX; px++) {
			if (px < 0 || px >= W) continue;
			double sa = 0, cov = 0, r = 0, g = 0, bl = 0;
			double ex = px - shx, ey = py - shy, e2 = ex * ex + ey * ey;
			if (e2 < sr2) {
				double a = (sr - sqrt(e2)) / blur;
				sa = 0.55 * (a > 1 ? 1 : a);
			}
			/* the ball, 4 x 4 samples per pixel; none can hit it from further than 0.54 px */
			double fx = px - x, fy = py - y;
			if (fx * fx + fy * fy <= near2)
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					double qx = px - 0.375 + 0.25 * sx, qy = py - 0.375 + 0.25 * sy;
					double dx = qx - x, dy = qy - y;
					if (dx * dx + dy * dy > r2) continue;
					double gx = qx - gcx, gy = qy - gcy, cr, cg, cb;
					ball_colour(sqrt(gx * gx + gy * gy) / grad, &cr, &cg, &cb);
					r += cr; g += cg; bl += cb; cov += 1;
				}
			if (sa == 0 && cov == 0) continue;
			double ba = cov / 16;
			if (cov > 0) { r /= cov; g /= cov; bl /= cov; }
			out[py * pitch + px] = blend(img[py * W + px], sa, ba, r, g, bl);
		}
	}
}

/* ---------- options ---------- */
static uint32_t seed0;
/* The defaults are what was chosen on the Pix-Star frame (2026-12-21): slow,
 * amber light, the biggest ball and grooves. The page's are 643 px/s, warm, 1. */
static double speed = 30;    /* px/s */
static int light = 2;        /* amber */
static __attribute__((unused)) int paused;
static __attribute__((unused)) const char *const LIGHT_SHOW[] = { "warm", "maan", "amber" };   /* as the page labels them */
#define SPEED_MIN 2.0        /* the page's slider: 2 to 60.000 px/s */
#define SPEED_MAX 60000.0

static int find_name(const char *const *names, int n, const char *v, const char *what)
{
	for (int i = 0; i < n; i++)
		if (!strcmp(names[i], v)) return i;
	fprintf(stderr, "zandtafel: unknown %s \"%s\"\n", what, v);
	exit(2);
}

static void start(void)
{
	rng = seed0 ? seed0 : 1;
	for (int i = 0; i < 8; i++)
		rnd();
	sand_init();
	setLight(light);
	freshTable(bak);
}

static int write_dump(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); return 1; }
	fprintf(f, "P6\n%d %d\n255\n", W, HT);
	for (int i = 0; i < W * HT; i++) {
		unsigned char p[3] = { img[i] >> 16 & 255, img[i] >> 8 & 255, img[i] & 255 };
		fwrite(p, 1, 3, f);
	}
	fclose(f);
	char hp[4096];
	snprintf(hp, sizeof hp, "%s.h", path);
	f = fopen(hp, "wb");
	if (!f) { perror(hp); return 1; }
	fwrite(H, 1, sizeof H, f);
	fclose(f);
	return 0;
}

/* ---------- on-screen text: a PSF2 console font (Terminus 16x32 on the frame) ---------- */
static struct {
	int w, h, bpr, n;
	uint8_t *g;                 /* n glyphs, h rows of bpr bytes each */
	uint32_t map[1024][2];      /* (code point, glyph), sorted by code point */
	int nmap;
} font;

static int cmp_map(const void *a, const void *b)
{
	uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
	return x < y ? -1 : x > y;
}

static int font_load(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) return -1;
	uint32_t hd[8];   /* PSF2 header, little-endian like every machine this runs on */
	if (fread(hd, 4, 8, f) != 8 || hd[0] != 0x864ab572u || hd[4] == 0 || hd[4] > 4096 ||
	    hd[6] > 64 || hd[7] > 32 || hd[5] != hd[6] * ((hd[7] + 7) / 8) || fseek(f, hd[2], SEEK_SET)) {
		fclose(f);
		return -1;
	}
	font.n = hd[4];
	font.h = hd[6];
	font.w = hd[7];
	font.bpr = (font.w + 7) / 8;
	font.g = malloc((size_t)font.n * hd[5]);
	if (!font.g || fread(font.g, hd[5], font.n, f) != (size_t)font.n) {
		free(font.g);
		font.g = NULL;
		fclose(f);
		return -1;
	}
	font.nmap = 0;
	if (hd[3] & 1) {
		/* the unicode table: per glyph its code points in UTF-8, 0xFE starts
		 * the multi-character sequences (skipped), 0xFF ends the glyph */
		int gi = 0, c, seq = 0, need = 0;
		uint32_t cp = 0;
		while (gi < font.n && (c = fgetc(f)) != EOF) {
			if (c == 0xFF) { gi++; seq = 0; need = 0; continue; }
			if (c == 0xFE) { seq = 1; continue; }
			if (seq) continue;
			if (need) { cp = cp << 6 | (c & 0x3F); if (--need) continue; }
			else if (c < 0x80) cp = c;
			else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; need = 1; continue; }
			else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; need = 2; continue; }
			else { cp = c & 0x07; need = 3; continue; }
			if (font.nmap < 1024) {
				font.map[font.nmap][0] = cp;
				font.map[font.nmap][1] = gi;
				font.nmap++;
			}
		}
		qsort(font.map, font.nmap, sizeof font.map[0], cmp_map);
	} else {
		for (int i = 0; i < font.n && i < 1024; i++) {
			font.map[i][0] = font.map[i][1] = i;
			font.nmap++;
		}
	}
	fclose(f);
	return 0;
}

static int font_glyph(uint32_t cp)
{
	int lo = 0, hi = font.nmap - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		if (font.map[m][0] == cp) return (int)font.map[m][1];
		if (font.map[m][0] < cp) lo = m + 1; else hi = m - 1;
	}
	return -1;
}

static uint32_t utf8_next(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	uint32_t cp = *p++;
	int need = cp < 0x80 ? 0 : cp < 0xE0 ? 1 : cp < 0xF0 ? 2 : 3;
	if (need) cp &= 0x3F >> need;
	while (need-- && (*p & 0xC0) == 0x80)
		cp = cp << 6 | (*p++ & 0x3F);
	*s = (const char *)p;
	return cp;
}

/*
 * One box of text, opaque: a dark panel with a thin edge. Opaque on purpose:
 * the frame loop repaints any part of it the sand or the ball drew over, and
 * painting a pixel twice must give the same pixel.
 */
#define OSD_LINES 16
#define OSD_COLS 60
#define OSD_PAD 14
#define OSD_GAP 4
static const uint32_t OSD_BG = 0x00161310u, OSD_EDGE = 0x004a4035u, OSD_FG = 0x00f2e8d5u;
static int16_t osd_g[OSD_LINES][OSD_COLS];   /* glyph per cell, -1 = none */
static int osd_nl, osd_nc;
static int osd_box[4] = { 0, 0, -1, -1 };    /* x0, y0, x1, y1 in img coordinates; x1 < 0: none */

/* Lays out text ('\n' between lines): centred on the screen, or low in the middle. */
static int osd_set(const char *text, int centred)
{
	if (!font.g) return -1;
	memset(osd_g, 0xff, sizeof osd_g);
	osd_nl = 1;
	osd_nc = 0;
	int col = 0;
	for (const char *s = text; *s;) {
		uint32_t cp = utf8_next(&s);
		if (cp == '\n') {
			if (osd_nl < OSD_LINES) osd_nl++;
			col = 0;
			continue;
		}
		if (col < OSD_COLS) {
			int g = font_glyph(cp);
			osd_g[osd_nl - 1][col++] = (int16_t)(g >= 0 ? g : font_glyph('?'));
		}
		if (col > osd_nc) osd_nc = col;
	}
	int bw = osd_nc * font.w + 2 * OSD_PAD, bh = osd_nl * font.h + (osd_nl - 1) * OSD_GAP + 2 * OSD_PAD;
	osd_box[0] = (W - bw) / 2;
	osd_box[1] = centred ? (HT - bh) / 2 : HT - 36 - bh;
	osd_box[2] = osd_box[0] + bw - 1;
	osd_box[3] = osd_box[1] + bh - 1;
	return 0;
}

/* The box's part inside (x0, y0)-(x1, y1), into buf; img's (0, 0) is buf's (ox, oy). */
static void osd_paint(uint32_t *buf, int pitch, int ox, int oy, int x0, int y0, int x1, int y1)
{
	if (osd_box[2] < 0) return;
	if (x0 < osd_box[0]) x0 = osd_box[0];
	if (y0 < osd_box[1]) y0 = osd_box[1];
	if (x1 > osd_box[2]) x1 = osd_box[2];
	if (y1 > osd_box[3]) y1 = osd_box[3];
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W - 1) x1 = W - 1;
	if (y1 > HT - 1) y1 = HT - 1;
	for (int y = y0; y <= y1; y++) {
		uint32_t *row = buf + (y + oy) * pitch + ox;
		int edge = y == osd_box[1] || y == osd_box[3];
		int ty = y - osd_box[1] - OSD_PAD, line = -1, gy = 0;
		if (ty >= 0) {
			line = ty / (font.h + OSD_GAP);
			gy = ty % (font.h + OSD_GAP);
			if (line >= osd_nl || gy >= font.h) line = -1;
		}
		for (int x = x0; x <= x1; x++) {
			uint32_t c = OSD_BG;
			if (edge || x == osd_box[0] || x == osd_box[2]) {
				c = OSD_EDGE;
			} else if (line >= 0) {
				int tx = x - osd_box[0] - OSD_PAD;
				if (tx >= 0 && tx < osd_nc * font.w) {
					int g = osd_g[line][tx / font.w], gx = tx % font.w;
					if (g >= 0 && font.g[((size_t)g * font.h + gy) * font.bpr + gx / 8] & (0x80 >> (gx & 7)))
						c = OSD_FG;
				}
			}
			row[x] = c;
		}
	}
}

/* "1,3", "1,15", "2": a size as the text box shows it */
static __attribute__((unused)) const double SIZES[] = { 0.7, 0.85, 1, 1.15, 1.3, 1.5, 1.75, 2 };
static __attribute__((unused)) void fmt_size(char *out, size_t n, double v)
{
	snprintf(out, n, "%.2f", v);
	char *e = out + strlen(out) - 1;
	while (*e == '0') *e-- = 0;
	if (*e == '.') *e = 0;
	else if ((e = strchr(out, '.'))) *e = ',';
}

/* "643", "12.500", "3,5": speed as the page shows it */
static __attribute__((unused)) void fmt_speed(char *out, size_t n, double v)
{
	if (v < 20) {
		snprintf(out, n, "%.1f", v);
		char *c = strchr(out, '.');
		if (c) *c = ',';
	} else {
		long r = (long)jsround(v);
		if (r >= 1000) snprintf(out, n, "%ld.%03ld", r / 1000, r % 1000);
		else snprintf(out, n, "%ld", r);
	}
}

/* ---------- settings kept between runs: what the keys changed ---------- */
static const char *state_path = "/var/lib/zandtafel/state";
static int saved_brightness = -1;

/* Each value only where the command line didn't set it. */
static void state_load(int have_speed, int have_light, int have_bak, int have_kind, int have_size)
{
	FILE *f = fopen(state_path, "r");
	if (!f) return;
	char line[128], v[64];
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "speed=%63s", v) == 1 && !have_speed) {
			double sp = strtod(v, NULL);
			if (sp >= SPEED_MIN && sp <= SPEED_MAX) speed = sp;
		}
		for (int i = 0; i < 3; i++) {
			char k[64];
			if (sscanf(line, "light=%63s", k) == 1 && !have_light && !strcmp(k, LIGHT_NAMES[i])) light = i;
			if (sscanf(line, "kind=%63s", k) == 1 && !have_kind && !strcmp(k, KIND_NAMES[i])) kind = i;
			if (i < 2 && sscanf(line, "bak=%63s", k) == 1 && !have_bak && !strcmp(k, BAK_NAMES[i])) bak = i;
		}
		if (sscanf(line, "size=%63s", v) == 1 && !have_size) {
			double sz = strtod(v, NULL);
			if (sz >= SIZE_LO && sz <= SIZE_HI) size = sz;
		}
		int br;
		if (sscanf(line, "brightness=%d", &br) == 1 && br > 0) saved_brightness = br;
	}
	fclose(f);
}

static __attribute__((unused)) void state_save(int brightness)
{
	char dir[256], tmp[300];
	snprintf(dir, sizeof dir, "%s", state_path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	snprintf(tmp, sizeof tmp, "%s.new", state_path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fprintf(f, "speed=%.2f\nlight=%s\nbak=%s\nkind=%s\nsize=%.2f\n", speed, LIGHT_NAMES[light], BAK_NAMES[bak],
		KIND_NAMES[kind], size);
	if (brightness > 0) fprintf(f, "brightness=%d\n", brightness);   /* "off" is never kept */
	if (fclose(f) == 0) rename(tmp, state_path);
}

static __attribute__((unused)) double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static volatile sig_atomic_t quit;
static __attribute__((unused)) void on_signal(int sig) { (void)sig; quit = 1; }

#ifdef __linux__
/*
 * ---------- the screen: DRM/KMS, two dumb buffers ----------
 * Drawn into the one not on the screen, which a page flip puts there at the
 * next vblank: the panel never shows a frame half drawn (sand already
 * restored where the ball was, the ball not yet drawn), which flickered.
 * With one buffer (no memory for two, or no page flip) it draws on the screen.
 */
static int drm_fd = -1;
static uint32_t *bufs[2], fb_ids[2], crtc;
static int nbuf, back;               /* buffers; the one drawn into */
static uint32_t *fb;                 /* = bufs[back] */
static int fb_pitch, off_x, off_y;   /* pitch in pixels; img's place on the screen */

/* A dumb buffer the size of the mode, filled with BG. */
static int make_buffer(int fd, const struct drm_mode_modeinfo *mode, uint32_t **map, uint32_t *id, int *pitch)
{
	struct drm_mode_create_dumb cd = { .width = mode->hdisplay, .height = mode->vdisplay, .bpp = 32 };
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) return -1;
	struct drm_mode_fb_cmd fbc = { .width = mode->hdisplay, .height = mode->vdisplay, .pitch = cd.pitch,
				       .bpp = 32, .depth = 24, .handle = cd.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fbc)) return -1;
	struct drm_mode_map_dumb md = { .handle = cd.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) return -1;
	void *p = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
	if (p == MAP_FAILED) return -1;
	*map = p;
	*id = fbc.fb_id;
	*pitch = cd.pitch / 4;
	for (uint32_t y = 0; y < mode->vdisplay; y++)
		for (uint32_t x = 0; x < mode->hdisplay; x++)
			(*map)[y * *pitch + x] = BG;
	return 0;
}

static int try_card(const char *path)
{
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) return -1;
	struct drm_mode_card_res res = { 0 };
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) {
		close(fd);
		return -1;
	}
	uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4);
	uint32_t *encs = calloc(res.count_encoders ? res.count_encoders : 1, 4), *fbs = calloc(res.count_fbs ? res.count_fbs : 1, 4);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.encoder_id_ptr = (uintptr_t)encs;
	res.fb_id_ptr = (uintptr_t)fbs;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto fail;

	for (uint32_t c = 0; c < res.count_connectors; c++) {
		struct drm_mode_get_connector conn = { .connector_id = conns[c] };
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn)) continue;
		if (conn.connection != 1 || !conn.count_modes) continue;
		struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof *modes);
		uint32_t *cencs = calloc(conn.count_encoders ? conn.count_encoders : 1, 4);
		uint32_t *props = calloc(conn.count_props ? conn.count_props : 1, 4);
		uint64_t *pvals = calloc(conn.count_props ? conn.count_props : 1, 8);
		conn.modes_ptr = (uintptr_t)modes;
		conn.encoders_ptr = (uintptr_t)cencs;
		conn.props_ptr = (uintptr_t)props;
		conn.prop_values_ptr = (uintptr_t)pvals;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn)) goto next;

		struct drm_mode_modeinfo mode = modes[0];
		for (uint32_t m = 0; m < conn.count_modes; m++)
			if (modes[m].type & DRM_MODE_TYPE_PREFERRED) { mode = modes[m]; break; }
		if (mode.hdisplay < W || mode.vdisplay < HT) {
			fprintf(stderr, "zandtafel: %s: mode %ux%u is smaller than %dx%d\n", path, mode.hdisplay, mode.vdisplay, W, HT);
			goto next;
		}
		/* the CRTC: the encoder's current one, or any it can drive */
		uint32_t crtc_id = 0;
		uint32_t enc_ids[2] = { conn.encoder_id, conn.count_encoders ? cencs[0] : 0 };
		for (int k = 0; k < 2 && !crtc_id; k++) {
			if (!enc_ids[k]) continue;
			struct drm_mode_get_encoder enc = { .encoder_id = enc_ids[k] };
			if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc)) continue;
			if (enc.crtc_id) crtc_id = enc.crtc_id;
			else
				for (uint32_t i = 0; i < res.count_crtcs; i++)
					if (enc.possible_crtcs & (1u << i)) { crtc_id = crtcs[i]; break; }
		}
		if (!crtc_id) goto next;

		if (make_buffer(fd, &mode, &bufs[0], &fb_ids[0], &fb_pitch)) { perror("zandtafel: dumb buffer"); goto next; }
		int pitch2 = 0;
		nbuf = make_buffer(fd, &mode, &bufs[1], &fb_ids[1], &pitch2) == 0 && pitch2 == fb_pitch ? 2 : 1;
		off_x = (mode.hdisplay - W) / 2;
		off_y = (mode.vdisplay - HT) / 2;
		struct drm_mode_crtc set = { .crtc_id = crtc_id, .fb_id = fb_ids[0],
					     .set_connectors_ptr = (uintptr_t)&conns[c], .count_connectors = 1,
					     .mode = mode, .mode_valid = 1 };
		if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &set)) { perror("zandtafel: SETCRTC"); goto next; }
		crtc = crtc_id;
		back = nbuf - 1;   /* buffer 0 is on the screen */
		fb = bufs[back];
		fprintf(stderr, "zandtafel: %s connector %u crtc %u %ux%u@%u, %s\n", path, conns[c], crtc_id,
			mode.hdisplay, mode.vdisplay, mode.vrefresh,
			nbuf == 2 ? "two buffers" : "one buffer: no memory for a second, drawing on the screen");
		free(modes); free(cencs); free(props); free(pvals);
		free(conns); free(crtcs); free(encs); free(fbs);
		return fd;
next:
		free(modes); free(cencs); free(props); free(pvals);
	}
fail:
	free(conns); free(crtcs); free(encs); free(fbs);
	close(fd);
	return -1;
}

static int screen_open(void)
{
	char path[32];
	for (int i = 0; i < 8 && drm_fd < 0; i++) {
		snprintf(path, sizeof path, "/dev/dri/card%d", i);
		drm_fd = try_card(path);
	}
	return drm_fd < 0 ? -1 : 0;
}

/* img's rectangle (x0, y0)-(x1, y1) onto the screen */
static void screen_copy(int x0, int y0, int x1, int y1)
{
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > W - 1) x1 = W - 1;
	if (y1 > HT - 1) y1 = HT - 1;
	for (int y = y0; y <= y1; y++)
		memcpy(fb + (y + off_y) * fb_pitch + off_x + x0, img + y * W + x0, (size_t)(x1 - x0 + 1) * 4);
}

static void wait_vblank(void)
{
	union drm_wait_vblank vb = { .request = { .type = _DRM_VBLANK_RELATIVE, .sequence = 1 } };
	if (ioctl(drm_fd, DRM_IOCTL_WAIT_VBLANK, &vb)) {
		struct timespec ts = { 0, 16666667 };
		nanosleep(&ts, NULL);
	}
}

/* the page flip's event: the buffer it put on the screen is there now */
static void flip_wait(void)
{
	struct pollfd p = { .fd = drm_fd, .events = POLLIN };
	char ev[256];
	if (poll(&p, 1, 200) > 0 && read(drm_fd, ev, sizeof ev) < 0)
		perror("zandtafel: page flip event");
}

/*
 * What was drawn goes on the screen at the next vblank, and the buffer that
 * was there is the one to draw into next. Returns 1 when that buffer has to
 * be drawn whole: the page flip failed, and from now on the screen's own
 * buffer is drawn into.
 */
static int present(void)
{
	if (nbuf == 1) {
		wait_vblank();
		return 0;
	}
	struct drm_mode_crtc_page_flip pf = { .crtc_id = crtc, .fb_id = fb_ids[back], .flags = DRM_MODE_PAGE_FLIP_EVENT };
	int e = ioctl(drm_fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
	if (e && errno == EBUSY) {   /* the last one still pending: wait for it, once */
		flip_wait();
		e = ioctl(drm_fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf);
	}
	if (e) {
		fprintf(stderr, "zandtafel: page flip: %s; drawing on the screen from now on\n", strerror(errno));
		nbuf = 1;
		back ^= 1;
		fb = bufs[back];
		return 1;
	}
	flip_wait();
	back ^= 1;
	fb = bufs[back];
	return 0;
}

/* ---------- keyboards: any key hands the screen back ---------- */
#define MAX_KBD 16
static int kbd[MAX_KBD], nkbd;
static char kbd_name[MAX_KBD][32];

static void kbd_scan(void)
{
	DIR *d = opendir("/dev/input");
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)) && nkbd < MAX_KBD) {
		if (strncmp(de->d_name, "event", 5) || strlen(de->d_name) >= sizeof kbd_name[0]) continue;
		int known = 0;
		for (int i = 0; i < nkbd; i++)
			if (!strcmp(kbd_name[i], de->d_name)) known = 1;
		if (known) continue;
		char path[64];
		snprintf(path, sizeof path, "/dev/input/%.31s", de->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		unsigned long bits[KEY_MAX / (8 * sizeof(long)) + 1] = { 0 };
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) < 0 ||
		    !(bits[KEY_ESC / (8 * sizeof(long))] & (1UL << (KEY_ESC % (8 * sizeof(long)))))) {
			close(fd);
			fd = -1;   /* remembered all the same, so it isn't opened again */
		} else {
			fprintf(stderr, "zandtafel: keyboard %s: H shows the keys, Esc stops\n", path);
		}
		kbd[nkbd] = fd;
		snprintf(kbd_name[nkbd], sizeof kbd_name[nkbd], "%.31s", de->d_name);
		nkbd++;
	}
	closedir(d);
}

/* ---------- the backlight, /sys/class/backlight/<first> ---------- */
static char bl_dir[300];
static int bl_max = -1, bl_level = -1, bl_on = -1;   /* bl_on: the last level that wasn't off */

static int read_int(const char *dir, const char *name)
{
	char path[400];
	snprintf(path, sizeof path, "%s/%s", dir, name);
	FILE *f = fopen(path, "r");
	int v = -1;
	if (f) {
		if (fscanf(f, "%d", &v) != 1) v = -1;
		fclose(f);
	}
	return v;
}

static void bl_init(void)
{
	DIR *d = opendir("/sys/class/backlight");
	if (!d) return;
	struct dirent *de;
	while ((de = readdir(d)))
		if (de->d_name[0] != '.') {
			snprintf(bl_dir, sizeof bl_dir, "/sys/class/backlight/%.200s", de->d_name);
			break;
		}
	closedir(d);
	if (!bl_dir[0]) return;
	bl_max = read_int(bl_dir, "max_brightness");
	bl_level = read_int(bl_dir, "brightness");
	bl_on = bl_level > 0 ? bl_level : bl_max;
}

static void bl_set(int v)
{
	if (bl_max <= 0) return;
	if (v < 0) v = 0;
	if (v > bl_max) v = bl_max;
	char path[400];
	snprintf(path, sizeof path, "%s/brightness", bl_dir);
	FILE *f = fopen(path, "w");
	if (!f) return;
	fprintf(f, "%d\n", v);
	fclose(f);
	bl_level = v;
	if (v > 0) bl_on = v;
}

/* ---------- the keys ---------- */
static const char HELP[] =
	"Toetsen\n"
	"\n"
	"Esc      naar de console\n"
	"← →      langzamer / sneller\n"
	"↑ ↓      helderder / donkerder\n"
	"+ -      groter / kleiner\n"
	"spatie   pauze / verder\n"
	"Enter    dit patroon afmaken\n"
	"L        licht: warm, maan, amber\n"
	"B        bak: rond, vol\n"
	"P        patronen: gemengd, golven, lussen\n"
	"R        opnieuw harken\n"
	"H        dit overzicht";

static double stats_every = 300;   /* seconds between the log's frame statistics */
static double osd_until;           /* the box goes when this passes */
static int osd_on, osd_new;        /* showing; laid out anew since the last frame */
static int osd_help;               /* what shows is the overview (H) */
static int osd_prev[4] = { 0, 0, -1, -1 };
static int full_copy;              /* img changed everywhere (a fresh table) */
static double state_at = -1;       /* settings changed: save at this time */

static void osd_show(double t, double secs, int centred, const char *fmt, ...)
{
	char text[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof text, fmt, ap);
	va_end(ap);
	memcpy(osd_prev, osd_box, sizeof osd_prev);
	osd_help = 0;
	if (osd_set(text, centred)) return;   /* no font: the keys still work, without the text */
	osd_on = 1;
	osd_new = 1;
	osd_until = t + secs;
}

static void settings_changed(double t) { state_at = t + 1.5; }

/* One key. Returns 1 for Esc: hand the screen back. */
static int handle_key(int code, int repeat, double t)
{
	char sp[32];
	if (repeat && code != KEY_LEFT && code != KEY_RIGHT && code != KEY_UP && code != KEY_DOWN)
		return 0;
	switch (code) {
	case KEY_ESC:
		return 1;
	case KEY_LEFT:
	case KEY_RIGHT:
		speed *= code == KEY_RIGHT ? 1.25 : 0.8;
		if (speed < SPEED_MIN) speed = SPEED_MIN;
		if (speed > SPEED_MAX) speed = SPEED_MAX;
		fmt_speed(sp, sizeof sp, speed);
		osd_show(t, 2.5, 0, "snelheid %s px/s", sp);
		settings_changed(t);
		break;
	case KEY_UP:
	case KEY_DOWN:
		if (bl_max <= 0) {
			osd_show(t, 2.5, 0, "helderheid: niet te regelen");
			break;
		}
		bl_set(bl_level + (code == KEY_UP ? 1 : -1));
		if (bl_level == 0) osd_show(t, 2.5, 0, "scherm uit  (↑: weer aan)");
		else osd_show(t, 2.5, 0, "helderheid %d/%d", bl_level, bl_max);
		settings_changed(t);
		break;
	case KEY_EQUAL:   /* + */
	case KEY_KPPLUS:
	case KEY_MINUS:
	case KEY_KPMINUS: {
		int up = code == KEY_EQUAL || code == KEY_KPPLUS, n = (int)(sizeof SIZES / sizeof *SIZES);
		double ns = size;
		for (int i = up ? 0 : n - 1; i >= 0 && i < n; i += up ? 1 : -1)
			if (up ? SIZES[i] > size + 1e-6 : SIZES[i] < size - 1e-6) { ns = SIZES[i]; break; }
		char sz[16];
		fmt_size(sz, sizeof sz, ns);
		if (ns == size) {
			osd_show(t, 2.5, 0, "grootte %s×: %s kan niet", sz, up ? "groter" : "kleiner");
			break;
		}
		size = ns;
		sand_init();
		freshTable(bak);   /* grooves of two sizes don't fit together: fresh sand */
		full_copy = 1;
		osd_show(t, 2.5, 0, "grootte %s×", sz);
		settings_changed(t);
		break;
	}
	case KEY_SPACE:
		paused = !paused;
		osd_show(t, paused ? 3600 * 24 : 1.5, 0, paused ? "pauze  (spatie: verder)" : "verder");
		break;
	case KEY_ENTER:
	case KEY_KPENTER:
		finishScene();
		osd_show(t, 2.5, 0, "patroon afgemaakt");
		break;
	case KEY_L:
		light = (light + 1) % 3;
		setLight(light);
		osd_show(t, 2.5, 0, "licht: %s", LIGHT_SHOW[light]);
		settings_changed(t);
		break;
	case KEY_B:
		freshTable(bak == BAK_ROND ? BAK_VOL : BAK_ROND);
		full_copy = 1;
		osd_show(t, 2.5, 0, "bak: %s", BAK_NAMES[bak]);
		settings_changed(t);
		break;
	case KEY_P:
		kind = (kind + 1) % 3;
		osd_show(t, 3, 0, "patronen: %s  (vanaf het volgende)", KIND_NAMES[kind]);
		settings_changed(t);
		break;
	case KEY_R:
		freshTable(bak);
		full_copy = 1;
		osd_show(t, 2.5, 0, "opnieuw geharkt");
		break;
	case KEY_H:
	case KEY_SLASH:   /* ? */
	case KEY_F1:
		if (osd_on && osd_help) {   /* the overview is up: H again closes it */
			osd_until = t;
			break;
		}
		fmt_speed(sp, sizeof sp, speed);
		char sz[16];
		fmt_size(sz, sizeof sz, size);
		osd_show(t, 15, 1, "%s\n\nnu: %s px/s · licht %s · bak %s · %s · %s×", HELP, sp, LIGHT_SHOW[light],
			 BAK_NAMES[bak], KIND_NAMES[kind], sz);
		osd_help = 1;
		break;
	case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: case KEY_LEFTCTRL: case KEY_RIGHTCTRL:
	case KEY_LEFTALT: case KEY_RIGHTALT: case KEY_LEFTMETA: case KEY_RIGHTMETA: case KEY_CAPSLOCK:
		break;   /* modifiers on their own: nothing */
	default:
		if (code < BTN_MISC)   /* a key, not a touchpad or mouse button */
			osd_show(t, 3, 0, "H: overzicht van de toetsen   Esc: console");
	}
	if (code != KEY_ESC && !repeat)
		fprintf(stderr, "zandtafel: key %d: %.0f px/s, light %s, bak %s, kind %s, size %.2f, brightness %d%s\n",
			code, speed, LIGHT_NAMES[light], BAK_NAMES[bak], KIND_NAMES[kind], size, bl_level,
			paused ? ", paused" : "");
	return 0;
}

/* Every keyboard's pending keys. Returns 1 when one of them was Esc. */
static int kbd_poll(double t)
{
	struct input_event ev;
	for (int i = 0; i < nkbd; i++) {
		if (kbd[i] < 0) continue;
		ssize_t n;
		while ((n = read(kbd[i], &ev, sizeof ev)) == sizeof ev)
			if (ev.type == EV_KEY && ev.value >= 1 && handle_key(ev.code, ev.value == 2, t))
				return 1;
		if (n < 0 && errno == ENODEV) {   /* unplugged: forget it */
			close(kbd[i]);
			kbd[i] = -1;
			kbd_name[i][0] = 0;
		}
	}
	return 0;
}

static int clip_box(const int a[4], const int b[4])   /* do they overlap? */
{
	return a[2] >= 0 && b[2] >= 0 && a[0] <= b[2] && b[0] <= a[2] && a[1] <= b[3] && b[1] <= a[3];
}

/* a changed rectangle, to the list d of n */
static void damage(int d[][4], int *n, int x0, int y0, int x1, int y1)
{
	if (x1 < x0 || *n >= 8) return;
	d[*n][0] = x0; d[*n][1] = y0; d[*n][2] = x1; d[*n][3] = y1;
	(*n)++;
}

static int run(void)
{
	if (screen_open()) {
		fprintf(stderr, "zandtafel: no DRM device with a connected screen of at least %dx%d\n", W, HT);
		return 1;
	}
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	bl_init();
	if (saved_brightness > 0 && bl_max > 0 && saved_brightness != bl_level) bl_set(saved_brightness);
	kbd_scan();
	full_copy = 1;   /* the first two frames: each buffer gets the whole picture */

	double last = now(), budget = 0, scanAt = last, statAt = last, busy = 0, b_steps = 0, b_sand = 0, b_ball = 0;
	long frames = 0, steps = 0;
	int ball[4] = { 0, 0, -1, -1 };   /* where the ball was drawn last */
	int prev[8][4], nprev = 0;        /* what the last frame changed: the buffer drawn into now lacks it */
	int esc = 0;
	while (!quit) {
		double t = now(), dt = t - last;
		if (dt > 0.1) dt = 0.1;
		last = t;
		if (!paused) {
			budget += speed * dt;
			int cap = 4000;
			while (budget > 0 && cap-- > 0) {
				double d = step();
				budget -= d > 0.2 ? d : 0.2;
				steps++;
			}
			if (budget > 0) budget = 0;
		}
		double t1 = now();
		/* what changes on the screen this frame: sand, old ball, new ball, text box */
		int dmg[8][4], nd = 0, r[4], nb[4];
		if (full_copy) {
			damage(dmg, &nd, 0, 0, W - 1, HT - 1);
			full_copy = 0;
		}
		if (relight(r)) damage(dmg, &nd, r[0], r[1], r[2], r[3]);
		damage(dmg, &nd, ball[0], ball[1], ball[2], ball[3]);
		if (osd_new) {   /* a new box replaces the old */
			damage(dmg, &nd, osd_prev[0], osd_prev[1], osd_prev[2], osd_prev[3]);
			damage(dmg, &nd, osd_box[0], osd_box[1], osd_box[2], osd_box[3]);
			osd_new = 0;
		} else if (osd_on && t >= osd_until) {   /* an old one goes */
			damage(dmg, &nd, osd_box[0], osd_box[1], osd_box[2], osd_box[3]);
			osd_on = 0;
			osd_box[2] = -1;
		}
		int cx = (int)jsround(bx), cy = (int)jsround(by);
		nb[0] = cx - BALL_BOX; nb[1] = cy - BALL_BOX; nb[2] = cx + BALL_BOX; nb[3] = cy + BALL_BOX;
		damage(dmg, &nd, nb[0], nb[1], nb[2], nb[3]);

		/* this buffer was on the screen two frames ago: it gets the last
		 * frame's changes as well as this one's. Sand first, then the
		 * ball over it, then the box over both, each where it is. */
		int all[16][4], na = 0;
		memcpy(all, dmg, sizeof dmg[0] * nd);
		na = nd;
		if (nbuf == 2) {
			memcpy(all + na, prev, sizeof prev[0] * nprev);
			na += nprev;
		}
		for (int k = 0; k < na; k++)
			screen_copy(all[k][0], all[k][1], all[k][2], all[k][3]);
		double t2 = now();
		draw_ball(fb + off_y * fb_pitch + off_x, fb_pitch, bx, by);
		double t3 = now();
		if (osd_on)
			for (int k = 0; k < na; k++)
				if (clip_box(all[k], osd_box))
					osd_paint(fb, fb_pitch, off_x, off_y, all[k][0], all[k][1], all[k][2], all[k][3]);
		memcpy(prev, dmg, sizeof dmg[0] * nd);
		nprev = nd;
		memcpy(ball, nb, sizeof ball);
		busy += now() - t;
		b_steps += t1 - t;
		b_sand += t2 - t1;
		b_ball += t3 - t2;
		frames++;

		if (kbd_poll(t)) {
			fprintf(stderr, "zandtafel: Esc, handing the screen back\n");
			esc = 1;
			break;
		}
		if (state_at >= 0 && t >= state_at) { state_save(bl_level); state_at = -1; }
		if (t - scanAt > 2) { scanAt = t; kbd_scan(); }
		if (t - statAt > stats_every) {
			fprintf(stderr, "zandtafel: pattern %d, %.1f frames/s, %.0f steps/s, %.1f ms work per frame "
				"(steps %.1f, sand %.1f, ball %.1f)\n", sceneNo, frames / (t - statAt), steps / (t - statAt),
				1000 * busy / frames, 1000 * b_steps / frames, 1000 * b_sand / frames, 1000 * b_ball / frames);
			statAt = t; frames = 0; steps = 0; busy = 0; b_steps = 0; b_sand = 0; b_ball = 0;
		}
		if (present()) full_copy = 1;
	}
	if (state_at >= 0) state_save(bl_level);
	/* the console has to be seen: a screen turned off with ↓ comes back on */
	if (esc && bl_max > 0 && bl_level == 0) bl_set(bl_on > 0 ? bl_on : bl_max);
	close(drm_fd);   /* the console takes the screen back */
	return 0;
}
#endif

int main(int argc, char **argv)
{
	const char *dump = NULL, *osd_text = NULL, *font_path = "/usr/share/zandtafel/osd.psf";
	int scenes = 1, have_seed = 0, with_ball = 0, have_speed = 0, have_light = 0, have_bak = 0, have_kind = 0, have_size = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "--version")) { puts(ZT_VERSION); return 0; }
		if (!v && strcmp(a, "--ball")) { fprintf(stderr, "zandtafel: %s needs a value\n", a); return 2; }
		if (!strcmp(a, "--seed")) { seed0 = (uint32_t)strtoul(v, NULL, 10); have_seed = 1; i++; }
		else if (!strcmp(a, "--speed")) { speed = strtod(v, NULL); have_speed = 1; i++; }
		else if (!strcmp(a, "--bak")) { bak = find_name(BAK_NAMES, 2, v, "bak"); have_bak = 1; i++; }
		else if (!strcmp(a, "--ball")) { with_ball = 1; }
		else if (!strcmp(a, "--kind")) { kind = find_name(KIND_NAMES, 3, v, "kind"); have_kind = 1; i++; }
		else if (!strcmp(a, "--light")) { light = find_name(LIGHT_NAMES, 3, v, "light"); have_light = 1; i++; }
		else if (!strcmp(a, "--size")) { size = strtod(v, NULL); have_size = 1; i++; }
		else if (!strcmp(a, "--font")) { font_path = v; i++; }
#ifdef __linux__
		else if (!strcmp(a, "--stats")) { stats_every = strtod(v, NULL); i++; }
#endif
		else if (!strcmp(a, "--state")) { state_path = v; i++; }
		else if (!strcmp(a, "--osd")) { osd_text = v; i++; }
		else if (!strcmp(a, "--dump")) { dump = v; i++; }
		else if (!strcmp(a, "--scenes")) { scenes = atoi(v); i++; }
		else {
			fprintf(stderr, "usage: zandtafel [--seed N] [--speed PX_PER_S] [--bak rond|vol] [--kind gemengd|golven|lussen]\n"
					"                 [--light warm|moon|amber] [--size 0.7..2 (1 = the page)]\n"
					"                 [--font FILE.psf] [--state FILE] [--stats SECONDS]\n"
					"                 [--dump FILE.ppm [--scenes N] [--ball] [--osd TEXT]]\n"
					"       zandtafel --version\n");
			return 2;
		}
	}
	/* what the keys set last time, unless the command line says otherwise;
	 * never for --dump, which has to draw the same for the same options */
	if (!dump)
		state_load(have_speed, have_light, have_bak, have_kind, have_size);
	if (!(size >= SIZE_LO)) size = SIZE_LO;   /* !(>=): a NaN too */
	if (size > SIZE_HI) size = SIZE_HI;
	if (speed < SPEED_MIN) speed = SPEED_MIN;
	if (speed > SPEED_MAX) speed = SPEED_MAX;
	if ((!dump || osd_text) && font_load(font_path))
		fprintf(stderr, "zandtafel: no font at %s: the keys work, without text on the screen\n", font_path);
	if (!have_seed)
		seed0 = (uint32_t)time(NULL) ^ (uint32_t)getpid() * 2654435761u;
	if (!seed0) seed0 = 1;
	fprintf(stderr, "zandtafel " ZT_VERSION ": seed %u, bak %s, kind %s, light %s, %.0f px/s, size %.2f\n", seed0,
		bak == BAK_VOL ? "vol" : "rond", KIND_NAMES[kind], LIGHT_NAMES[light], speed, size);
	start();
	if (dump) {
		for (int i = 1; i < scenes; i++)
			finishScene();
		int r[4];
		relight(r);
		if (with_ball) {   /* the ball as the page shows it; left out to compare with the page's canvas */
			static uint32_t out[W * HT];
			memcpy(out, img, sizeof out);
			draw_ball(out, W, bx, by);
			memcpy(img, out, sizeof out);
		}
		if (osd_text && !osd_set(osd_text, strchr(osd_text, '\n') != NULL))   /* one line low, more centred */
			osd_paint(img, W, 0, 0, 0, 0, W - 1, HT - 1);
		return write_dump(dump);
	}
#ifdef __linux__
	return run();
#else
	fprintf(stderr, "zandtafel: no screen on this system; use --dump\n");
	return 1;
#endif
}
