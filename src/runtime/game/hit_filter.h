// Pre-filter for the two collision leaf functions of ACFA (BLUS30187 01.35):
//   0x00a77000  segment against the triangles of one hit-mesh node   r3 query, r4 object, r5 node; r3 = 1 stops the walk
//   0x00a7c940  sphere against a run of triangles                    r3 query, r4 file, r5 submodel, r6 first triangle, r7 count, r8 normal matrix, r9 point matrix, r10 object
// The guest writes nothing outside its own frame for a triangle it rejects, and it rejects nearly all of them. The
// filter drops the triangles whose rejection is certain and hands the rest, in their order, to the guest function
// in one call, so results stay the guest's own, bit for bit. (One call matters: the guest reads the segment's
// end and length once per node, so a later triangle of the node can replace a nearer hit.)
//
// Certain means: vertices and normals go through the same single-precision multiply-adds as the guest's VMX code
// (identical bits), and every later comparison keeps a margin (kEps relative to the magnitudes involved) well above
// the rounding of the float operations behind it.
#pragma once
#include <immintrin.h>

#include <algorithm>
#include <cmath>

#include "ppu/ppu_recomp.h"

namespace hitfilter {
using ppu::mem;
using ppu::r16;
using ppu::r32;

constexpr float kEps = 1e-5f;  // about 80 units in the last place

inline __m128 bswap4(__m128i x) {
	return _mm_castsi128_ps(_mm_shuffle_epi8(x, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)));
}
inline __m128 load4(u32 a) { return bswap4(_mm_loadu_si128(reinterpret_cast<const __m128i*>(mem() + a))); }

struct Matrix {
	__m128 x, y, z, t;
	explicit Matrix(u32 a) : x(load4(a)), y(load4(a + 16)), z(load4(a + 32)), t(load4(a + 48)) {}
	// The guest's order of operations: (z*v.z + x*v.x) + (t + y*v.y).
	__m128 point(__m128 v) const {
		__m128 a = _mm_mul_ps(x, _mm_shuffle_ps(v, v, 0x00));
		__m128 b = _mm_mul_ps(y, _mm_shuffle_ps(v, v, 0x55));
		return _mm_add_ps(_mm_fmadd_ps(z, _mm_shuffle_ps(v, v, 0xaa), a), _mm_add_ps(t, b));
	}
	__m128 direction(__m128 v) const {
		__m128 c = _mm_mul_ps(z, _mm_shuffle_ps(v, v, 0xaa));
		return _mm_fmadd_ps(x, _mm_shuffle_ps(v, v, 0x00), _mm_fmadd_ps(y, _mm_shuffle_ps(v, v, 0x55), c));
	}
};

inline float sum3(__m128 v) {
	return _mm_cvtss_f32(_mm_add_ss(_mm_add_ss(v, _mm_movehdup_ps(v)), _mm_movehl_ps(v, v)));
}
inline float at(__m128 v, int i) { alignas(16) float f[4]; _mm_store_ps(f, v); return f[i]; }
inline __m128 abs4(__m128 v) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), v); }

// The material filter both functions start with. False = the guest skips this triangle.
inline bool material_accepts(u32 file, u32 tri, u32 flags) {
	s8 m = s8(mem()[tri + 9]);
	if (m < 0 || s32(m) >= s32(r32(file + 12))) return true;
	u8 a = mem()[file + r32(file + 32) + u32(m) * 8 + 1];
	if ((a & 8) && !(flags & 0x20)) return false;
	return !((flags & 1) && (a & flags));
}

struct Mesh {
	u32 vertices, normals;
	Mesh(u32 file, u32 submodel) : vertices(file + r32(submodel + 76)), normals(file + r32(submodel + 84)) {}
	__m128 vertex(u32 tri, int i) const { return load4(vertices + ((u32(r16(tri + 2 * i)) << 3) & ~15u)); }
	__m128 normal(u32 tri) const { return load4(normals + (u32(r16(tri + 6)) << 4)); }
};

