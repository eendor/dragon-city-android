// CPU version of vs_main (rendering_webgpu.c, vertex_wgsl) for GPUs that cannot
// run it: Adreno phones drew nothing at all (issue #1). The result is a plain
// vertex: no storage buffers, no instance index and no matrices on the GPU.
// Pure functions, so tests/test_vertex_expand.c can check them on the host.
#ifndef AOT_VERTEX_H
#define AOT_VERTEX_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct AotVertex
{
	float pos[2];      // clip space, w = 1
	uint32_t style[2]; // fill type (0x100 clamp to content, 0x200 straight alpha); gradient row or layer
	float args[4];
	float mult[4], add[4];
} AotVertex;

typedef struct AotVertexTables
{
	const float* color_static; uint32_t color_static_count;
	const float* color_dynamic; uint32_t color_dynamic_base, color_dynamic_count;
	const float* inv; uint32_t inv_count;         // 16 floats each
	const uint32_t* slots; uint32_t slot_count;   // 8 u32: content wh, padded wh, pool, layer, 0, 0
	uint32_t static_pools;                        // pools below this hold straight alpha
} AotVertexTables;

#define AOT_NO_POOL 0xFFFFFFFFu

// Texture pool a vertex samples, or AOT_NO_POOL for solid and gradient fills.
static inline uint32_t aot_vertex_pool(const AotVertexTables* t, const uint32_t v[4])
{
	const uint32_t slot = v[3] & 0xFFFFu;
	if ((v[2] & 0xF0u) != 0x40u || slot >= t->slot_count) return AOT_NO_POOL;
	return t->slots[slot * 8 + 4];
}

// The one pool the triangles in [start, end) sample.
static inline uint32_t aot_run_pool(const AotVertexTables* t, const uint32_t* v,
                                    size_t start, size_t end)
{
	for (size_t i = start; i < end; i += 3)
	{
		const uint32_t p = aot_vertex_pool(t, v + i * 4);
		if (p != AOT_NO_POOL) return p;
	}
	return AOT_NO_POOL;
}

// End of the run of whole triangles from `start` that share one pool.
static inline size_t aot_vertex_run(const AotVertexTables* t, const uint32_t* v,
                                    size_t start, size_t count)
{
	uint32_t pool = AOT_NO_POOL;
	for (size_t i = start; i < count; i += 3)
	{
		const uint32_t p = aot_vertex_pool(t, v + i * 4);
		if (p == AOT_NO_POOL || p == pool) continue;
		if (pool != AOT_NO_POOL) return i;
		pool = p;
	}
	return count;
}

// out = m * (x, y, 0, 1), first two rows
static inline void aot_mul_point(const float* m, float x, float y, float out[2])
{
	out[0] = m[0] * x + m[4] * y + m[12];
	out[1] = m[1] * x + m[5] * y + m[13];
}

