// SPDX-License-Identifier: GPL-2.0
use super::*;
use egui::{FontId, Mesh, Pos2, Shape, Stroke, StrokeKind};
use std::ffi::{CStr, c_char};

#[repr(C)]
#[derive(Clone, Copy)]
pub(super) struct Point {
    x: f32,
    y: f32,
}
impl From<Point> for Pos2 {
    fn from(p: Point) -> Self {
        pos2(p.x, p.y)
    }
}
#[repr(C)]
#[derive(Clone, Copy)]
pub(super) struct Box2 {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub(super) struct Rgba {
    r: u8,
    g: u8,
    b: u8,
    a: u8,
}
impl From<Rgba> for Color32 {
    fn from(c: Rgba) -> Self {
        Self::from_rgba_unmultiplied(c.r, c.g, c.b, c.a)
    }
}

#[unsafe(no_mangle)]
extern "C" fn hud_line(c: &Canvas, a: Point, b: Point, w: f32, col: Rgba) {
    c.painter
        .line_segment([a.into(), b.into()], Stroke::new(w, Color32::from(col)));
}
#[unsafe(no_mangle)]
extern "C" fn hud_rect(c: &Canvas, b: Box2, w: f32, col: Rgba) {
    let rect = Rect::from_min_size(pos2(b.x, b.y), vec2(b.w, b.h));
    if w > 0. {
        c.painter.rect_stroke(
            rect,
            0,
            Stroke::new(w, Color32::from(col)),
            StrokeKind::Inside,
        );
    } else {
        c.painter.rect_filled(rect, 0, Color32::from(col));
    }
}
#[unsafe(no_mangle)]
extern "C" fn hud_circle(c: &Canvas, p: Point, r: f32, w: f32, col: Rgba) {
    if w > 0. {
        c.painter
            .circle_stroke(p.into(), r, Stroke::new(w, Color32::from(col)));
    } else {
        c.painter.circle_filled(p.into(), r, Color32::from(col));
    }
}
#[unsafe(no_mangle)]
extern "C" fn hud_triangle(c: &Canvas, a: Point, b: Point, d: Point, col: Rgba) {
    c.painter.add(Shape::convex_polygon(
        vec![a.into(), b.into(), d.into()],
        Color32::from(col),
        Stroke::NONE,
    ));
}
fn arc(p: Point, r: f32, start: f32, end: f32, n: i32) -> impl Iterator<Item = Pos2> {
    (0..=n).map(move |i| {
        Pos2::from(p)
            + egui::Vec2::angled((start + (end - start) * i as f32 / n as f32).to_radians()) * r
    })
}
#[unsafe(no_mangle)]
extern "C" fn hud_gradient(c: &Canvas, p: Point, r: f32, inner: Rgba, outer: Rgba) {
    let mut mesh = Mesh::default();
    mesh.colored_vertex(p.into(), inner.into());
    for (i, v) in arc(p, r, 0., 360., 48).enumerate() {
        mesh.colored_vertex(v, outer.into());
        if i > 0 {
            mesh.add_triangle(0, i as u32, i as u32 + 1);
        }
    }
    c.painter.add(mesh);
}
#[unsafe(no_mangle)]
extern "C" fn hud_ring(
    c: &Canvas,
    p: Point,
    inner: f32,
    outer: f32,
    start: f32,
    end: f32,
    n: i32,
    col: Rgba,
) {
    let radius = (inner + outer) * 0.5;
    let stroke = Stroke::new(outer - inner, Color32::from(col));
    if end - start >= 360. {
        c.painter.circle_stroke(p.into(), radius, stroke);
    } else if end > start {
        c.painter.add(Shape::line(
            arc(p, radius, start, end, n.max(1)).collect(),
            stroke,
        ));
    }
}
#[unsafe(no_mangle)]
extern "C" fn hud_poly(c: &Canvas, p: Point, n: i32, r: f32, angle: f32, col: Rgba) {
    let points = arc(p, r, angle, angle + 360., n).take(n as usize).collect();
    c.painter.add(Shape::convex_polygon(
        points,
        Color32::from(col),
        Stroke::NONE,
    ));
}
fn layout(c: &Canvas, s: *const c_char, size: f32, col: Color32) -> Arc<egui::Galley> {
    // The host supplies a NUL-terminated string valid until this call returns.
    let text = unsafe { CStr::from_ptr(s) }.to_string_lossy();
    c.painter
        .layout_no_wrap(text.into_owned(), FontId::proportional(size.max(1.)), col)
}
#[unsafe(no_mangle)]
extern "C" fn hud_measure(c: &Canvas, s: *const c_char, size: f32) -> Point {
    let dim = layout(c, s, size, Color32::WHITE).size();
    Point { x: dim.x, y: dim.y }
}
#[unsafe(no_mangle)]
extern "C" fn hud_text(c: &Canvas, s: *const c_char, p: Point, size: f32, col: Rgba) {
    c.painter
        .galley(p.into(), layout(c, s, size, col.into()), col.into());
}
