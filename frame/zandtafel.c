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
 *             [--kind gemengd|golven|lussen|kaleidoscoop|ster|facetten|wervels|vlecht|kristal]
 *             [--light warm|moon|amber]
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
 * Per pixel how far the ball had travelled when it last dug there. In a sharp
 * turn the ball pushes sand aside, and part of that would fall into the groove
 * it has only just made: a little dam in the corner. So sand doesn't fall into
 * a fresh groove. Between FRESH and twice that far back it gradually does
 * again, and crossing an older groove still closes it.
 */
static uint32_t dug[W * HT];
static double way;                     /* the distance so far, starts over at 2^32 */
#define FRESH 20                       /* pixels at size 1 */
static void ride(double dist)
{
	way += dist;
	if (way >= 4294967296.0) way -= 4294967296.0;
}

/*
 * The ball at (x, y), moving in direction (ux, uy). Inside the groove: dig
 * (min). Beside and ahead of it: push sand up (max). Nothing is pushed up
 * behind the ball, or it would fill its own groove.
 */
static void stamp(double x, double y, double ux, double uy)
{
	int cx = (int)jsround(x), cy = (int)jsround(y);
	int x0 = cx - S, x1 = cx + S, y0 = cy - S, y1 = cy + S;
	const uint32_t here = (uint32_t)way;
	const double fresh = FRESH * size;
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
				dug[i] = here;
				if (H[i] > c)
					H[i] = c;
			} else {
				double r = RIDGE[q], ago = (double)(here - dug[i]);
				if (H[i] >= r || (dx * ux + dy * uy <= 0 && fabs(dx * uy - dy * ux) < R_ZERO))
					continue;
				if (ago < 2 * fresh) {
					if (ago <= fresh)
						continue;
					r -= (2 - ago / fresh) * (GROOVE_DEPTH + RIDGE_HEIGHT);
				}
				if (H[i] < r)
					H[i] = (uint8_t)r;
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
static void restartForms(void);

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
	memset(dug, 0, sizeof dug);
	way = 1000.4;                      /* nothing is fresh yet */
	theta = 0;
	b = 0;
	bx = CX;
	by = CY;
	ux = 1;
	uy = 0;
	sceneNo = 0;
	restartForms();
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

/* gemengd is everything, kaleidoscoop the five forms after it; P goes along the first KIND_KEYS */
enum { KIND_GEMENGD, KIND_GOLVEN, KIND_LUSSEN, KIND_KALEIDOSCOOP, KIND_STER, KINDS = KIND_STER + 5 };
#define KIND_KEYS KIND_STER
static const char *const KIND_NAMES[KINDS] = {
	"gemengd", "golven", "lussen", "kaleidoscoop", "ster", "facetten", "wervels", "vlecht", "kristal"
};
static int kind = KIND_GEMENGD;

/* ---------- 1b. generator: kaleidoscope ---------- */
/*
 * A motif lives in one segment of the circle and is mirrored or turned around
 * the middle. A form works out its whole path beforehand, as corner points
 * from the middle. The pattern simply goes over the one before.
 * Comparisons have some slack (EPS): the symmetry makes many distances equal,
 * and then the last bit of a sine must not decide. That is how the page and
 * this program make the same choices.
 */
#define EPS 1e-6
typedef struct { double x, y; } Pt;

/* Scratch memory for one pattern: only ever grows, all released at the end. */
static struct chunk { struct chunk *next; } *scratch;
static void *check_mem(void *p)
{
	if (!p) {
		fprintf(stderr, "zandtafel: out of memory\n");
		exit(1);
	}
	return p;
}
static void *scratch_get(size_t n)
{
	struct chunk *c = check_mem(malloc(16 + n));   /* 16: keeps what follows aligned */
	c->next = scratch;
	scratch = c;
	return memset((char *)c + 16, 0, n);
}
static void scratch_free(void)
{
	while (scratch) {
		struct chunk *c = scratch;
		scratch = c->next;
		free(c);
	}
}
static void *scratch_grow(void *old, int n, int *cap, size_t item)
{
	*cap = *cap ? *cap * 2 : 16;
	void *v = scratch_get(*cap * item);
	if (n) memcpy(v, old, n * item);
	return v;
}
#define LIST(T) struct { T *v; int n, cap; }
#define PUSH(l, ...) do { \
	if ((l)->n == (l)->cap) (l)->v = scratch_grow((l)->v, (l)->n, &(l)->cap, sizeof *(l)->v); \
	(l)->v[(l)->n++] = (__VA_ARGS__); } while (0)
typedef LIST(Pt) Pts;
typedef LIST(double) Doubles;
typedef LIST(int) Ints;

static int form;                     /* which form is being drawn, 0 = the spiral below */
static int lastForm = -1, bag;       /* forms still to come in this round, as bits */
static Pt *path;
static int path_n, path_cap, pathAt, pathOn;
static double ix, iy;                /* place on the path; off the screen the ball doesn't follow */
static int outside;
static double edgeS, edgeDir = 1, edgeLeft;
static double segA = 1, tilt = 0, hand = 1;   /* the segment and how the whole is turned */
static int nSeg = 6, mirror = 1;

static int rnd_int(int a, int z) { return a + (int)floor(rnd() * (z - a + 1)); }
static double range(double a, double z) { return a + rnd() * (z - a); }
static double lerp(double a, double z, double t) { return a + (z - a) * t; }
static double max2(double a, double z) { return a > z ? a : z; }
static double min2(double a, double z) { return a < z ? a : z; }
static Pt pt(double x, double y) { return (Pt){ x, y }; }
static Pt mix(Pt p, Pt q, double t) { return pt(lerp(p.x, q.x, t), lerp(p.y, q.y, t)); }
static double len(Pt p) { return sqrt(p.x * p.x + p.y * p.y); }
static double gap(Pt p, Pt q) { return sqrt((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y)); }
static Pt polar(double phi, double r) { return pt(r * cos(phi), r * sin(phi)); }
static Pt last_of(const Pts *l) { return l->v[l->n - 1]; }
static void reverse(Pts *l)
{
	for (int i = 0, j = l->n - 1; i < j; i++, j--) {
		Pt t = l->v[i];
		l->v[i] = l->v[j];
		l->v[j] = t;
	}
}
static void add(Pt p)
{
	if (path_n == path_cap) {
		path_cap = path_cap ? path_cap * 2 : 4096;
		path = check_mem(realloc(path, path_cap * sizeof *path));
	}
	path[path_n++] = p;
}

static void restartForms(void)       /* a new bowl */
{
	form = 0;
	lastForm = -1;
	bag = 0;
	pathOn = 0;
}

/* Every round all forms come by once, in random order and never the same one
 * twice in a row. */
static int chooseForm(void)
{
	if (kind == KIND_GOLVEN || kind == KIND_LUSSEN) return 0;
	if (kind >= KIND_STER) return kind - KIND_STER + 1;
	int all = kind == KIND_GEMENGD ? 63 : 62, from = bag & all, n = 0, f = 0;
	if (!from) {
		bag = all;
		from = lastForm >= 0 ? all & ~(1 << lastForm) : all;
	}
	for (int i = 0; i < 6; i++) n += from >> i & 1;
	int k = (int)(rnd() * n);
	for (int i = 0; i < 6; i++)
		if (from >> i & 1 && k-- == 0) f = i;
	bag &= ~(1 << f);
	return f;
}