// Fills `keep` (room for the node's count) with the indices the guest must still look at.
inline u32 segment_filter(u32 query, u32 object, u32 node, u16* keep) {
	const u32 n = r16(node), file = r32(object + 4), flags = r32(query + 140);
	const Mesh mesh(file, r32(object + 88));
	const Matrix m(object + 16);
	const __m128 start = load4(query + 16), end = load4(query + 32), d = load4(query + 80);
	const __m128 dz = _mm_shuffle_ps(d, d, 0xaa), dx = _mm_shuffle_ps(d, d, 0x00), eps = _mm_set1_ps(kEps);
	const float len2 = ppu::bitsf(r32(query + 132));
	const bool both_sides = flags & 0x200;
	// The largest coordinate behind a hit point, for its rounding.
	const __m128 reach = _mm_add_ps(abs4(start), abs4(d));
	const float coord = std::max({at(reach, 0), at(reach, 1), at(reach, 2)});
	u32 kept = 0;
	for (u32 i = 0, t = node + 80; i < n; ++i, t += 10) {
		if (!material_accepts(file, t, flags)) continue;
		const __m128 v0 = m.point(mesh.vertex(t, 0)), nw = m.direction(mesh.normal(t));
		const __m128 p = _mm_mul_ps(_mm_sub_ps(start, v0), nw);
		const float dist = sum3(p), size = sum3(abs4(p)), slack = kEps * size;
		if (dist < -slack && !both_sides) continue;  // starts behind the face
		const float n2 = sum3(_mm_mul_ps(nw, nw)), far = std::fabs(dist) - slack;
		if (far > 0 && far * far > len2 * n2 * 1.0001f && n2 > 0) continue;  // plane out of reach
		const __m128 v1 = m.point(mesh.vertex(t, 1)), v2 = m.point(mesh.vertex(t, 2));
		{  // Seen from above, all three corners on one side of the segment's line.
			const __m128 e0 = _mm_sub_ps(v0, end), e1 = _mm_sub_ps(v1, end), e2 = _mm_sub_ps(v2, end);
			const __m128 x = _mm_movelh_ps(_mm_unpacklo_ps(e0, e1), e2);                            // x0 x1 x2 y2
			const __m128 z = _mm_shuffle_ps(_mm_unpackhi_ps(e0, e1), e2, _MM_SHUFFLE(2, 2, 1, 0));  // z0 z1 z2 z2
			const __m128 a = _mm_mul_ps(dx, z), b = _mm_mul_ps(dz, x), c = _mm_sub_ps(a, b), s = _mm_mul_ps(eps, _mm_add_ps(abs4(a), abs4(b)));
			if ((_mm_movemask_ps(_mm_cmpgt_ps(c, s)) & 7) == 7) continue;
			if ((_mm_movemask_ps(_mm_cmplt_ps(c, _mm_sub_ps(_mm_setzero_ps(), s))) & 7) == 7) continue;
		}
		// The hit point against the three edges, in the plane of the normal's largest component.
		const __m128 dn = _mm_mul_ps(d, nw);
		const float denom = sum3(dn), dsize = sum3(abs4(dn));
		const float nx = std::fabs(at(nw, 0)), ny = std::fabs(at(nw, 1)), nz = std::fabs(at(nw, 2));
		const int axis = nx > nz ? (ny < nx ? 0 : 1) : (ny < nz ? 2 : 1);
		const float big = axis == 0 ? nx : axis == 1 ? ny : nz, second = axis == 0 ? std::max(ny, nz) : axis == 1 ? std::max(nx, nz) : std::max(nx, ny);
		if (std::fabs(denom) > 1e-3f * dsize && big > second * 1.0001f) {  // else too close to call: the guest decides
			const float along = -dist / denom;
			const __m128 hit = _mm_fmadd_ps(d, _mm_set1_ps(along), start);
			const float along_err = kEps * (size + std::fabs(along) * dsize) / std::fabs(denom);
			const float hit_err = coord * (along_err + kEps * (1 + std::fabs(along)));
			const int u = axis == 0 ? 2 : axis == 1 ? 0 : 1, w = axis == 0 ? 1 : axis == 1 ? 2 : 0;
			const __m128 corner[3] = {v2, v1, v0}, edge[3] = {_mm_sub_ps(v0, v2), _mm_sub_ps(v2, v1), _mm_sub_ps(v1, v0)};
			const float sign = at(nw, axis) > 0 ? 1.f : -1.f;
			bool outside = false;
			for (int k = 0; k < 3 && !outside; ++k) {
				const __m128 h = _mm_sub_ps(hit, corner[k]);
				const float a = at(h, u) * at(edge[k], w), b = at(h, w) * at(edge[k], u);
				outside = (a - b) * sign > kEps * (std::fabs(a) + std::fabs(b)) + 2 * hit_err * (std::fabs(at(edge[k], u)) + std::fabs(at(edge[k], w)));
			}
			if (outside) continue;
		}
		keep[kept++] = u16(i);
	}
	return kept;
}

