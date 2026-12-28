//! A baseball that spins like a globe, drawn pixel by pixel.
use std::f32::consts::{PI, TAU};

const WIDTH: usize = 2048;
const HEIGHT: usize = 1024;
const STITCHES: f32 = 108.0;

type V = [f32; 3];
fn dot(a: V, b: V) -> f32 { a[0] * b[0] + a[1] * b[1] + a[2] * b[2] }
fn unit(a: V) -> V { let l = dot(a, a).sqrt(); a.map(|v| v / l) }
fn cross(a: V, b: V) -> V { [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]] }
fn smooth(edge0: f32, edge1: f32, x: f32) -> f32 { let t = ((x - edge0) / (edge1 - edge0)).clamp(0.0, 1.0); t * t * (3.0 - 2.0 * t) }

/// The seam: one closed line that divides the ball into its two equal pieces of leather.
fn seam(t: f32) -> V {
    let a = 0.44;
    let (alpha, beta) = (PI / 2.0 - (PI / 2.0 - a) * t.cos(), t / 2.0 + a * (2.0 * t).sin());
    [alpha.sin() * beta.cos(), alpha.sin() * beta.sin(), alpha.cos()]
}

fn noise(x: i32, y: i32) -> f32 {
    let mut h = (x.wrapping_mul(374761393) ^ y.wrapping_mul(668265263)) as u32;
    h = (h ^ (h >> 13)).wrapping_mul(1274126177);
    ((h ^ (h >> 16)) & 0xffff) as f32 / 65535.0
}

pub struct Ball { leather: Vec<[f32; 3]> }

impl Ball {
    pub fn new() -> Self {
        const POINTS: usize = 4096;
        let points: Vec<V> = (0..POINTS).map(|i| seam(i as f32 / POINTS as f32 * 2.0 * TAU)).collect();
        let mut along = vec![0.0f32; POINTS + 1];
        for i in 0..POINTS { let (a, b) = (points[i], points[(i + 1) % POINTS]); along[i + 1] = along[i] + dot(a, b).min(1.0).acos(); }
        let spacing = along[POINTS] / STITCHES;
        let mut leather = vec![[0.0; 3]; WIDTH * HEIGHT];
        let rows = HEIGHT / 8;
        std::thread::scope(|scope| {
            for (part, slice) in leather.chunks_mut(rows * WIDTH).enumerate() {
                let (points, along) = (&points, &along);
                scope.spawn(move || for (index, texel) in slice.iter_mut().enumerate() {
                    let (x, y) = (index % WIDTH, index / WIDTH + part * rows);
                    let (longitude, latitude) = ((x as f32 + 0.5) / WIDTH as f32 * TAU, (y as f32 + 0.5) / HEIGHT as f32 * PI);
                    let p = [latitude.sin() * longitude.cos(), latitude.cos(), latitude.sin() * longitude.sin()];
                    let grain = noise(x as i32, y as i32) * 0.5 + noise(x as i32 / 3, y as i32 / 3) * 0.5;
                    let mut colour = [0.955, 0.935, 0.885].map(|c: f32| c * (0.975 + 0.035 * grain));
                    let (mut best, mut near) = (-1.0, 0);
                    for i in (0..POINTS).step_by(32) { let d = dot(p, points[i]); if d > best { best = d; near = i; } }
                    if best > 0.97 {
                        for i in near + POINTS - 32..=near + POINTS + 32 { let d = dot(p, points[i % POINTS]); if d > best { best = d; near = i % POINTS; } }
                        let forward = unit([0, 1, 2].map(|k| points[(near + 1) % POINTS][k] - points[near][k]));
                        let side = dot(p, cross(points[near], forward));
                        let (distance, place) = (side.abs(), along[near] + dot(p, forward));
                        // The leather sinks a little towards the seam.
                        let sink = 1.0 - 0.13 * (1.0 - smooth(0.0, 0.05, distance));
                        colour = colour.map(|c| c * sink);
                        let line = 1.0 - smooth(0.003, 0.008, distance);
                        colour = [0, 1, 2].map(|k| colour[k] * (1.0 - line) + [0.45, 0.36, 0.29][k] * line);
                        // Each stitch is a slanted stroke of thread; both sides together make the V.
                        let start = (0.012, 0.0);
                        let end = (0.078, spacing * 0.62);
                        let u = place.rem_euclid(spacing);
                        let mut stroke = 9.0f32;
                        for shift in [-spacing, 0.0, spacing] {
                            let (dx, dy) = (end.0 - start.0, end.1 - start.1);
                            let (px, py) = (distance - start.0, u + shift - start.1);
                            let t = ((px * dx + py * dy) / (dx * dx + dy * dy)).clamp(0.0, 1.0);
                            stroke = stroke.min(((px - t * dx).powi(2) + (py - t * dy).powi(2)).sqrt());
                        }
                        let shadow = 1.0 - smooth(0.012, 0.026, stroke);
                        colour = colour.map(|c| c * (1.0 - 0.18 * shadow));
                        let thread = 1.0 - smooth(0.0095, 0.0145, stroke);
                        let gloss = 1.0 - 0.35 * (stroke / 0.0145).min(1.0);
                        colour = [0, 1, 2].map(|k| colour[k] * (1.0 - thread) + [0.80, 0.09, 0.13][k] * gloss * thread);
                    }
                    *texel = colour;
                });
            }
        });
        Ball { leather }
    }