/* How the whole is turned, and within that the kaleidoscope: a point of the
 * segment [0, segA] to segment k. */
static Pt place(Pt p)
{
	double y = p.y * hand, c = cos(tilt), s = sin(tilt);
	return pt(p.x * c - y * s, p.x * s + y * c);
}
static Pt fold(int k, Pt p)
{
	int flip = mirror && k % 2;
	double a = (flip ? k + 1 : k) * segA, y = flip ? -p.y : p.y, c = cos(a), s = sin(a);
	return place(pt(p.x * c - y * s, p.x * s + y * c));
}

static int nearCentre(void) { return len(pt(bx - CX, by - CY)) < RP / 2; }
static void rimLap(Pts *l)      /* once around the rim, from where the path is */
{
	Pt e = last_of(l);
	double a = atan2(e.y, e.x);
	for (int i = 0; i <= 120; i++) PUSH(l, polar(a + i / 120.0 * TAU, RP));
}

/* ---- a segment in polygons ---- */
/* From the inside out. Takes the best of 40 tries: the one whose sharpest
 * corner is the least sharp, so that there are no splinters. */
#define POLY_MAX 48            /* an arc of 90 degrees in steps of 0.05, and two corners: 35 */
typedef struct { Pt p[POLY_MAX]; int n; } Poly;
typedef struct { Poly p[20]; int n; } Polys;   /* at most 2 + 3 * 3 + 3 = 14 */

static double sharpest(const Polys *s)
{
	double m = 9;
	for (int k = 0; k < s->n; k++) {
		const Poly *q = &s->p[k];
		for (int i = 0; i < q->n; i++) {
			Pt p = q->p[i], a = q->p[(i + q->n - 1) % q->n], z = q->p[(i + 1) % q->n];
			double l = gap(a, p) * gap(z, p), c = ((a.x - p.x) * (z.x - p.x) + (a.y - p.y) * (z.y - p.y)) / (l > 0 ? l : 1);
			m = min2(m, acos(max2(-1, min2(1, c))));
		}
	}
	return m;
}
static void poly3(Polys *s, Pt a, Pt q, Pt z)
{
	Poly *o = &s->p[s->n++];
	o->p[0] = a;
	o->p[1] = q;
	o->p[2] = z;
	o->n = 3;
}
static void arc(Poly *o, double from, double to, double arcStep)
{
	int m = (int)max2(1, ceil((to - from) / arcStep));
	for (int i = 0; i <= m; i++) o->p[o->n++] = polar(lerp(from, to, (double)i / m), RP);
}
static void rays(double *v, int levels)
{
	double sum = 0;
	for (int i = 0; i <= levels; i++) {
		sum += range(0.55, 1.5);
		v[i] = sum;
	}
	for (int i = 0; i <= levels; i++) v[i] = v[i] / sum * RP;
}
static void divide(Polys *s, double arcStep, int levels)
{
	const double A = segA;
	double a[6], z[6];
	const Pt O = { 0, 0 };
	s->n = 0;
	rays(a, levels);
	rays(z, levels);
	for (int k = 0; k < levels; k++) {
		Pt A1 = polar(0, a[k]), B1 = polar(A, z[k]);
		if (k == 0) {
			if (rnd() < 0.5) {
				Pt M = mix(A1, B1, range(0.3, 0.7));
				poly3(s, O, A1, M);
				poly3(s, O, M, B1);
			} else {
				poly3(s, O, A1, B1);
			}
			continue;
		}
		Pt A0 = polar(0, a[k - 1]), B0 = polar(A, z[k - 1]);
		double t = rnd();
		if (t < 0.3) {
			poly3(s, A0, A1, B0);
			poly3(s, A1, B1, B0);
		} else if (t < 0.6) {
			poly3(s, A0, A1, B1);
			poly3(s, A0, B1, B0);
		} else {
			Pt M = mix(A1, B1, range(0.3, 0.7));
			poly3(s, A0, A1, M);
			poly3(s, A0, M, B0);
			poly3(s, B0, M, B1);
		}
	}
	/* the outer ring, up to the circle */
	Pt A0 = polar(0, a[levels - 1]), B0 = polar(A, z[levels - 1]);
	int w = (int)(rnd() * 4);
	Poly *o;
	if (w == 0) {
		poly3(s, A0, polar(0, RP), B0);
		o = &s->p[s->n++];
		o->n = 0;
		arc(o, 0, A, arcStep);
		o->p[o->n++] = B0;
	} else {
		double f = w == 3 ? A : A * 0.5;
		o = &s->p[s->n++];
		o->n = 0;
		o->p[o->n++] = A0;
		arc(o, 0, f, arcStep);
		poly3(s, A0, polar(f, RP), B0);
		if (w != 3) {
			o = &s->p[s->n++];
			o->n = 0;
			arc(o, f, A, arcStep);
			o->p[o->n++] = B0;
		}
	}
}
static Polys polys;
static void partition(double arcStep, int lo, int hi)
{
	static Polys q;
	double score = -1;
	for (int i = 0; i < 40; i++) {
		divide(&q, arcStep, rnd_int(lo, hi));
		double v = min2(0.5, sharpest(&q));
		if (v > score + EPS) {
			polys = q;
			score = v;
		}
		if (v >= 0.5) break;
	}
}

/*
 * Fills all faces of all segments one after the other and travels between
 * them along the borders, where it doesn't show because there is a groove
 * anyway. A fill gives a path that starts and ends at a corner of its face.
 */
typedef struct { int i, k, n; Pt pts[POLY_MAX]; int at[POLY_MAX]; } Face;
typedef struct { int start, end, frame; Pts pts; } Fill;
typedef struct { Pt p; Ints to; double d; int prev; } Node;
typedef LIST(Node) Nodes;

