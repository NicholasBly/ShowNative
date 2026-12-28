#version 450

// Anti-aliasing of the finished picture for the F10 menu. A pixel on an edge finds both ends of that edge and moves its
// sample towards the other side by how close it is to the nearer end, which turns the steps of a slanted edge into a
// ramp and leaves straight edges alone. `detail` adds a small blur to single pixels that stand out from their neighbours.

layout(set = 0, binding = 0) uniform sampler2D source;
layout(push_constant) uniform Parameters {
	ivec2 origin;
	ivec2 size;
	float detail;
	int   linear_source;
} parameters;
layout(location = 0) out vec4 color;

const float EdgeContrast = 0.10;
const float DarkContrast = 0.04;
// The search goes one pixel at a time up to Near and three at a time up to Far.
const int   Near         = 12;
const int   Far          = 36;

vec3 Load(ivec2 p) {
	return texelFetch(source, clamp(p, ivec2(0), parameters.size - 1), 0).rgb;
}

float Luma(vec3 rgb) {
	const float luma = dot(clamp(rgb, 0.0, 1.0), vec3(0.299, 0.587, 0.114));
	return parameters.linear_source != 0 ? sqrt(luma) : luma;
}

// The colour at a position in pixels, between two pixels along one axis.
vec3 Between(vec2 position) {
	const vec2  p    = position - 0.5;
	const ivec2 base = ivec2(floor(p));
	const vec2  part = p - vec2(base);
	return mix(mix(Load(base), Load(base + ivec2(1, 0)), part.x),
	           mix(Load(base + ivec2(0, 1)), Load(base + ivec2(1, 1)), part.x), part.y);
}

// How far the average of the two pixels on both sides of the edge is from the middle of the edge.
float Along(ivec2 inside, ivec2 outside, float middle) {
	return 0.5 * (Luma(Load(inside)) + Luma(Load(outside))) - middle;
}

// The first pixel along the edge that does not belong to it any more, and which way it differs.
int FindEnd(ivec2 inside, ivec2 outside, ivec2 along, float middle, float gradient, out float difference) {
	for (int i = 1; i <= Far; i += i < Near ? 1 : 3) {
		difference = Along(inside + along * i, outside + along * i, middle);
		if (abs(difference) >= gradient) {
			for (int back = 0; back < 2 && i > Near; ++back) {
				const float closer = Along(inside + along * (i - 1), outside + along * (i - 1), middle);
				if (abs(closer) < gradient) break;
				difference = closer;
				--i;
			}
			return i;
		}
	}
	difference = 0.0;
	return Far;
}

void main() {
	const ivec2 pixel  = ivec2(gl_FragCoord.xy) - parameters.origin;
	const vec3  center = Load(pixel);
	const float m      = Luma(center);
	const float n      = Luma(Load(pixel + ivec2(0, -1)));
	const float s      = Luma(Load(pixel + ivec2(0, 1)));
	const float w      = Luma(Load(pixel + ivec2(-1, 0)));
	const float e      = Luma(Load(pixel + ivec2(1, 0)));

	const float high     = max(m, max(max(n, s), max(w, e)));
	const float low      = min(m, min(min(n, s), min(w, e)));
	const float contrast = high - low;
	if (contrast < max(DarkContrast, high * EdgeContrast)) {
		color = vec4(center, 1.0);
		return;
	}

	const float nw = Luma(Load(pixel + ivec2(-1, -1)));
	const float ne = Luma(Load(pixel + ivec2(1, -1)));
	const float sw = Luma(Load(pixel + ivec2(-1, 1)));
	const float se = Luma(Load(pixel + ivec2(1, 1)));

	const float across_rows    = abs(nw + sw - 2.0 * w) + 2.0 * abs(n + s - 2.0 * m) + abs(ne + se - 2.0 * e);
	const float across_columns = abs(nw + ne - 2.0 * n) + 2.0 * abs(w + e - 2.0 * m) + abs(sw + se - 2.0 * s);
	const bool  horizontal     = across_rows >= across_columns;

	// The side of the pixel the edge is on.
	const float before      = horizontal ? n : w;
	const float after       = horizontal ? s : e;
	const float step_before = abs(before - m);
	const float step_after  = abs(after - m);
	const float side        = step_before >= step_after ? -1.0 : 1.0;
	const float edge_luma   = 0.5 * ((side < 0.0 ? before : after) + m);
	const float gradient    = 0.25 * max(step_before, step_after);

	const ivec2 normal = horizontal ? ivec2(0, int(side)) : ivec2(int(side), 0);
	const ivec2 along  = horizontal ? ivec2(1, 0) : ivec2(0, 1);

	float     start;
	float     end;
	const int to_start = FindEnd(pixel, pixel + normal, -along, edge_luma, gradient, start);
	const int to_end   = FindEnd(pixel, pixel + normal, along, edge_luma, gradient, end);

	// Only the side of the edge that the nearer end cuts into moves.
	const bool  first   = to_start < to_end;
	const float at_end  = first ? start : end;
	const int   nearest = min(to_start, to_end);
	const bool  cut     = at_end != 0.0 && (m - edge_luma < 0.0) != (at_end < 0.0);
	float       shift   = cut ? 0.5 - (float(nearest) - 0.5) / float(to_start + to_end - 1) : 0.0;
	if (cut) {
		// The step of a slanted edge is one pixel high. Where the pixels behind are cut off too, the edge ends in a
		// corner, which stays as it is.
		const float behind        = Luma(Load(pixel - normal)) - edge_luma;
		const float behind_at_end = Luma(Load(pixel - normal + (first ? -along : along) * nearest)) - edge_luma;
		const bool  thick         = (behind < 0.0) == (m - edge_luma < 0.0);
		if (thick && (behind_at_end < 0.0) == (at_end < 0.0) && abs(behind_at_end) >= gradient) {
			shift = 0.0;
		}
	}

	if (parameters.detail > 0.0) {
		const float around = (2.0 * (n + s + w + e) + nw + ne + sw + se) / 12.0;
		const float stands = clamp(abs(around - m) / contrast, 0.0, 1.0);
		const float smooth_part = stands * stands * (3.0 - 2.0 * stands);
		shift = max(shift, smooth_part * smooth_part * parameters.detail);
	}
	color = vec4(shift > 0.0 ? Between(vec2(pixel) + 0.5 + vec2(normal) * shift) : center, 1.0);
}
