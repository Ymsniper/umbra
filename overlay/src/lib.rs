// SPDX-License-Identifier: GPL-2.0
//! The C++ host lends one frame's drawing calls to the eframe event loop.
//! No host pointers or borrowed strings survive the synchronous callback.
use eframe::egui::{self, Color32, Painter, Rect, pos2, vec2};
use std::{
    ffi::c_void,
    sync::Arc,
    time::{Duration, Instant},
};
use surface::Surface;
use winit::platform::x11::EventLoopBuilderExtX11;
use workspace::Workspace;

macro_rules! trace {
    ($($arg:tt)*) => {{
        let ms=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis();
        eprintln!("[focus] {}.{:03} {}",ms/1000,ms%1000,format_args!($($arg)*));
    }};
}
mod menu;
mod outline;
mod paint;
mod surface;
mod workspace;

type Error = Box<dyn std::error::Error + Send + Sync>;
#[repr(C)]
#[derive(Default, Clone, Copy, PartialEq)]
struct Bounds {
    x: i32,
    y: i32,
    width: i32,
    height: i32,
    sibling: u32,
    client: u32,
}
#[repr(C)]
struct Frame {
    canvas: *mut Canvas,
    time: f64,
    delta: f64,
    width: i32,
    height: i32,
    fps: i32,
    interactive: bool,
    shortcuts: bool,
}
struct Canvas {
    painter: Painter,
    menu: menu::Menu,
    surface: Surface,
    outline: Arc<outline::Pipeline>,
}
type Locate = extern "C" fn(&mut Bounds) -> bool;
type Tick = extern "C" fn(*mut c_void, &Frame) -> bool;

struct App {
    canvas: Canvas,
    locate: Locate,
    tick: Tick,
    data: *mut c_void,
    start: Instant,
    last: Instant,
    next_check: Instant,
    permission: Option<(bool, bool)>,
    misses: u8,
    checked_hidden: bool,
    menu_click_seen: bool,
    last_button: Option<(egui::Pos2, bool)>,
    fps_start: Instant,
    count: i32,
    fps: i32,
    closing: bool,
}
impl App {
    fn refresh(&mut self) -> Result<(), Error> {
        let surface = &mut self.canvas.surface;
        let mut b = Bounds::default();
        let found = (self.locate)(&mut b) && b.width > 0 && b.height > 0 && b.client != 0;
        if found {
            surface.bind(b.client)?;
        }
        let focused = surface.observe()?;
        if !found {
            return Err("client lookup failed".into());
        }
        let permission = match surface.workspace.as_ref() {
            Some(sync) => sync.update(b.client, surface.settling_or_hidden()),
            None => Some((focused, focused)),
        };
        if self.permission != permission {
            trace!("workspace visibility/focus={permission:?} x11_focused={focused}");
            self.permission = permission;
        }
        let (visible, active) = permission.unwrap_or_default();
        surface.allowed = active && focused;
        if !visible {
            surface.hide("workspace hidden, unfocused or stale")?;
        } else {
            surface.align(b)?;
        }
        Ok(())
    }
    fn poll(&mut self, now: Instant) {
        if now < self.next_check {
            return;
        }
        self.next_check = now + Duration::from_millis(50);
        match self.refresh() {
            Ok(()) => {
                if self.misses > 0 {
                    trace!("tracking recovered after {} missed polls", self.misses);
                }
                self.misses = 0;
            }
            Err(error) => {
                self.misses = self.misses.saturating_add(1);
                if self.misses <= 3 {
                    trace!("tracking miss={} error={error}", self.misses);
                }
                self.canvas.surface.allowed = false;
                // Only retain the last geometry across brief failures. Focus loss
                // is handled independently by observe(), even on a missing client.
                if self.misses >= 3 {
                    if let Some(sync) = &self.canvas.surface.workspace {
                        sync.update(0, true);
                    }
                    if let Err(e) = self
                        .canvas
                        .surface
                        .bind(0)
                        .and_then(|_| self.canvas.surface.hide("tracking lost"))
                    {
                        trace!("cannot hide overlay: {e}");
                        self.canvas
                            .painter
                            .ctx()
                            .send_viewport_cmd(egui::ViewportCommand::Close);
                    }
                }
            }
        }
    }
    fn frame(&mut self, ctx: &egui::Context, now: Instant) {
        self.count += 1;
        let elapsed = (now - self.fps_start).as_secs_f64();
        if elapsed >= 0.5 {
            self.fps = (self.count as f64 / elapsed).round() as i32;
            self.count = 0;
            self.fps_start = now;
        }
        let size = ctx.content_rect().size() * ctx.pixels_per_point();
        let ready =
            self.canvas.surface.attached.is_some_and(|b| {
                b.width == size.x.round() as i32 && b.height == size.y.round() as i32
            });
        let frame = Frame {
            canvas: if ready {
                &mut self.canvas
            } else {
                std::ptr::null_mut()
            },
            time: (now - self.start).as_secs_f64(),
            delta: (now - self.last).as_secs_f64(),
            width: size.x.round() as i32,
            height: size.y.round() as i32,
            fps: self.fps,
            interactive: self.canvas.surface.interactive(),
            shortcuts: ready
                && self.misses == 0
                && (self.canvas.surface.allowed || self.canvas.surface.interactive()),
        };
        self.last = now;
        if !(self.tick)(self.data, &frame) {
            self.closing = true;
            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
        }
    }
}
impl eframe::App for App {
    fn raw_input_hook(&mut self, ctx: &egui::Context, input: &mut egui::RawInput) {
        let Some((x, y, down)) = self.canvas.surface.menu_pointer() else {
            self.last_button = None;
            return;
        };
        let pos = pos2(x as f32, y as f32) / ctx.pixels_per_point();
        let (held, last_pos) = ctx.input(|i| (i.pointer.primary_down(), i.pointer.latest_pos()));
        if last_pos != Some(pos)
            && !input
                .events
                .iter()
                .any(|e| matches!(e, egui::Event::PointerMoved(_)))
        {
            input.events.push(egui::Event::PointerMoved(pos));
        }
        // Allow a frame for native events to arrive before reconciling a missed edge.
        if self.last_button.is_none() && down {
            return;
        }
        let Some((sample_pos, pressed)) = self.last_button.replace((pos, down)) else {
            return;
        };
        if let Some(native) = input.events.iter().rev().find_map(|e| match e {
            egui::Event::PointerButton {
                button: egui::PointerButton::Primary,
                pos,
                pressed,
                ..
            } => Some((*pos, *pressed)),
            _ => None,
        }) {
            self.last_button = Some(native);
            return;
        }
        if held != pressed {
            if pressed && !self.menu_click_seen {
                trace!("menu recovered missing primary press from X11 window state");
            }
            input.events.push(egui::Event::PointerButton {
                pos: sample_pos,
                button: egui::PointerButton::Primary,
                pressed,
                modifiers: ctx.input(|i| i.modifiers),
            });
        }
    }
    fn clear_color(&self, _: &egui::Visuals) -> [f32; 4] {
        [0.; 4]
    }
    fn logic(&mut self, ctx: &egui::Context, _: &mut eframe::Frame) {
        if self.closing {
            return;
        }
        let now = Instant::now();
        self.poll(now);
        self.checked_hidden = self.canvas.surface.attached.is_none();
        if self.checked_hidden {
            self.frame(ctx, now);
        }
        ctx.request_repaint_after(Duration::from_millis(if self.checked_hidden {
            25
        } else {
            4
        }));
    }
    fn ui(&mut self, ui: &mut egui::Ui, _: &mut eframe::Frame) {
        if !self.closing && !self.checked_hidden {
            if !self.canvas.surface.interactive() {
                self.menu_click_seen = false;
            } else if !self.menu_click_seen && ui.input(|i| i.pointer.any_pressed()) {
                trace!("egui received first menu pointer press");
                self.menu_click_seen = true;
            }
            self.frame(ui.ctx(), Instant::now());
        }
    }
    fn on_exit(&mut self, gl: Option<&eframe::glow::Context>) {
        trace!("exit host_requested={}", self.closing);
        let _ = self.canvas.surface.hide("exit");
        if let Some(gl) = gl {
            self.canvas.outline.destroy(gl);
        }
    }
}