static int nearest(const Pt *pts, int count, Pt p)
{
	int n = 0;
	for (int i = 1; i < count; i++)
		if (gap(pts[i], p) < gap(pts[n], p) - EPS) n = i;
	return n;
}
static int has(const Ints *l, int v)
{
	for (int i = 0; i < l->n; i++)
		if (l->v[i] == v) return 1;
	return 0;
}
static int face_node(Nodes *nodes, Pt p)
{
	for (int i = 0; i < nodes->n; i++)
		if (fabs(nodes->v[i].p.x - p.x) < 0.3 && fabs(nodes->v[i].p.y - p.y) < 0.3) return i;
	PUSH(nodes, (Node){ .p = p, .prev = -1 });
	return nodes->n - 1;
}
/* the shortest way along the borders (Dijkstra), added to pts without from */
static void route(Nodes *nodes, Ints *open, int from, int to, Pts *pts)
{
	for (int i = 0; i < nodes->n; i++) {
		nodes->v[i].d = 1e9;
		nodes->v[i].prev = -1;
	}
	nodes->v[from].d = 0;
	open->n = 0;
	PUSH(open, from);
	while (open->n) {
		int m = 0;
		for (int i = 1; i < open->n; i++)
			if (nodes->v[open->v[i]].d < nodes->v[open->v[m]].d - EPS) m = i;
		int ui = open->v[m];
		memmove(open->v + m, open->v + m + 1, (open->n - m - 1) * sizeof *open->v);
		open->n--;
		if (ui == to) break;
		const Node *u = &nodes->v[ui];
		for (int j = 0; j < u->to.n; j++) {
			Node *v = &nodes->v[u->to.v[j]];
			double d = u->d + gap(u->p, v->p);
			if (d < v->d - EPS) {
				v->d = d;
				v->prev = ui;
				if (!has(open, u->to.v[j])) PUSH(open, u->to.v[j]);
			}
		}
	}
	int first = pts->n;
	for (int v = to; v >= 0 && v != from; v = nodes->v[v].prev) PUSH(pts, nodes->v[v].p);
	Pts back = { pts->v + first, pts->n - first, 0 };
	reverse(&back);
}
static Pts fillPolys(void (*fill)(const Face *f, const Pt *at, Fill *r))
{
	Nodes nodes = { 0 };
	Pts pts = { 0 };
	Ints open = { 0 };
	int count = polys.n * nSeg, at = -1;
	Face *faces = scratch_get(count * sizeof *faces), *f = faces;
	for (int i = 0; i < polys.n; i++)
		for (int k = 0; k < nSeg; k++, f++) {
			f->i = i;
			f->k = k;
			f->n = polys.p[i].n;
			for (int j = 0; j < f->n; j++) f->pts[j] = fold(k, polys.p[i].p[j]);
			for (int j = 0; j < f->n; j++) f->at[j] = face_node(&nodes, f->pts[j]);
			for (int j = 0; j < f->n; j++) {
				int u = f->at[j], v = f->at[(j + 1) % f->n];
				if (u == v) continue;
				if (!has(&nodes.v[u].to, v)) PUSH(&nodes.v[u].to, v);
				if (!has(&nodes.v[v].to, u)) PUSH(&nodes.v[v].to, u);
			}
		}
	for (f = faces; f < faces + count; f++) {
		Fill r = { 0 };
		Pt ap = at >= 0 ? nodes.v[at].p : pt(0, 0);
		fill(f, at >= 0 ? &ap : NULL, &r);
		if (at >= 0) route(&nodes, &open, at, f->at[r.start], &pts);
		else PUSH(&pts, f->pts[r.start]);
		for (int j = 0; j < r.pts.n; j++) PUSH(&pts, r.pts.v[j]);
		if (r.frame)
			for (int j = 0; j <= f->n; j++) PUSH(&pts, f->pts[(r.end + j) % f->n]);
		at = f->at[r.end];
	}
	return pts;
}

/* ---- star: a spiral with a broken line for a profile ---- */
/* Every winding is one groove bigger; the profile shifts along three key shapes. */
typedef struct { double phi[6], r[6]; int n; } Profile;

static Profile starProfile(int count, int saw)
{
	const double A = segA;
	Profile best = { .n = 0 };
	double score = -1;
	for (int t = 0; t < 400; t++) {
		Profile v = { .n = count + 2 };
		v.phi[0] = 0;
		v.r[0] = range(0.4, 1);
		for (int i = 1; i <= count; i++) {
			v.phi[i] = A * (i + range(-0.28, 0.28)) / (count + 1);
			v.r[i] = range(0.4, 1);
		}
		v.phi[count + 1] = A;
		v.r[count + 1] = mirror || saw ? range(0.4, 1) : v.r[0];
		double top = 0, lo = 9, hi = 0, turn = 0;
		for (int i = 0; i < v.n; i++) top = max2(top, v.r[i]);
		for (int i = 0; i < v.n; i++) v.r[i] /= top;
		for (int i = 1; i < v.n; i++) {
			Pt p = polar(v.phi[i - 1], v.r[i - 1]), q = polar(v.phi[i], v.r[i]);
			double h = fabs(p.x * q.y - p.y * q.x) / gap(p, q);
			lo = min2(lo, h);
			hi = max2(hi, h);
			turn += fabs(v.r[i] - v.r[i - 1]);
		}
		if (lo / hi < 0.55) continue;   /* or the lines on one side get too close together */
		turn *= range(0.6, 1);
		if (turn > score) {
			score = turn;
			best = v;
		}
	}
	if (!best.n)
		for (int i = 0; i <= count + 1; i++) {
			best.phi[i] = A * i / (count + 1);
			best.r[i] = 1;
			best.n = i + 1;
		}
	return best;
}
static Profile starShape(const Profile *keys, double bb)
{
	double t = min2(1.999, bb * 2), i = floor(t), f = t - i, s = f * f * (3 - 2 * f);
	const Profile *a = &keys[(int)i], *z = a + 1;
	Profile o = { .n = a->n };
	for (int j = 0; j < o.n; j++) {
		o.phi[j] = lerp(a->phi[j], z->phi[j], s);
		o.r[j] = lerp(a->r[j], z->r[j], s);
	}
	return o;
}
static double starSpread(const Profile *keys, double bb)   /* how far a side shifts when b grows */
{
	const double e = 0.004;
	Profile u = starShape(keys, bb), w = starShape(keys, bb + e);
	double m = 0.2;
	for (int i = 1; i < u.n; i++) {
		Pt a0 = polar(u.phi[i - 1], u.r[i - 1] * bb), a1 = polar(u.phi[i], u.r[i] * bb);
		double l = gap(a0, a1), d = l > 0 ? l : 1, nx = (a1.y - a0.y) / d, ny = -(a1.x - a0.x) / d;
		Pt b0 = polar(w.phi[i - 1], w.r[i - 1] * (bb + e)), b1 = polar(w.phi[i], w.r[i] * (bb + e));
		m = max2(m, ((b0.x - a0.x) * nx + (b0.y - a0.y) * ny) / e);
		m = max2(m, ((b1.x - a1.x) * nx + (b1.y - a1.y) * ny) / e);
	}
	return m;
}
static Pts makeStar(void)
{
	const double A = segA;
	int inner = A > 1.5 ? rnd_int(1, 4) : A > 1 ? rnd_int(1, 3) : A > 0.7 ? rnd_int(0, 2) : rnd_int(0, 1);
	int saw = !mirror && rnd() < 0.5, count = !mirror && !saw && inner < 1 ? 1 : inner, m = count + 1;
	Profile keys[3];
	for (int i = 0; i < 3; i++) keys[i] = starProfile(count, saw);
	if (rnd() < 0.25) keys[1] = keys[2] = keys[0];
	Pts pts = { 0 };
	PUSH(&pts, pt(0, 0));
	double low = 1, bb = 0.01;
	for (int i = 0; i < keys[2].n; i++) low = min2(low, keys[2].r[i]);
	for (int guard = 4000; bb < 1 / low && guard > 0; guard--) {
		double db = PITCH_PX / RP / starSpread(keys, bb) / nSeg;
		for (int k = 0; k < nSeg; k++)
			for (int i = 0; i <= m; i++) {
				Profile v = starShape(keys, bb);
				int j = mirror && k % 2 ? m - i : i;
				Pt q = fold(k, polar(v.phi[j], v.r[j] * bb * RP)), p = last_of(&pts);
				int N = len(q) > RP || len(p) > RP - 0.01 ? (int)max2(1, ceil(gap(p, q) / 4)) : 1;
				for (int g = 1; g <= N; g++) {
					Pt s = mix(p, q, (double)g / N);
					double r = len(s);
					PUSH(&pts, r > RP ? pt(s.x * RP / r, s.y * RP / r) : s);
				}
				if (i < m) bb += db / m;
			}
	}
	rimLap(&pts);
	return pts;
}

