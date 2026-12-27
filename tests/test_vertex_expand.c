// aot_expand_vertex (Adreno path) against a line-by-line transcription of
// vs_main in rendering_webgpu.c, on random transforms, targets and fills.
#include <stdio.h>
#include <stdlib.h>
#include "aot_vertex.h"

typedef double M4[16];
static void mm(const double* a, const double* b, double* o)
{
	for (int c = 0; c < 4; c++) for (int r = 0; r < 4; r++) {
		double s = 0; for (int k = 0; k < 4; k++) s += a[k * 4 + r] * b[c * 4 + k];
		o[c * 4 + r] = s;
	}
}
static void mv(const double* a, const double* v, double* o)
{
	for (int r = 0; r < 4; r++) { o[r] = 0; for (int k = 0; k < 4; k++) o[r] += a[k * 4 + r] * v[k]; }
}
typedef struct { double pos[4], args[4]; uint32_t type, id, pool; } Ref;

static void reference(const AotVertexTables* t, const uint32_t in[4], const float* xf, const float* st, Ref* o)
{
	float fx, fy; memcpy(&fx, in, 4); memcpy(&fy, in + 1, 4);
	M4 T, S, lm; for (int i = 0; i < 16; i++) { T[i] = xf[i]; S[i] = st[i]; }
	double pos[4] = { fx, fy, 0, 1 };
	uint32_t sx = in[2], spread = (sx >> 8) & 3, lin = (sx >> 10) & 1, upper = in[3] >> 16;
	o->type = sx & 0xFF; o->id = in[3] & 0xFFFF; o->pool = AOT_NO_POOL;
	double w = S[8], h = S[9], snap = S[11], eps = S[10];
	double ey = ((sx & 0x10000) || T[10] > 1.5) ? 0 : fabs(eps);
	double ex = (eps < 0 && !(sx & 0x20000)) ? ey : 0;
	S[8] = S[9] = S[11] = 0; S[10] = 1;
	mm(S, T, lm); mv(lm, pos, o->pos);
	double paint[4]; memcpy(paint, pos, sizeof(paint));
	if (w > 0) {
		double p[4]; memcpy(p, o->pos, sizeof(p));
		double dx = (p[0] / p[3] * .5 + .5) * w, dy = (.5 - p[1] / p[3] * .5) * h, qx = dx, qy = dy;
		if ((o->type & 0xF0) != 0x40 && !(sx & 0x1000) && T[11] == 0) {
			qx = dx + ex; qy = fmin(dy + ey, ceil(dy + ey - .5)) + .5;
			o->pos[0] = (qx / w * 2 - 1) * p[3]; o->pos[1] = (1 - qy / h * 2) * p[3];
		}
		double a00 = lm[0] * .5 * w, a10 = -lm[1] * .5 * h, a01 = lm[4] * .5 * w, a11 = -lm[5] * .5 * h;
		double det = a00 * a11 - a01 * a10;
		if ((sx & 0x8000) && a10 == 0 && a01 == 0 && a00 > 0 && a11 > 0) {
			qx = (sx & 0x2000) ? ceil(dx - .001) + 1 : floor(dx + .001);
			qy = (sx & 0x4000) ? ceil(dy - .001) + 1 : floor(dy + .001);
			o->pos[0] = (qx / w * 2 - 1) * p[3]; o->pos[1] = (1 - qy / h * 2) * p[3];
		}
		if (fabs(det) > 1e-12) {
			double z[4] = { 0, 0, 0, 1 }, o4[4]; mv(lm, z, o4);
			double ox = (o4[0] / o4[3] * .5 + .5) * w, oy = (.5 - o4[1] / o4[3] * .5) * h;
			double gx = (qx - dx - .5 - snap * (ceil(ox - .5) - ox)) * p[3];
			double gy = (qy - dy - .5 - snap * (ceil(oy - .5) - oy)) * p[3];
			double ux = (qx - dx) * p[3], uy = (qy - dy) * p[3];
			paint[0] = pos[0] + (a11 * gx - a01 * gy) / det; paint[1] = pos[1] + (a00 * gy - a10 * gx) / det;
			double nx = pos[0] + (a11 * ux - a01 * uy) / det;
			pos[1] = pos[1] + (a00 * uy - a10 * ux) / det; pos[0] = nx;
		}
	}
	memset(o->args, 0, sizeof(o->args));
	double im[16], g[4];
	if (o->type == 0) {
		const float* c = o->id >= t->color_dynamic_base ? t->color_dynamic + (o->id - t->color_dynamic_base) * 4
		                                               : t->color_static + o->id * 4;
		for (int i = 0; i < 4; i++) o->args[i] = c[i];
	} else if ((o->type & 0xF0) == 0x10) {
		for (int i = 0; i < 16; i++) im[i] = t->inv[o->id * 16 + i];
		mv(im, paint, g);
		if (spread) { g[0] += (.5 - im[12]) / 256; g[1] += (.5 - im[13]) / 256; }
		o->args[0] = g[0]; o->args[1] = g[1];
		if (o->type == 0x13) o->args[2] = fmin(fmax((upper - 32768.) / 16384., -.98), .98);
		o->args[3] = spread + lin * 4.;
	} else if ((o->type & 0xF0) == 0x40) {
		for (int i = 0; i < 16; i++) im[i] = t->inv[upper * 16 + i];
		mv(im, pos, g);
		const uint32_t* s = t->slots + o->id * 8;
		o->pool = s[4]; o->id = s[5] & 0xFFFF; o->type |= (sx >> 3) & 0x100;
		if (!(o->type & 1)) { o->args[0] = g[0] / s[0]; o->args[1] = g[1] / s[1]; o->args[2] = (double)s[0] / s[2]; o->args[3] = (double)s[1] / s[3]; }
		else if (o->type & 0x100) { o->args[0] = g[0] / s[2]; o->args[1] = g[1] / s[3]; o->args[2] = (double)s[0] / s[2]; o->args[3] = (double)s[1] / s[3]; }
		else { o->args[0] = g[0] / s[2]; o->args[1] = g[1] / s[3]; o->args[2] = o->args[3] = 1; }
	}
}