#[unsafe(no_mangle)]
extern "C" fn hud_input(canvas: &mut Canvas, enabled: bool) -> bool {
    if canvas.surface.interactive() == enabled {
        return true;
    }
    let result = if enabled {
        canvas.surface.open()
    } else {
        canvas.surface.close("Insert")
    };
    if let Err(e) = result {
        trace!("input change failed: {e}");
        if let Err(e) = canvas.surface.close("input rollback") {
            trace!("cannot restore click-through, closing: {e}");
            canvas
                .painter
                .ctx()
                .send_viewport_cmd(egui::ViewportCommand::Close);
        }
        return false;
    }
    true
}

#[unsafe(no_mangle)]
extern "C" fn hud_run(game_pid: u32, locate: Locate, tick: Tick, data: *mut c_void) -> bool {
    let title = format!("umbra_overlay_{}", std::process::id());
    let workspace = if std::env::var_os("HYPRLAND_INSTANCE_SIGNATURE").is_some() {
        match Workspace::start(&title, game_pid) {
            Ok(sync) => Some(sync),
            Err(e) => {
                eprintln!("Umbra overlay: Hyprland setup failed: {e}");
                return false;
            }
        }
    } else {
        None
    };
    let options = eframe::NativeOptions {
        renderer: eframe::Renderer::Glow,
        viewport: egui::ViewportBuilder::default()
            .with_title(title.clone())
            .with_app_id("umbra")
            .with_inner_size([1., 1.])
            .with_decorations(false)
            .with_transparent(true)
            .with_resizable(false)
            .with_visible(false)
            .with_active(false),
        event_loop_builder: Some(Box::new(|builder| {
            builder.with_x11();
        })),
        persist_window: false,
        ..Default::default()
    };
    let result = eframe::run_native(
        &title,
        options,
        Box::new(move |cc| {
            cc.egui_ctx.set_pixels_per_point(1.);
            cc.egui_ctx.options_mut(|o| {
                o.max_passes = 1.try_into().unwrap();
                o.zoom_with_keyboard = false;
            });
            let surface = Surface::new(cc, workspace)?;
            let canvas = Canvas {
                surface,
                painter: cc.egui_ctx.layer_painter(egui::LayerId::background()),
                menu: Default::default(),
                outline: Arc::new(outline::Pipeline::new(
                    cc.gl.as_ref().ok_or("Glow required")?,
                )?),
            };
            let now = Instant::now();
            Ok(Box::new(App {
                canvas,
                locate,
                tick,
                data,
                start: now,
                last: now,
                next_check: now,
                permission: None,
                misses: 0,
                checked_hidden: false,
                menu_click_seen: false,
                last_button: None,
                fps_start: now,
                count: 0,
                fps: 0,
                closing: false,
            }))
        }),
    );
    if let Err(e) = result {
        eprintln!("Umbra overlay: {e}");
        return false;
    }
    true
}