/* ---- facets: faces that each have their own direction of grooves ---- */
static double dirs[20];
static void facetFill(const Face *f, const Pt *at, Fill *r)
{
	Pt o = fold(f->k, pt(0, 0)), e = fold(f->k, pt(cos(dirs[f->i]), sin(dirs[f->i])));
	double vx = e.x - o.x, vy = e.y - o.y, h[POLY_MAX], lo = 1e9, hi = -1e9;
	for (int j = 0; j < f->n; j++) {
		h[j] = f->pts[j].y * vx - f->pts[j].x * vy;
		lo = min2(lo, h[j]);
		hi = max2(hi, h[j]);
	}
	int m = (int)max2(1, jsround((hi - lo) / PITCH_PX));
	Pts lines = { 0 };             /* two points a line */
	for (int i = 1; i < m; i++) {
		double c = lerp(lo, hi, (double)i / m);
		Pt hit[2] = { { 0, 0 }, { 0, 0 } };
		int n = 0;
		for (int j = 0; j < f->n && n < 2; j++) {
			int g = (j + 1) % f->n;
			double a = h[j] - c, z = h[g] - c;
			if ((a < 0) != (z < 0)) hit[n++] = mix(f->pts[j], f->pts[g], a / (a - z));
		}
		if (n < 2) continue;
		int turn = (hit[1].x - hit[0].x) * vx + (hit[1].y - hit[0].y) * vy < 0;
		PUSH(&lines, hit[turn]);
		PUSH(&lines, hit[!turn]);
	}
	int n = lines.n / 2;
	r->frame = 1;
	if (!n) {
		r->start = r->end = at ? nearest(f->pts, f->n, *at) : 0;
		return;
	}
	int back = at && gap(lines.v[2 * (n - 1)], *at) < gap(lines.v[0], *at) - EPS;
	for (int i = 0; i < n; i++) {
		const Pt *l = &lines.v[2 * (back ? n - 1 - i : i)];
		PUSH(&r->pts, l[i % 2]);
		PUSH(&r->pts, l[1 - i % 2]);
	}
	r->start = nearest(f->pts, f->n, r->pts.v[0]);
	r->end = nearest(f->pts, f->n, last_of(&r->pts));
}
static Pts makeFacets(void)
{
	double last = 0;
	partition(0.05, 2, segA > 1 && size < 1.8 ? 4 : 3);
	for (int i = 0; i < polys.n; i++) {
		/* parallel to one of the long sides, and clearly unlike the face before */
		const Poly *q = &polys.p[i];
		double ok[POLY_MAX], most = -1, best = 0;
		int n = 0;
		for (int j = 0; j < q->n; j++) {
			Pt p = q->p[j], z = q->p[(j + 1) % q->n];
			if (gap(p, z) <= 25 * size) continue;
			double a = atan2(z.y - p.y, z.x - p.x), d = 1;
			if (i > 0) {
				d = fmod(fmod(a - last, M_PI) + M_PI, M_PI);
				d = min2(d, M_PI - d);
			}
			if (d > 0.45 + EPS) ok[n++] = a;
			if (d > most + EPS) {
				most = d;
				best = a;
			}
		}
		last = n ? pick(ok, n) : best;
		dirs[i] = last;
	}
	return fillPolys(facetFill);
}

/* ---- whirls: every side starts a little further along the one before ---- */
static int turns[20];
static double stride;
static void whirlFill(const Face *f, const Pt *at, Fill *r)
{
	typedef struct { Pt p; int j, up; } Corner;
	LIST(Corner) v = { 0 };        /* corners; from head on they are the polygon that is still empty */
	int n = f->n, s = at ? nearest(f->pts, n, *at) : 0, d = turns[f->i] ? 1 : n - 1, head = 0;
	for (int j = 0; j < n; j++) PUSH(&v, (Corner){ f->pts[(s + d * j) % n], j, -1 });
	while (v.n - head >= 3) {
		Pt p = v.v[head].p, q = v.v[head + 1].p;
		double l = gap(p, q);
		if (l < stride * 1.3) {        /* side too short: that corner goes */
			if (v.n - head == 3) break;
			head++;
			continue;
		}
		PUSH(&v, (Corner){ mix(p, q, stride / l), 0, head });
		head++;
	}
	for (int i = 0; i < v.n; i++) PUSH(&r->pts, v.v[i].p);
	int i = v.n - 1;
	while (v.v[i].up >= 0) {               /* back along the arm, through grooves that are there */
		i = v.v[i].up;
		PUSH(&r->pts, v.v[i].p);
	}
	r->start = s;
	r->end = (s + d * v.v[i].j) % n;
}
static Pts makeWhirls(void)
{
	partition(0.4, size < 1.3 ? 2 : 1, size < 1.3 ? 3 : size < 1.8 || segA > 1.2 ? 2 : 1);
	for (int i = 0; i < polys.n; i++) turns[i] = rnd() < 0.75 ? i % 2 : 1 - i % 2;
	stride = PITCH_PX * range(1.5, 1.9);
	Pts pts = fillPolys(whirlFill);
	rimLap(&pts);
	return pts;
}

/* ---- braid: bands of three tracks that lie over each other ---- */
/* A later band cuts through an earlier one and so seems to lie on top. */
typedef LIST(Pts) Rings;