    fn colour(&self, p: V) -> V {
        let x = p[2].atan2(p[0]).rem_euclid(TAU) / TAU * WIDTH as f32 - 0.5;
        let y = (p[1].clamp(-1.0, 1.0).acos() / PI * HEIGHT as f32 - 0.5).clamp(0.0, HEIGHT as f32 - 1.001);
        let (x0, y0) = (x.floor(), y.floor());
        let (fx, fy) = (x - x0, y - y0);
        let (x0, y0) = ((x0 as i32).rem_euclid(WIDTH as i32) as usize, y0 as usize);
        let x1 = (x0 + 1) % WIDTH;
        let (a, b, c, d) = (self.leather[y0 * WIDTH + x0], self.leather[y0 * WIDTH + x1], self.leather[(y0 + 1) * WIDTH + x0], self.leather[(y0 + 1) * WIDTH + x1]);
        [0, 1, 2].map(|k| (a[k] * (1.0 - fx) + b[k] * fx) * (1.0 - fy) + (c[k] * (1.0 - fx) + d[k] * fx) * fy)
    }

    /// Draws the ball into a square of `size` pixels (BGRA, premultiplied), turned by `angle` around its tilted axis.
    pub fn draw(&self, size: usize, angle: f32, out: &mut Vec<u8>) {
        out.resize(size * size * 4, 0);
        let radius = size as f32 / 2.0 - 1.0;
        let (sin, cos) = angle.sin_cos();
        let (tilt_sin, tilt_cos) = 0.41f32.sin_cos();
        let (lean_sin, lean_cos) = 0.30f32.sin_cos();
        let light = unit([-0.55, 0.68, 0.62]);
        let half = unit([light[0], light[1], light[2] + 1.0]);
        let threads = if size > 300 { 4 } else { 1 };
        std::thread::scope(|scope| {
            for (part, rows) in out.chunks_mut(size.div_ceil(threads) * size * 4).enumerate() {
                let mut work = move || for (index, pixel) in rows.chunks_exact_mut(4).enumerate() {
                    let (px, py) = (index % size, index / size + part * size.div_ceil(threads));
                    let (x, y) = ((px as f32 + 0.5 - size as f32 / 2.0) / radius, (size as f32 / 2.0 - py as f32 - 0.5) / radius);
                    let square = x * x + y * y;
                    let cover = ((1.0 - square.sqrt()) * radius + 0.5).clamp(0.0, 1.0);
                    if cover == 0.0 { pixel.fill(0); continue; }
                    let normal = unit([x, y, (1.0 - square).max(0.0).sqrt()]);
                    // Undo the lean towards the viewer, the axis' tilt and then the spin.
                    let a = [normal[0], normal[1] * lean_cos + normal[2] * lean_sin, normal[2] * lean_cos - normal[1] * lean_sin];
                    let b = [a[0] * tilt_cos + a[1] * tilt_sin, a[1] * tilt_cos - a[0] * tilt_sin, a[2]];
                    let base = self.colour([b[0] * cos - b[2] * sin, b[1], b[0] * sin + b[2] * cos]);
                    let day = dot(normal, light);
                    let lit = 0.30 + 0.78 * smooth(-0.35, 1.0, day);
                    let shine = 0.10 * dot(normal, half).max(0.0).powi(28);
                    let edge = (1.0 - normal[2]).powi(3);
                    // Grass throws a little green back at the shaded side.
                    let bounce = edge * (1.0 - smooth(-0.3, 0.5, day));
                    let tint = [0.05 * bounce, 0.14 * bounce, 0.08 * bounce];
                    for k in 0..3 {
                        let value = (base[k] * lit * (1.0 - 0.22 * edge) + shine + tint[k]).clamp(0.0, 1.0);
                        pixel[2 - k] = (value * cover * 255.0 + 0.5) as u8;
                    }
                    pixel[3] = (cover * 255.0 + 0.5) as u8;
                };
                if threads == 1 { work(); } else { scope.spawn(work); }
            }
        });
    }
}
