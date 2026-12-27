// SPDX-License-Identifier: GPL-2.0
//! Render a straight-alpha mask, then composite its edge in egui paint order.
use super::*;
use eframe::{
    egui_glow::CallbackFn,
    glow::{self as gl, HasContext},
};

#[repr(C)]
#[derive(Clone, Copy)]
struct Outline {
    bounds: paint::Box2,
    width: f32,
    fill: f32,
    time: f32,
    strength: f32,
    seen_fill: f32,
    hz: f32,
    speed: f32,
    period: f32,
    style: i32,
}
#[repr(C)]
#[derive(Clone, Copy, bytemuck::Pod, bytemuck::Zeroable)]
struct Vertex {
    pos: [f32; 2],
    color: [u8; 4],
}

pub(super) struct Pipeline {
    mask: gl::Program,
    edge: gl::Program,
    vao: gl::VertexArray,
    buffer: gl::Buffer,
    texture: gl::Texture,
    fbo: gl::Framebuffer,
    size: std::sync::Mutex<[i32; 2]>,
}

fn program(g: &gl::Context, vertex: &str, fragment: &str) -> Result<gl::Program, String> {
    unsafe {
        let p = g.create_program()?;
        for (kind, src) in [(gl::VERTEX_SHADER, vertex), (gl::FRAGMENT_SHADER, fragment)] {
            let shader = g.create_shader(kind)?;
            g.shader_source(shader, src);
            g.compile_shader(shader);
            if !g.get_shader_compile_status(shader) {
                return Err(g.get_shader_info_log(shader));
            }
            g.attach_shader(p, shader);
            g.delete_shader(shader);
        }
        g.link_program(p);
        if !g.get_program_link_status(p) {
            return Err(g.get_program_info_log(p));
        }
        Ok(p)
    }
}
impl Pipeline {
    pub fn new(g: &gl::Context) -> Result<Self, String> {
        let mask = program(
            g,
            r#"#version 330
layout(location=0) in vec2 point;
layout(location=1) in vec4 color;
uniform vec2 texel;
out vec4 ink;
void main(){ink=color; gl_Position=vec4(point*texel*vec2(2,-2)+vec2(-1,1),0,1);}"#,
            "#version 330\nin vec4 ink; out vec4 result; void main(){result=ink;}",
        )?;
        let edge = program(
            g,
            r#"#version 330
out vec2 fragTexCoord;
void main(){
    fragTexCoord=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(fragTexCoord*2.-1.,0,1);
}"#,
            include_str!("outline.frag"),
        )?;
        unsafe {
            Ok(Self {
                mask,
                edge,
                vao: g.create_vertex_array()?,
                buffer: g.create_buffer()?,
                texture: g.create_texture()?,
                fbo: g.create_framebuffer()?,
                size: Default::default(),
            })
        }
    }
    pub fn destroy(&self, g: &gl::Context) {
        unsafe {
            g.delete_vertex_array(self.vao);
            g.delete_buffer(self.buffer);
            g.delete_texture(self.texture);
            g.delete_framebuffer(self.fbo);
            g.delete_program(self.mask);
            g.delete_program(self.edge);
        }
    }
    fn paint(
        &self,
        p: &eframe::egui_glow::Painter,
        [w, h]: [i32; 2],
        vertices: &[Vertex],
        o: Outline,
    ) {
        let g = p.gl();
        // Called only by egui_glow with the current context. It restores its own
        // buffers, blend factors and scissor state after the callback.
        unsafe {
            g.active_texture(gl::TEXTURE0);
            g.bind_texture(gl::TEXTURE_2D, Some(self.texture));
            g.bind_framebuffer(gl::FRAMEBUFFER, Some(self.fbo));
            let mut size = self.size.lock().unwrap();
            if *size != [w, h] {
                g.tex_image_2d(
                    gl::TEXTURE_2D,
                    0,
                    gl::RGBA8 as i32,
                    w,
                    h,
                    0,
                    gl::RGBA,
                    gl::UNSIGNED_BYTE,
                    gl::PixelUnpackData::Slice(None),
                );
                for key in [gl::TEXTURE_MIN_FILTER, gl::TEXTURE_MAG_FILTER] {
                    g.tex_parameter_i32(gl::TEXTURE_2D, key, gl::NEAREST as i32);
                }
                for key in [gl::TEXTURE_WRAP_S, gl::TEXTURE_WRAP_T] {
                    g.tex_parameter_i32(gl::TEXTURE_2D, key, gl::CLAMP_TO_EDGE as i32);
                }
                g.framebuffer_texture_2d(
                    gl::FRAMEBUFFER,
                    gl::COLOR_ATTACHMENT0,
                    gl::TEXTURE_2D,
                    Some(self.texture),
                    0,
                );
                *size = [w, h];
            }
            g.disable(gl::SCISSOR_TEST);
            g.disable(gl::BLEND);
            g.clear_color(0., 0., 0., 0.);
            g.clear(gl::COLOR_BUFFER_BIT);
            g.bind_vertex_array(Some(self.vao));
            g.bind_buffer(gl::ARRAY_BUFFER, Some(self.buffer));
            g.buffer_data_u8_slice(
                gl::ARRAY_BUFFER,
                bytemuck::cast_slice(vertices),
                gl::STREAM_DRAW,
            );
            g.enable_vertex_attrib_array(0);
            g.enable_vertex_attrib_array(1);
            g.vertex_attrib_pointer_f32(0, 2, gl::FLOAT, false, 12, 0);
            g.vertex_attrib_pointer_f32(1, 4, gl::UNSIGNED_BYTE, true, 12, 8);
            let bind = |program| {
                g.use_program(Some(program));
                g.uniform_2_f32(
                    g.get_uniform_location(program, "texel").as_ref(),
                    1. / w as f32,
                    1. / h as f32,
                );
            };
            bind(self.mask);
            g.draw_arrays(gl::TRIANGLES, 0, vertices.len() as i32);
            g.bind_framebuffer(gl::FRAMEBUFFER, p.intermediate_fbo());
            g.enable(gl::SCISSOR_TEST);
            let b = o.bounds;
            g.scissor(b.x as i32, h - (b.y + b.h) as i32, b.w as i32, b.h as i32);
            g.enable(gl::BLEND);
            g.blend_func_separate(
                gl::SRC_ALPHA,
                gl::ONE_MINUS_SRC_ALPHA,
                gl::ONE,
                gl::ONE_MINUS_SRC_ALPHA,
            );
            bind(self.edge);
            for (key, v) in [
                ("width", o.width),
                ("fill", o.fill),
                ("time", o.time),
                ("strength", o.strength),
                ("seenFill", o.seen_fill),
                ("hz", o.hz),
                ("speed", o.speed),
                ("period", o.period),
                ("screenH", h as f32),
            ] {
                g.uniform_1_f32(g.get_uniform_location(self.edge, key).as_ref(), v);
            }
            g.uniform_1_i32(g.get_uniform_location(self.edge, "style").as_ref(), o.style);
            g.draw_arrays(gl::TRIANGLES, 0, 3);
        }
    }
}

#[unsafe(no_mangle)]
extern "C" fn hud_outline(c: &Canvas, vertices: *const Vertex, len: usize, o: &Outline) {
    let pipeline = c.outline.clone();
    // The C++ scratch buffer is reused next frame. egui paints after tick returns.
    let vertices = unsafe { std::slice::from_raw_parts(vertices, len) }.to_vec();
    let params = *o;
    c.painter.add(egui::PaintCallback {
        rect: c.painter.ctx().content_rect(),
        callback: Arc::new(CallbackFn::new(move |info, p| {
            pipeline.paint(p, info.screen_size_px.map(|s| s as i32), &vertices, params);
        })),
    });
}