static void ring(Rings *rings, const Pt *local, int n)
{
	Pts pts = { 0 };
	for (int k = 0; k < nSeg; k++)
		for (int i = 0; i < n; i++) {
			Pt p = fold(k, local[mirror && k % 2 ? n - 1 - i : i]);
			if (!pts.n || gap(p, last_of(&pts)) > 0.5) PUSH(&pts, p);
		}
	if (gap(pts.v[0], last_of(&pts)) < 0.5) pts.n--;
	PUSH(rings, pts);
}
static void zig(Rings *rings, double a, double z)
{
	if (mirror) ring(rings, (Pt[]){ polar(0, a), polar(segA, z) }, 2);
	else ring(rings, (Pt[]){ polar(0, a), polar(segA / 2, z), polar(segA, a) }, 3);
}
static int same_ring(const Pts *p, const Pts *q)
{
	if (p->n != q->n) return 0;
	for (int i = 0; i < p->n; i++) {
		int hit = 0;
		for (int j = 0; j < q->n && !hit; j++) hit = gap(p->v[i], q->v[j]) < 1;
		if (!hit) return 0;
	}
	return 1;
}
static Pt beside(const Pts *q, int i, double d)   /* corner i of the same ring, at distance d beside it */
{
	i %= q->n;
	Pt p = q->v[i], a = q->v[(i + q->n - 1) % q->n], z = q->v[(i + 1) % q->n];
	if (d == 0) return p;
	double l1 = gap(a, p), l2 = gap(p, z);
	double n1x = (p.y - a.y) / l1, n1y = (a.x - p.x) / l1, n2x = (z.y - p.y) / l2, n2y = (p.x - z.x) / l2;
	double m = d / max2(0.12, 1 + n1x * n2x + n1y * n2y);
	Pt o = pt(p.x + m * (n1x + n2x), p.y + m * (n1y + n2y));
	double h = len(o);
	return h > RP ? pt(o.x * RP / h, o.y * RP / h) : o;
}
static int cross(Pt p, Pt q, Pt a, Pt z, Pt *x)
{
	double dx = q.x - p.x, dy = q.y - p.y, ex = z.x - a.x, ey = z.y - a.y, den = dx * ey - dy * ex;
	if (fabs(den) < 1e-6) return 0;
	double t = ((a.x - p.x) * ey - (a.y - p.y) * ex) / den, u = ((a.x - p.x) * dy - (a.y - p.y) * dx) / den;
	if (!(t > -1e-6 && t < 1 + 1e-6 && u > -1e-6 && u < 1 + 1e-6)) return 0;
	*x = pt(p.x + dx * t, p.y + dy * t);
	return 1;
}
static void laps(const Pts *q, Pt entry, int seg, Pts *out)   /* the three tracks of a band */
{
	const double apart = 9 * size;
	int m = q->n;
	double l = gap(q->v[seg], q->v[(seg + 1) % m]), f = gap(q->v[seg], entry) / (l > 0 ? l : 1);
	for (int k = -1; k < 2; k++) {
		double d = k < 0 ? -apart : k > 0 ? 0 : apart;
		Pt e = mix(beside(q, seg, d), beside(q, seg + 1, d), f);
		PUSH(out, e);
		for (int i = 1; i <= m; i++) PUSH(out, beside(q, seg + i, d));
		PUSH(out, e);
	}
}
static Pts makeBraid(void)
{
	const double A = segA, RB = bak == BAK_VOL ? 0.8 * RP : RP;
	Rings rings = { 0 };
	/* radii from the outside in; each pair of bands swaps radius and so crosses */
	int levels = size < 1.3 ? rnd_int(2, 4) : size < 1.8 ? rnd_int(2, 3) : nSeg > 6 ? 1 : 2;
	double r[6] = { 0.93 * RB };
	for (int i = 0; i < levels; i++) r[i + 1] = r[i] * (size < 1.3 ? range(0.52, 0.72) : range(0.44, 0.6));
	if (nSeg > 6) {                                /* a star polygon across several segments */
		int k = rnd_int(2, nSeg / 2 - 1), c = nSeg, z = k;
		double turn = rnd() < 0.5 ? 0 : A / 2;
		while (z) {                            /* greatest common divisor: that many separate rings */
			int t = c % z;
			c = z;
			z = t;
		}
		for (int s = 0; s < c; s++) {
			Pts q = { 0 };
			for (int i = 0; i < nSeg / c; i++) PUSH(&q, place(polar(turn + (s + i * k) * A, r[0])));
			PUSH(&rings, q);
		}
	} else if (mirror) {
		ring(&rings, (Pt[]){ polar(0, r[0]), polar(A * 0.5, r[1]), polar(A, r[0]) }, 3);
	} else {
		zig(&rings, r[0], r[1]);
	}
	for (int i = 0; i < levels; i++) {
		if (A > 1 && mirror) {
			double m = A * PICK(0.25, 0.33, 0.5, 0.67, 0.75);
			ring(&rings, (Pt[]){ polar(0, r[i]), polar(m, r[i + 1]), polar(A, r[i]) }, 3);
			ring(&rings, (Pt[]){ polar(0, r[i + 1]), polar(m, r[i]), polar(A, r[i + 1]) }, 3);
		} else {
			zig(&rings, r[i], r[i + 1]);
			zig(&rings, r[i + 1], r[i]);
		}
	}
	for (int i = rings.n - 1; i > 0; i--)
		for (int j = 0; j < i; j++)
			if (same_ring(&rings.v[j], &rings.v[i])) {
				memmove(rings.v + i, rings.v + i + 1, (rings.n - i - 1) * sizeof *rings.v);
				rings.n--;
				break;
			}

	/* After three laps the ball rides the middle track to a crossing with a next band. */
	typedef struct { int cur, seg; Pt entry; Pts ride; } Leg;
	LIST(Leg) trail = { 0 };
	Pts out = { 0 };
	char *done = scratch_get(rings.n);
	int left = rings.n - 1, cur = 0, seg = 0;
	Pt entry = rings.v[0].v[0];
	laps(&rings.v[0], entry, 0, &out);
	done[0] = 1;
	while (left) {
		const Pts *q = &rings.v[cur];
		Pts ride = { 0 };
		Pt hx = { 0, 0 };
		int m = q->n, hit = 0, ho = 0, hj = 0;
		for (int i = 0; i <= m && !hit; i++) {
			Pt p = i ? q->v[(seg + i) % m] : entry, z = i == m ? entry : q->v[(seg + i + 1) % m], x;
			for (int o = 0; o < rings.n; o++) {
				if (done[o]) continue;
				const Pts *w = &rings.v[o];
				for (int j = 0; j < w->n; j++)
					if (cross(p, z, w->v[j], w->v[(j + 1) % w->n], &x) && (!hit || gap(p, x) < gap(p, hx) - EPS)) {
						hit = 1;
						hx = x;
						ho = o;
						hj = j;
					}
			}
			PUSH(&ride, hit ? hx : z);
		}
		if (hit) {
			PUSH(&trail, (Leg){ cur, seg, entry, ride });
			for (int i = 0; i < ride.n; i++) PUSH(&out, ride.v[i]);
			cur = ho;
			entry = hx;
			seg = hj;
			laps(&rings.v[cur], entry, seg, &out);
			done[cur] = 1;
			left--;
		} else if (trail.n) {                  /* nothing crosses here any more: back to the band before */
			const Leg *t = &trail.v[--trail.n];
			for (int i = t->ride.n - 1; i >= 0; i--) PUSH(&out, t->ride.v[i]);
			PUSH(&out, t->entry);
			cur = t->cur;
			entry = t->entry;
			seg = t->seg;
		} else {
			break;
		}
	}
	return out;
}

/* ---- crystal: branches that grow until they get too close to another ---- */
static double toSeg(Pt p, Pt a, Pt z)      /* distance from p to the line a-z */
{
	double dx = z.x - a.x, dy = z.y - a.y, l = dx * dx + dy * dy;
	double t = max2(0, min2(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / (l > 0 ? l : 1)));
	return gap(p, pt(a.x + dx * t, a.y + dy * t));
}
typedef struct { Pt a, z; double ang, c, s, len; Doubles *at; } Seg;   /* at: where its branches spring */
static LIST(Seg) segs;
static double room, branchB;               /* room between branches; the angle they make */

static void seg_new(Pt a, double ang, double l, Doubles *at)
{
	double c = cos(ang), s = sin(ang);
	PUSH(&segs, (Seg){ a, pt(a.x + c * l, a.y + s * l), ang, c, s, l, at });
}
static Pt on(int s, double t) { return pt(segs.v[s].a.x + segs.v[s].c * t, segs.v[s].a.y + segs.v[s].s * t); }