static double rnd(double a, double b) { return a + (b - a) * (rand() / (double)RAND_MAX); }
static int near(double a, double b, double tol) { return fabs(a - b) <= tol * (1 + fabs(b)); }

int main(void)
{
	enum { COLORS = 16, INV = 32, SLOTS = 24, CASES = 200000 };
	static float cs[COLORS * 4], cd[COLORS * 4], inv[INV * 16]; static uint32_t slots[SLOTS * 8];
	srand(7);
	for (int i = 0; i < COLORS * 4; i++) { cs[i] = (float)rnd(0, 1); cd[i] = (float)rnd(0, 1); }
	for (int i = 0; i < INV; i++) {
		float* m = inv + i * 16; m[10] = m[15] = 1;
		m[0] = (float)rnd(-.01, .01); m[1] = (float)rnd(-.01, .01); m[4] = (float)rnd(-.01, .01); m[5] = (float)rnd(-.01, .01);
		m[12] = (float)rnd(-2, 2); m[13] = (float)rnd(-2, 2);
	}
	for (int i = 0; i < SLOTS; i++) {
		uint32_t* s = slots + i * 8; s[0] = 1 + rand() % 500; s[1] = 1 + rand() % 500;
		s[2] = s[0] + rand() % 300; s[3] = s[1] + rand() % 300; s[4] = i % 12; s[5] = i;
	}
	AotVertexTables t = { cs, COLORS, cd, COLORS, COLORS, inv, INV, slots, SLOTS, 8 };
	const uint32_t types[] = { 0x00, 0x10, 0x12, 0x13, 0x40, 0x41, 0x42, 0x43 };
	int failed = 0, compared = 0, ties = 0;
	for (int n = 0; n < CASES; n++) {
		float stage[16] = { 2.f / 28000, 0, 0, 0, 0, -2.f / 12000, 0, 0, 0, 0, 0, 0, -1, 1, 0, 1 };
		if (n % 8) { stage[8] = 1490; stage[9] = 670; stage[10] = -1.f / 256; stage[11] = (float)(n & 1); }
		else stage[10] = 1;
		float xf[16] = { 0 }, cx[20]; xf[15] = 1; xf[10] = n % 11 ? 1 : 2; xf[11] = n % 13 ? 0 : 1;
		xf[0] = (float)rnd(.2, 3); xf[5] = (float)rnd(.2, 3);
		if (n % 3) { xf[1] = (float)rnd(-1, 1); xf[4] = (float)rnd(-1, 1); }
		xf[12] = (float)rnd(-3000, 28000); xf[13] = (float)rnd(-3000, 12000);
		for (int i = 0; i < 20; i++) cx[i] = (float)rnd(-1, 1);
		uint32_t type = types[rand() % 8], v[4]; float x = (float)rnd(-4000, 4000), y = (float)rnd(-4000, 4000);
		memcpy(v, &x, 4); memcpy(v + 1, &y, 4);
		v[2] = type | ((uint32_t)(rand() % 3) << 8) | ((uint32_t)(rand() & 1) << 10) | ((uint32_t)(rand() & 1) << 11);
		if (type == 0 && n % 5 == 0) v[2] |= 0x8000u | ((uint32_t)(rand() % 4) << 13);
		if (n % 7 == 0) v[2] |= (uint32_t)(1 + rand() % 3) << 16;
		if (n % 17 == 0) v[2] |= 0x1000u;
		uint32_t id = type == 0 ? rand() % (2 * COLORS) : (type & 0xF0) == 0x10 ? rand() % INV : rand() % SLOTS;
		v[3] = id | ((type & 0xF0) == 0x40 ? (uint32_t)(rand() % INV) << 16 : (uint32_t)(rand() % 65536) << 16);
		Ref r; reference(&t, v, xf, stage, &r);
		AotVertex o; aot_expand_vertex(&t, v, xf, cx, stage, &o);
		// Exactly on a pixel edge, float and double may round apart by one pixel.
		int ok = near(o.pos[0], r.pos[0], 2e-5) && near(o.pos[1], r.pos[1], 2e-5);
		for (int i = 0; i < 4; i++) ok &= near(o.args[i], r.args[i], 2e-3);
		if (!ok && fabs(o.pos[0] - r.pos[0]) < 2.02 * 2 / 1490 && fabs(o.pos[1] - r.pos[1]) < 2.02 * 2 / 670) { ties++; ok = 1; }
		ok &= (o.style[0] & 0x1FFu) == r.type && o.style[1] == r.id && aot_vertex_pool(&t, v) == r.pool;
		ok &= ((o.style[0] & 0x200u) != 0) == (r.pool < 8);
		for (int i = 0; i < 4; i++) ok &= o.mult[i] == cx[i * 5] && o.add[i] == cx[16 + i];
		compared++;
		if (!ok && failed++ < 5) printf("case %d type %x: pos %g %g want %g %g args %g %g %g %g want %g %g %g %g\n", n, type,
			o.pos[0], o.pos[1], r.pos[0], r.pos[1], o.args[0], o.args[1], o.args[2], o.args[3], r.args[0], r.args[1], r.args[2], r.args[3]);
	}
	if (ties * 200 > compared) { printf("too many rounding differences: %d\n", ties); failed++; }

	// Splitting by texture must keep every vertex, in order, one pool per run.
	for (int n = 0; n < 20000; n++) {
		uint32_t v[60 * 4]; size_t count = 1 + rand() % 60;
		for (size_t i = 0; i < count; i++) { v[i * 4 + 2] = i % 3 ? v[i * 4 - 2] : (rand() % 3 ? 0x41u : 0u); v[i * 4 + 3] = i % 3 ? v[i * 4 - 1] : (uint32_t)(rand() % 3); }
		size_t start = 0, end;
		while ((end = aot_vertex_run(&t, v, start, count)) > start) {
			uint32_t pool = aot_run_pool(&t, v, start, end);
			for (size_t i = start; i < end; i++) { uint32_t p = aot_vertex_pool(&t, v + i * 4); if (p != AOT_NO_POOL && p != pool) failed++; }
			start = end;
		}
		if (start != count) failed++;
	}
	printf("vertex expansion: %d cases, %d on a rounding edge, %d failed\n", compared, ties, failed);
	return failed != 0;
}