// `stage` is the uploaded stage matrix: column 2 carries {target w, target h,
// tie bias, paint snap}, all zero when the target has antialiasing.
static inline void aot_expand_vertex(const AotVertexTables* t, const uint32_t v[4],
                                     const float xf[16], const float cx[20],
                                     const float stage[16], AotVertex* o)
{
	float x, y;
	memcpy(&x, &v[0], 4);
	memcpy(&y, &v[1], 4);
	const uint32_t sx = v[2], id = v[3] & 0xFFFFu, upper = v[3] >> 16;
	const uint32_t type = sx & 0xFFu, spread = (sx >> 8) & 3u, linear_rgb = (sx >> 10) & 1u;

	// stage * transform, 2D affine part
	float m[16] = { 0 };
	for (int c = 0; c < 4; c += (c == 1 ? 2 : 1))
		for (int r = 0; r < 2; r++)
			m[c * 4 + r] = stage[r] * xf[c * 4] + stage[4 + r] * xf[c * 4 + 1] + stage[12 + r] * xf[c * 4 + 3];

	float p[2], paint_x = x, paint_y = y;
	aot_mul_point(m, x, y, p);
	const float W = stage[8], H = stage[9], eps = stage[10], snap = stage[11];
	if (W > 0.0f)
	{
		const float ey = ((sx & 0x10000u) || xf[10] > 1.5f) ? 0.0f : fabsf(eps);
		const float ex = (eps < 0.0f && !(sx & 0x20000u)) ? ey : 0.0f;
		const float dx = (p[0] * 0.5f + 0.5f) * W, dy = (0.5f - p[1] * 0.5f) * H;
		float qx = dx, qy = dy;
		int moved = 0;
		if ((type & 0xF0u) != 0x40u && !(sx & 0x1000u) && xf[11] == 0.0f)
		{
			qx = dx + ex;
			qy = fminf(dy + ey, ceilf(dy + ey - 0.5f)) + 0.5f;
			moved = 1;
		}
		const float a00 = m[0] * 0.5f * W, a10 = -m[1] * 0.5f * H;
		const float a01 = m[4] * 0.5f * W, a11 = -m[5] * 0.5f * H;
		const float det = a00 * a11 - a01 * a10;
		if ((sx & 0x8000u) && a10 == 0.0f && a01 == 0.0f && a00 > 0.0f && a11 > 0.0f)
		{
			qx = (sx & 0x2000u) ? ceilf(dx - 0.001f) + 1.0f : floorf(dx + 0.001f);
			qy = (sx & 0x4000u) ? ceilf(dy - 0.001f) + 1.0f : floorf(dy + 0.001f);
			moved = 1;
		}
		if (moved)
		{
			p[0] = qx / W * 2.0f - 1.0f;
			p[1] = 1.0f - qy / H * 2.0f;
		}
		if (fabsf(det) > 1e-12f)
		{
			const float ox = (m[12] * 0.5f + 0.5f) * W, oy = (0.5f - m[13] * 0.5f) * H;
			const float ux = qx - dx, uy = qy - dy;
			const float gx = ux - 0.5f - snap * (ceilf(ox - 0.5f) - ox);
			const float gy = uy - 0.5f - snap * (ceilf(oy - 0.5f) - oy);
			paint_x = x + (a11 * gx - a01 * gy) / det;
			paint_y = y + (a00 * gy - a10 * gx) / det;
			const float nx = x + (a11 * ux - a01 * uy) / det;
			y += (a00 * uy - a10 * ux) / det;
			x = nx;
		}
	}
	o->pos[0] = p[0];
	o->pos[1] = p[1];
	o->style[0] = type;
	o->style[1] = id;
	for (int i = 0; i < 4; i++)
	{
		o->args[i] = 0.0f;
		o->mult[i] = cx[i * 5];
		o->add[i] = cx[16 + i];
	}

	if (type == 0x00u)
	{
		const float* c = NULL;
		if (id >= t->color_dynamic_base && id - t->color_dynamic_base < t->color_dynamic_count)
			c = t->color_dynamic + (size_t)(id - t->color_dynamic_base) * 4;
		else if (id < t->color_static_count)
			c = t->color_static + (size_t)id * 4;
		if (c != NULL) memcpy(o->args, c, sizeof(o->args));
	}
	else if ((type & 0xF0u) == 0x10u)
	{
		if (id >= t->inv_count) return;
		const float* im = t->inv + (size_t)id * 16;
		float g[2];
		aot_mul_point(im, paint_x, paint_y, g);
		if (spread != 0 && W > 0.0f)
		{
			g[0] += (0.5f - im[12]) / 256.0f;
			g[1] += (0.5f - im[13]) / 256.0f;
		}
		o->args[0] = g[0];
		o->args[1] = g[1];
		if (type == 0x13u)
			o->args[2] = fminf(fmaxf(((float)upper - 32768.0f) / 16384.0f, -0.98f), 0.98f);
		o->args[3] = (float)spread + (float)linear_rgb * 4.0f;
	}
	else if ((type & 0xF0u) == 0x40u)
	{
		if (upper >= t->inv_count || id >= t->slot_count) return;
		const uint32_t* s = t->slots + (size_t)id * 8;
		const float cw = (float)s[0], ch = (float)s[1], pw = (float)s[2], ph = (float)s[3];
		if (cw <= 0.0f || ch <= 0.0f || pw <= 0.0f || ph <= 0.0f) return;
		float b[2];
		aot_mul_point(t->inv + (size_t)upper * 16, x, y, b);
		const int clamped = (sx & 0x800u) != 0, repeat = (type & 1u) == 0;
		o->style[0] = type | (clamped ? 0x100u : 0u) | (s[4] < t->static_pools ? 0x200u : 0u);
		o->style[1] = s[5] & 0xFFFFu;
		o->args[0] = b[0] / (repeat ? cw : pw);
		o->args[1] = b[1] / (repeat ? ch : ph);
		o->args[2] = (repeat || clamped) ? cw / pw : 1.0f;
		o->args[3] = (repeat || clamped) ? ch / ph : 1.0f;
	}
}

#endif