/* How long can a branch get before it is too close to something else? 0 = nothing fits here. */
static double space(int parent, double t, double ang, double want)
{
	Pt a = on(parent, t);
	double c = cos(ang), s = sin(ang), sinA = sin(segA), cosA = cos(segA), before = 0, good = 0;
	for (double l = 3; l <= want; l += 3) {
		Pt p = pt(a.x + c * l, a.y + s * l);
		double e = min2(p.y, p.x * sinA - p.y * cosA) * (mirror ? 2 : 1), near = min2(room, l + room * 0.75) - EPS;
		if (len(p) > RP * 0.97 || (e < room - EPS && e < before - EPS)) break;
		before = e;
		int hit = 0;
		for (int i = 0; i < segs.n && !hit; i++) hit = i != parent && toSeg(p, segs.v[i].a, segs.v[i].z) < near;
		if (hit) break;
		good = l;
	}
	return good < room * 0.8 ? 0 : good;
}
static int grow(int parent, double t, double ang, double want)   /* the new branch, or -1 */
{
	Doubles *at = segs.v[parent].at;
	for (int i = 0; i < at->n; i++)
		if (fabs(at->v[i] - t) < 2) {          /* almost the same point: spring together */
			t = at->v[i];
			break;
		}
	double l = space(parent, t, ang, want);
	if (l == 0) return -1;
	Pt a = on(parent, t);
	PUSH(at, t);
	seg_new(a, ang, l, scratch_get(sizeof(Doubles)));
	return segs.n - 1;
}
static void branch(int s, int side, double most, double pitch, double f, double ph, double least)
{
	Ints made = { 0 };
	double l = segs.v[s].len, ang = segs.v[s].ang;
	for (double t = l - room * range(1, 2); t > room * 1.6 / sin(segA); t -= pitch) {
		double u = t / l, want = most * (least + (1 - least) * (0.5 + 0.5 * sin(f * TAU * u + ph))) * min2(1, (1 - u) * 2.6 + 0.12);
		int c = grow(s, t, ang + side * branchB, want);
		if (c >= 0) PUSH(&made, c);
	}
	for (int i = 0; i < made.n; i++) {
		int c = made.v[i];
		for (double t = room * 1.4; t < segs.v[c].len - 4; t += room * 1.25)
			for (int q = 1; q >= -1; q -= 2) grow(c, t, segs.v[c].ang + q * branchB, room * range(1.7, 1.8));
	}
}
typedef struct { Pt a, z; } Edge;
typedef LIST(Edge) Edges;
static Pts aroundTree(const Edges *edges, double d);

static int lastRide;
static Pts makeCrystal(void)
{
	const double A = segA;
	double d = rnd() < (size < 1.3 ? 0.3 : 0.75) ? 0 : 4.6 * size;
	branchB = (nSeg % 3 ? 45 : 60) * M_PI / 180;
	room = (d > 0 ? 20 : 13.5) * size;
	segs.v = NULL;
	segs.n = segs.cap = 0;
	/* stems on both edges; when turning, the second is the next segment's first */
	Doubles *at = scratch_get(sizeof *at);
	seg_new(pt(0, 0), 0, RP * 0.97, at);
	if (mirror) seg_new(pt(0, 0), A, RP * range(0.9, 0.97), scratch_get(sizeof *at));
	else seg_new(pt(0, 0), A, RP * 0.97, at);
	double pitch = room * range(1.3, 2.4) / sin(branchB), f = range(0.8, 2.2), ph = rnd() * TAU, least = range(0.35, 0.7);
	branch(0, 1, RP * 0.75, pitch, f, ph, least);
	branch(1, -1, RP * 0.6, pitch, f, ph, least);
	/* keep filling the emptiest spot with the branch that gets furthest into it,
	 * until there is no large empty space left */
	typedef struct { Pt p; double bare; } Spot;
	LIST(Spot) spots = { 0 };
	for (double r = room; r < RP * 0.93; r += room / 2) {
		int n = (int)max2(1, jsround(A * r / room * 2));
		for (int i = 0; i <= n; i++) PUSH(&spots, (Spot){ polar(A * i / n, r), 1e9 });
	}
	for (int i = 0, seen = 0; i < 150; i++) {
		for (; seen < segs.n; seen++)
			for (int j = 0; j < spots.n; j++)
				spots.v[j].bare = min2(spots.v[j].bare, toSeg(spots.v[j].p, segs.v[seen].a, segs.v[seen].z));
		Spot *spot = spots.v;
		for (int j = 0; j < spots.n; j++)
			if (spots.v[j].bare > spot->bare + EPS) spot = &spots.v[j];
		if (spot->bare < room * 1.2) break;
		double near = spot->bare * 0.8, bt = 0, ba = 0, bl = 0;
		int bs = -1;
		for (int s = 0; s < segs.n; s++)
			for (int q = 1; q >= -1; q -= 2) {
				if ((s == 0 && q < 0) || (s == 1 && q > 0)) continue;
				double ang = segs.v[s].ang + q * branchB, c = cos(ang), z = sin(ang);
				for (double t = room; t < segs.v[s].len; t += room / 3) {
					Pt a = on(s, t);
					if (toSeg(spot->p, a, pt(a.x + c * RP, a.y + z * RP)) > room) continue;
					double l = space(s, t, ang, gap(a, spot->p) + room * 2);
					if (l == 0) continue;
					double h = toSeg(spot->p, a, pt(a.x + c * l, a.y + z * l));
					if (h < near - EPS) {
						near = h;
						bs = s;
						bt = t;
						ba = ang;
						bl = l;
					}
				}
			}
		if (bs < 0 || grow(bs, bt, ba, bl) < 0) spot->bare = 0;   /* nothing fits here any more */
	}
	Edges edges = { 0 };
	for (int s = 0; s < segs.n; s++) {             /* in order along the branch */
		Doubles *l = segs.v[s].at;
		for (int i = 1; i < l->n; i++) {
			double t = l->v[i];
			int j = i;
			for (; j > 0 && l->v[j - 1] > t; j--) l->v[j] = l->v[j - 1];
			l->v[j] = t;
		}
	}
	for (int k = 0; k < nSeg; k++)
		for (int s = 0; s < segs.n; s++) {
			if (s == 1 && !mirror) continue;
			const Doubles *l = segs.v[s].at;
			double from = 0;
			for (int i = 0; i <= l->n; i++) {
				double to = i < l->n ? l->v[i] : segs.v[s].len;
				if (to - from > 0.5) PUSH(&edges, (Edge){ fold(k, on(s, from)), fold(k, on(s, to)) });
				from = to;
			}
		}
	Pts pts = aroundTree(&edges, d);
	/* When turning, the side branches are on one side of a stem: there or back
	 * the ball rides it without detours. Make that the last time, for a clean groove. */
	lastRide = d == 0 && !mirror;
	if (lastRide && hand > 0) reverse(&pts);
	return pts;
}

/*
 * Walks around a tree at distance d, as one closed line; with d = 0 the ball
 * rides every branch there and back through the same track.
 */
#define CELLS 128                          /* of 16 pixels, around the middle */
typedef struct { int v; double a; } Out;
typedef struct { Pt p; LIST(Out) to; int next; } TreeNode;
typedef struct { TreeNode *v; int n, cap; int head[CELLS][CELLS]; } Tree;