inline u32 sphere_filter(u32 query, u32 file, u32 submodel, u32 tri, u32 count, u32 normal_matrix, u32 point_matrix, u16* keep) {
	const u32 flags = r32(query + 200);
	const Mesh mesh(file, submodel);
	const Matrix m(point_matrix), mn(normal_matrix);
	const __m128 centre = load4(query + 48), lo = load4(query + 80), hi = load4(query + 96);
	const float radius = ppu::bitsf(r32(query + 176));
	u32 kept = 0;
	for (u32 i = 0; i < count; ++i, tri += 10) {
		if (!material_accepts(file, tri, flags)) continue;
		const __m128 v0 = m.point(mesh.vertex(tri, 0));
		const __m128 p = _mm_mul_ps(_mm_sub_ps(centre, v0), mn.direction(mesh.normal(tri)));
		const float dist = sum3(p), slack = kEps * sum3(abs4(p));
		if (dist < -slack || dist - slack > radius * 1.00001f) continue;
		const __m128 v1 = m.point(mesh.vertex(tri, 1)), v2 = m.point(mesh.vertex(tri, 2));
		const __m128 below = _mm_and_ps(_mm_cmplt_ps(v0, lo), _mm_and_ps(_mm_cmplt_ps(v1, lo), _mm_cmplt_ps(v2, lo)));
		const __m128 above = _mm_and_ps(_mm_cmpgt_ps(v0, hi), _mm_and_ps(_mm_cmpgt_ps(v1, hi), _mm_cmpgt_ps(v2, hi)));
		if (_mm_movemask_ps(_mm_or_ps(below, above)) & 7) continue;
		keep[kept++] = u16(i);
	}
	return kept;
}

constexpr u32 kMaxNode = 2048;  // the largest node on the disc holds 648
constexpr u32 kLinkage = 128;   // a callee saves its return address at 16(r1), in the caller's frame: keep that off the copy

// Runs `guest` on the kept triangles, copied in order to a node below the guest stack pointer.
// The guest reads a node's count and triangles only, never its address, so the copy is as good as the node.
inline void segment_leaf(ppu::Ctx& c, void (*guest)(ppu::Ctx&)) {
	const u32 node = u32(c.r[5]), n = r16(node);
	u16 keep[kMaxNode];
	if (n > kMaxNode) return guest(c);
	const u32 kept = segment_filter(u32(c.r[3]), u32(c.r[4]), node, keep);
	if (!kept) { c.r[3] = 0; return; }
	if (kept == n) return guest(c);
	const u64 sp = c.r[1];
	const u32 copy = (u32(sp) - 80 - kept * 10 - 32) & ~15u;  // 32: the guest prefetches past the last triangle
	ppu::w16(copy, u16(kept));
	for (u32 i = 0; i < kept; ++i) std::memcpy(mem() + copy + 80 + 10 * i, mem() + node + 80 + 10 * keep[i], 10);
	c.r[1] = copy - kLinkage; c.r[5] = copy;
	guest(c);
	c.r[1] = sp;
}
inline void sphere_leaf(ppu::Ctx& c, void (*guest)(ppu::Ctx&)) {
	const s32 n = s32(c.r[7]);
	const u32 tri = u32(c.r[6]);
	u16 keep[kMaxNode];
	if (n <= 0) return;
	if (n > s32(kMaxNode)) return guest(c);
	const u32 kept = sphere_filter(u32(c.r[3]), u32(c.r[4]), u32(c.r[5]), tri, u32(n), u32(c.r[8]), u32(c.r[9]), keep);
	if (!kept) return;
	if (kept == u32(n)) return guest(c);
	const u64 sp = c.r[1];
	const u32 copy = (u32(sp) - kept * 10 - 32) & ~15u;
	for (u32 i = 0; i < kept; ++i) std::memcpy(mem() + copy + 10 * i, mem() + tri + 10 * keep[i], 10);
	c.r[1] = copy - kLinkage; c.r[6] = copy; c.r[7] = kept;
	guest(c);
	c.r[1] = sp;
}
}  // namespace hitfilter