static int cell(double v)
{
	int c = (int)floor(v / 16) + CELLS / 2;
	return c < 0 ? 0 : c >= CELLS ? CELLS - 1 : c;
}
static int tree_node(Tree *t, Pt p)
{
	for (int y = cell(p.y - 0.2); y <= cell(p.y + 0.2); y++)
		for (int x = cell(p.x - 0.2); x <= cell(p.x + 0.2); x++)
			for (int i = t->head[y][x]; i; i = t->v[i - 1].next)   /* index + 1, 0 = none */
				if (fabs(t->v[i - 1].p.x - p.x) < 0.2 && fabs(t->v[i - 1].p.y - p.y) < 0.2) return i - 1;
	PUSH(t, (TreeNode){ .p = p });
	int *at = &t->head[cell(p.y)][cell(p.x)];
	while (*at) at = &t->v[*at - 1].next;
	*at = t->n;
	return t->n - 1;
}
static void tree_link(Tree *t, int u, int v)       /* in order of angle */
{
	Out o = { v, atan2(t->v[v].p.y - t->v[u].p.y, t->v[v].p.x - t->v[u].p.x) };
	PUSH(&t->v[u].to, o);
	Out *l = t->v[u].to.v;
	int j = t->v[u].to.n - 1;
	for (; j > 0 && l[j - 1].a > o.a; j--) l[j] = l[j - 1];
	l[j] = o;
}
static Pts aroundTree(const Edges *edges, double d)
{
	Tree *t = scratch_get(sizeof *t);
	Pts pts = { 0 };
	for (int i = 0; i < edges->n; i++) {
		int u = tree_node(t, edges->v[i].a), v = tree_node(t, edges->v[i].z), known = u == v;
		for (int j = 0; j < t->v[u].to.n && !known; j++) known = t->v[u].to.v[j].v == v;
		if (known) continue;
		tree_link(t, u, v);
		tree_link(t, v, u);
	}
	int first = -1;
	for (int i = 0; i < t->n; i++)
		if (t->v[i].to.n == 1 && (first < 0 || len(t->v[i].p) > len(t->v[first].p) + EPS)) first = i;
	if (first < 0) {                           /* no tree has no ends; but never walk into nothing */
		PUSH(&pts, pt(0, 0));
		return pts;
	}
	int u = first, v0 = t->v[first].to.v[0].v, v = v0;
	for (int guard = 100000; guard > 0; guard--) {
		const TreeNode *n = &t->v[v];
		int i = 0;
		while (i < n->to.n - 1 && n->to.v[i].v != u) i++;
		int w = n->to.v[(i + 1) % n->to.n].v;
		Pt p = t->v[u].p, q = n->p, z = t->v[w].p;
		double l1 = gap(p, q), ex = (q.x - p.x) / l1, ey = (q.y - p.y) / l1;
		if (d == 0) {
			PUSH(&pts, q);
		} else if (w == u) {
			PUSH(&pts, pt(q.x + d * (ex + ey), q.y + d * (ey - ex)));
			PUSH(&pts, pt(q.x + d * (ex - ey), q.y + d * (ey + ex)));
		} else {
			double l2 = gap(q, z), nx = (z.y - q.y) / l2, ny = -(z.x - q.x) / l2, m = d / max2(0.15, 1 + ey * nx - ex * ny);
			PUSH(&pts, pt(q.x + m * (ey + nx), q.y + m * (ny - ex)));
		}
		u = v;
		v = w;
		if (u == first && v == v0) break;
	}
	return pts;
}

/* ---- a whole pattern ---- */
static void startPath(void)
{
	pathOn = 1;
	pathAt = 0;
	outside = 0;
	edgeLeft = 0;
	ix = bx - CX;
	iy = by - CY;
}
static Pt spin(Pt p, int k)            /* k segments further round */
{
	if (!k) return p;
	double c = cos(k * segA), s = sin(k * segA);
	return pt(p.x * c - p.y * s, p.x * s + p.y * c);
}
static void newKaleidoscope(void)
{
	nSeg = (int)PICK(4, 6, 8, 12);             /* segments of 90, 60, 45 or 30 degrees */
	segA = TAU / nSeg;
	mirror = rnd() < 0.5;
	tilt = rnd() < 0.5 ? -M_PI / 2 : rnd() * TAU;   /* upright, or turned any way */
	hand = rnd() < 0.5 ? 1 : -1;
	Pts pts = form == 1 ? makeStar() : form == 2 ? makeFacets() : form == 3 ? makeWhirls() : form == 4 ? makeBraid() : makeCrystal();
	Pt ball = pt(bx - CX, by - CY);
	double r = len(ball);
	int near = nearCentre(), s = 0, k = 0;
	if (form < 4) {                            /* from the inside out or back: start at the ball's end */
		if (fabs(len(last_of(&pts)) - r) < fabs(len(pts.v[0]) - r) - EPS) reverse(&pts);
	} else if (form == 5) {                    /* a closed line: start in the middle or at a tip near the rim */
		for (int i = 1; i < pts.n; i++) {
			double p = len(pts.v[i]), q = len(pts.v[s]);
			if (near ? p < q - EPS : p > q + EPS) s = i;
		}
	}
	/* turn the whole by a number of segments, so that it starts as near the ball as it can */
	for (int i = 1; i < nSeg; i++)
		if (gap(spin(pts.v[s], i), ball) < gap(spin(pts.v[s], k), ball) - EPS) k = i;
	path_n = 0;
	for (int i = 0; i < pts.n; i++) add(spin(pts.v[(s + i) % pts.n], k));
	if (form == 5) {
		add(spin(pts.v[s], k));
		if (!near && lastRide) add(pt(0, 0));   /* the stem it started on, once more in full */
	}
	scratch_free();
	startPath();
}

/* The edge of the screen as one line: s runs clockwise from the top left. */
static double edgeAt(double x, double y)
{
	double l = x + HX, r = HX - x, t = y + HY, o = HY - y, m = min2(min2(l, r), min2(t, o));
	if (m == t) return l;
	if (m == r) return 2 * HX + t;
	if (m == o) return 2 * HX + 2 * HY + r;
	return 4 * HX + 2 * HY + o;
}
static Pt edgePoint(double s)
{
	double all = 4 * HX + 4 * HY;
	if (s < 0) s += all;
	if (s >= all) s -= all;
	if (s < 2 * HX) return pt(s - HX, -HY);
	s -= 2 * HX;
	if (s < 2 * HY) return pt(HX, s - HY);
	s -= 2 * HY;
	if (s < 2 * HX) return pt(HX - s, HY);
	return pt(-HX, HY - (s - 2 * HX));
}

/*
 * One step along the path. Where the path is outside a full-screen bowl, the
 * ball skips that part and follows the edge to where the path comes back.
 * Returns the distance travelled, or -1 at the end.
 */
static double pathStep(void)
{
	for (;;) {
		double x, y;
		if (edgeLeft > 0) {
			double go = min2(1, edgeLeft);
			edgeS += edgeDir * go;
			edgeLeft -= go;
			Pt p = edgePoint(edgeS);
			x = p.x;
			y = p.y;
		} else {
			if (pathAt >= path_n) return -1;
			Pt q = path[pathAt];
			double dx = q.x - ix, dy = q.y - iy, d = sqrt(dx * dx + dy * dy);
			if (d < 1e-6) {
				pathAt++;
				continue;
			}
			if (d <= 1) {
				ix = q.x;
				iy = q.y;
				pathAt++;
			} else {
				ix += dx / d;
				iy += dy / d;
			}
			if (bak == BAK_VOL) {
				if (fabs(ix) > HX + EPS || fabs(iy) > HY + EPS) {
					outside = 1;
					continue;
				}
				if (outside) {
					outside = 0;
					double all = 4 * HX + 4 * HY, from = edgeAt(bx - CX, by - CY), way = edgeAt(ix, iy) - from;
					if (way < 0) way += all;
					edgeS = from;
					edgeDir = way <= all / 2 + EPS ? 1 : -1;
					edgeLeft = way <= all / 2 + EPS ? way : all - way;
					if (edgeLeft > 0) continue;
				}
			}
			x = ix;
			y = iy;
		}
		x += CX;
		y += CY;
		double mx = x - bx, my = y - by, dist = sqrt(mx * mx + my * my);
		if (dist > 0.05) {
			ux = mx / dist;
			uy = my / dist;
		}
		bx = x;
		by = y;
		ride(dist);
		stamp(bx, by, ux, uy);
		return dist;
	}
}

/* ---------- 1. generator: waves and loops ---------- */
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
static void posAt(double th, double bb);
static double ox = CX, oy = CY;
static void newScene(void)
{
	sceneNo++;
	int from = form;                           /* after a kaleidoscope the ball isn't in place yet */
	form = chooseForm();
	lastForm = form;
	travelled = 0;
	if (form) {
		newKaleidoscope();
		return;
	}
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
	if (from) {                               /* first ride to where the spiral starts */
		posAt(theta, b);
		path_n = 0;
		add(pt(ox - CX, oy - CY));
		startPath();
	}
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
	if (pathOn) {
		double d = pathStep();
		if (d >= 0) {
			travelled += d;
			return d;
		}
		pathOn = 0;
		if (form) {                       /* done: from here a spiral can go to the middle or the rim */
			theta = atan2(by - CY, bx - CX);
			b = nearCentre() ? 0 : 1;
			newScene();
			return 0;
		}
	}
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
	ride(dist);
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
		for (int i = 0; i < KINDS; i++) {
			char k[64];
			if (i < 3 && sscanf(line, "light=%63s", k) == 1 && !have_light && !strcmp(k, LIGHT_NAMES[i])) light = i;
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

/* ---------- input: keyboards, the frame's own buttons, its motion sensor ---------- */
#define MAX_KBD 16
static int kbd[MAX_KBD], nkbd;
static char kbd_name[MAX_KBD][32];
static int motion_on = -1;   /* the motion sensor's switch; -1: no sensor */

static int has_bit(const unsigned long *bits, int b)
{
	return !!(bits[b / (8 * sizeof(long))] & (1UL << (b % (8 * sizeof(long)))));
}

/*
 * What is opened: a keyboard (it has Esc), the Pix-Star's seven buttons (the
 * gpio-keys of its DT: they have OK) and its motion sensor (a gpio-keys switch,
 * SW_FRONT_PROXIMITY). Anything else, the power button too, is left alone.
 */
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
		unsigned long keys[KEY_MAX / (8 * sizeof(long)) + 1] = { 0 }, sw[SW_MAX / (8 * sizeof(long)) + 1] = { 0 };
		int kb = 0, buttons = 0, sensor = 0;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0) {
			kb = has_bit(keys, KEY_ESC);
			buttons = has_bit(keys, KEY_OK);
		}
		if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof sw), sw) >= 0 && has_bit(sw, SW_FRONT_PROXIMITY)) {
			memset(sw, 0, sizeof sw);
			sensor = ioctl(fd, EVIOCGSW(sizeof sw), sw) >= 0;
			if (sensor) motion_on = has_bit(sw, SW_FRONT_PROXIMITY);
		}
		if (kb)
			fprintf(stderr, "zandtafel: keyboard %s: H shows the keys, Esc stops\n", path);
		else if (buttons)
			fprintf(stderr, "zandtafel: the frame's buttons %s\n", path);
		else if (sensor)
			fprintf(stderr, "zandtafel: motion sensor %s, now %s\n", path, motion_on ? "on" : "off");
		else {
			close(fd);
			fd = -1;   /* remembered all the same, so it isn't opened again */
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
	"P        patronen: gemengd, golven,\n"
	"         lussen, kaleidoscoop\n"
	"R        opnieuw harken\n"
	"H        dit overzicht";

/*
 * The frame's own buttons, in their order on its top edge, left to right.
 * The font has no ↩ or ☰, so those two are words. Shown when someone comes
 * by after a quiet while (motion()).
 */
static const char BUTTONS[] =
	"De knoppen bovenop, van links naar rechts\n"
	"\n"
	"↓ ↑     donkerder / helderder\n"
	"‹ ›     langzamer / sneller\n"
	"terug   opnieuw harken\n"
	"menu    patronen: gemengd, golven,\n"
	"        lussen, kaleidoscoop\n"
	"OK      licht: warm, maan, amber";
#define BUTTONS_SECS 12.0
#define MOTION_QUIET 300.0   /* seconds without motion before the next shows the buttons */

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
	case KEY_OK:     /* the frame's OK button */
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
	case KEY_MENU:   /* the frame's menu button */
		kind = kind < KIND_KEYS ? (kind + 1) % KIND_KEYS : 0;
		osd_show(t, 3, 0, "patronen: %s  (vanaf het volgende)", KIND_NAMES[kind]);
		settings_changed(t);
		break;
	case KEY_R:
	case KEY_BACK:   /* the frame's back button */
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

/*
 * The motion sensor's switch. Someone coming by after MOTION_QUIET seconds
 * without motion gets the buttons on the screen, unless a box is up already.
 * The screen itself stays as it is.
 */
static double motion_off_at = -1e9;   /* when the sensor last went off */

static void motion(int on, double t)
{
	if (on && motion_on == 0 && t - motion_off_at >= MOTION_QUIET && !osd_on) {
		osd_show(t, BUTTONS_SECS, 1, "%s", BUTTONS);
		if (motion_off_at < 0)
			fprintf(stderr, "zandtafel: motion, the first since the start: the buttons on the screen\n");
		else
			fprintf(stderr, "zandtafel: motion after %.0f s without: the buttons on the screen\n",
				t - motion_off_at);
	}
	if (!on && motion_on == 1) motion_off_at = t;
	motion_on = on;
}

/* Every device's pending events. Returns 1 when one of them was Esc. */
static int kbd_poll(double t)
{
	struct input_event ev;
	for (int i = 0; i < nkbd; i++) {
		if (kbd[i] < 0) continue;
		ssize_t n;
		while ((n = read(kbd[i], &ev, sizeof ev)) == sizeof ev) {
			if (ev.type == EV_KEY && ev.value >= 1 && handle_key(ev.code, ev.value == 2, t))
				return 1;
			if (ev.type == EV_SW && ev.code == SW_FRONT_PROXIMITY)
				motion(ev.value != 0, t);
		}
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
		else if (!strcmp(a, "--kind")) { kind = find_name(KIND_NAMES, KINDS, v, "kind"); have_kind = 1; i++; }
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
			fprintf(stderr, "usage: zandtafel [--seed N] [--speed PX_PER_S] [--bak rond|vol] [--kind KIND]\n"
					"                 KIND: gemengd|golven|lussen|kaleidoscoop|ster|facetten|wervels|vlecht|kristal\n"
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
