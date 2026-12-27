// SPDX-License-Identifier: GPL-2.0
//! The settings menu's widgets. menu.cpp declares the controls and owns their
//! values; every call here draws one of them at once and says what it did.
//!
//! Items stack downwards, each on a line of its own, unless `menu_same_line`
//! comes between two. One that would not fit on the line starts the next.
use crate::{Canvas, paint::Rgba};
use eframe::egui::{
    self, Color32, ComboBox, Context, CornerRadius, DragValue, FontFamily, FontId, Frame, Id,
    Layout, Margin, Order, Rect, ScrollArea, Sense, Shadow, Slider, SliderClamping, Stroke,
    TextStyle, TextWrapMode, Ui, UiBuilder, WidgetInfo, WidgetType, Window, pos2, vec2,
};
use std::ffi::{CStr, c_char, c_void};

const ROW: f32 = 20.0;
const GAP: f32 = 5.0;
const SAME_LINE_GAP: f32 = 8.0;
const FONT: f32 = 13.0;
const VALUE_WIDTH: f32 = 90.0;
const FOOTER: f32 = 30.0;

const TEXT: Color32 = Color32::from_rgb(207, 232, 220);
const BACKGROUND: [u8; 3] = [4, 7, 10];

/// #7cffa8 at the given opacity.
fn accent(alpha: f32) -> Color32 {
    Color32::from_rgba_unmultiplied(124, 255, 168, (alpha * 255.0).round() as u8)
}

type Draw = unsafe extern "C" fn(*mut c_void);

#[derive(Default)]
pub struct Menu {
    themed: bool,
    tab: usize,
    /// The areas being filled, innermost last. Empty between frames.
    areas: Vec<Area>,
    /// One entry for each open menu_begin_disabled.
    disabled: Vec<bool>,
}

struct Area {
    ui: Ui,
    bounds: Rect,
    /// The line the last item went on.
    line: Rect,
    cursor_x: f32,
    indent: f32,
    same_line: bool,
    /// Extra space owed before the next line.
    skip: f32,
}

impl Area {
    fn new(ui: Ui) -> Self {
        let bounds = ui.max_rect();
        Self {
            line: Rect::from_min_size(bounds.min, vec2(0.0, 0.0)),
            cursor_x: bounds.left(),
            ui,
            bounds,
            indent: 0.0,
            same_line: false,
            skip: 0.0,
        }
    }

    fn started(&self) -> bool {
        self.line.height() > 0.0
    }

    /// Where an item this size goes.
    fn place(&mut self, width: f32, height: f32) -> Rect {
        let same_line = std::mem::take(&mut self.same_line) && self.started();
        let x = self.cursor_x + SAME_LINE_GAP;
        let min = if same_line && x + width <= self.bounds.right() {
            pos2(x, self.line.top())
        } else {
            let gap = if self.started() { GAP } else { 0.0 };
            let y = self.line.bottom() + gap + std::mem::take(&mut self.skip);
            self.line = Rect::from_min_size(pos2(self.bounds.left(), y), vec2(0.0, 0.0));
            pos2(self.bounds.left() + self.indent, y)
        };
        let rect = Rect::from_min_size(min, vec2(width, height));
        self.line = self.line.union(rect);
        self.cursor_x = rect.right();
        self.ui.expand_to_include_rect(rect);
        rect
    }

    fn width(&self) -> f32 {
        (self.bounds.width() - self.indent).max(1.0)
    }

    /// The width sliders and combos share, so that their labels line up.
    fn control_width(&self) -> f32 {
        (self.width() * 0.6).clamp(140.0, 320.0)
    }
}

impl Menu {
    fn area(&mut self) -> Option<&mut Area> {
        self.areas.last_mut()
    }

    fn enabled(&self) -> bool {
        !self.disabled.contains(&true)
    }

    /// A child for one control, with an id that does not depend on which other
    /// controls are showing.
    fn child(&mut self, id: &str, width: f32) -> Option<Ui> {
        let enabled = self.enabled();
        let id = Id::new(("umbra menu", self.tab, id));
        let area = self.area()?;
        let rect = area.place(width.min(area.width()), ROW);
        let mut builder = UiBuilder::new()
            .id(id)
            .max_rect(rect)
            .layout(Layout::left_to_right(egui::Align::Center));
        if !enabled {
            builder = builder.disabled();
        }
        Some(area.ui.new_child(builder))
    }

    fn text(&mut self, text: &str, color: Color32) {
        let enabled = self.enabled();
        let Some(area) = self.area() else { return };
        let color = if enabled {
            color
        } else {
            color.gamma_multiply(0.5)
        };
        let galley = area.ui.painter().layout(
            text.to_owned(),
            FontId::proportional(FONT),
            color,
            area.width(),
        );
        let size = galley.size();
        // A single line sits level with the control beside it.
        let height = if galley.rows.len() > 1 {
            size.y
        } else {
            size.y.max(ROW)
        };
        let rect = area.place(size.x, height);
        let top = rect.top() + ((height - size.y) * 0.5).round();
        area.ui
            .painter()
            .galley(pos2(rect.left(), top), galley, color);
    }

    fn label(&mut self, label: &str) {
        let label = visible(label);
        if label.is_empty() {
            return;
        }
        if let Some(area) = self.area() {
            area.same_line = true;
        }
        self.text(label, TEXT);
    }
}

/// A suffix after "##" identifies a widget without appearing in its label.
fn visible(label: &str) -> &str {
    label.split("##").next().unwrap_or("")
}

/// A printf format holding at most one number, such as "%.1f px". One with no
/// number in it is shown in the value's place, which then rounds to `plain`.
struct Format {
    decimals: usize,
    suffix: String,
    literal: Option<String>,
}

impl Format {
    fn parse(format: &str, plain: i32) -> Self {
        let Some((_, rest)) = format.split_once('%') else {
            return Self {
                decimals: plain.max(0) as usize,
                suffix: String::new(),
                literal: Some(format.to_owned()),
            };
        };
        let end = rest
            .find(|c: char| c.is_ascii_alphabetic())
            .unwrap_or(rest.len());
        let decimals = rest[..end]
            .strip_prefix('.')
            .and_then(|n| n.parse().ok())
            .unwrap_or(0);
        let suffix = rest.get(end + 1..).unwrap_or("").to_owned();
        Self {
            decimals,
            suffix,
            literal: None,
        }
    }

    fn show(&self, value: f64, decimals: usize) -> String {
        self.literal
            .clone()
            .unwrap_or_else(|| format!("{value:.decimals$}"))
    }
}

/// # Safety
/// `text` is null or a C string that outlives the returned borrow.
unsafe fn borrow<'a>(text: *const c_char) -> std::borrow::Cow<'a, str> {
    if text.is_null() {
        return "".into();
    }
    unsafe { CStr::from_ptr(text) }.to_string_lossy()
}

/// # Safety
/// `names` points to `count` C strings that outlive the returned borrows.
unsafe fn borrow_all<'a>(
    names: *const *const c_char,
    count: i32,
) -> Vec<std::borrow::Cow<'a, str>> {
    (0..count.max(0) as usize)
        .map(|i| unsafe { borrow(*names.add(i)) })
        .collect()
}

fn apply_theme(ctx: &Context) {
    ctx.all_styles_mut(|style| {
        for (text, size) in [
            (TextStyle::Small, 11.0),
            (TextStyle::Body, FONT),
            (TextStyle::Button, FONT),
            (TextStyle::Heading, 16.0),
        ] {
            style
                .text_styles
                .insert(text, FontId::new(size, FontFamily::Proportional));
        }
        style.interaction.selectable_labels = false;
        style.spacing.item_spacing = vec2(6.0, 4.0);
        style.spacing.button_padding = vec2(6.0, 2.0);
        style.spacing.interact_size = vec2(VALUE_WIDTH, ROW);
        style.spacing.icon_width = 15.0;
        style.spacing.icon_width_inner = 9.0;
        style.spacing.slider_rail_height = 5.0;

        let v = &mut style.visuals;
        v.dark_mode = true;
        v.override_text_color = None;
        v.window_fill = Color32::from_rgb(BACKGROUND[0], BACKGROUND[1], BACKGROUND[2]);
        v.panel_fill = v.window_fill;
        v.window_stroke = Stroke::new(1.0, accent(0.20));
        v.window_corner_radius = CornerRadius::same(6);
        v.menu_corner_radius = CornerRadius::same(4);
        v.window_shadow = Shadow::NONE;
        v.popup_shadow = Shadow::NONE;
        v.extreme_bg_color = Color32::from_rgb(7, 11, 13);
        v.selection.bg_fill = accent(0.30);
        v.selection.stroke = Stroke::new(1.0, accent(1.0));
        v.text_cursor.stroke = Stroke::new(1.5, accent(1.0));
        v.hyperlink_color = accent(1.0);
        v.slider_trailing_fill = true;

        let radius = CornerRadius::same(3);
        let w = &mut v.widgets;
        for (state, fill, border, mark) in [
            (&mut w.noninteractive, 0.05, 0.20, TEXT),
            (&mut w.inactive, 0.10, 0.16, TEXT),
            (&mut w.hovered, 0.20, 0.45, Color32::WHITE),
            (&mut w.active, 0.38, 1.00, Color32::WHITE),
            (&mut w.open, 0.24, 0.45, TEXT),
        ] {
            state.bg_fill = accent(fill);
            state.weak_bg_fill = accent(fill);
            state.bg_stroke = Stroke::new(1.0, accent(border));
            state.fg_stroke = Stroke::new(1.5, mark);
            state.corner_radius = radius;
            state.expansion = 0.0;
        }
    });
}

/// Draws the window and has `draw` fill it. `width` and `height` give its first
/// size and take the one it has now.
///
/// # Safety
/// The pointers are valid for the call. `draw` may use `canvas`, so no borrow
/// of it is held across the callback.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_window(
    canvas: *mut Canvas,
    alpha: i32,
    width: *mut f32,
    height: *mut f32,
    draw: Draw,
    data: *mut c_void,
) {
    let ctx = unsafe {
        let canvas = &mut *canvas;
        let ctx = canvas.painter.ctx().clone();
        if !canvas.menu.themed {
            apply_theme(&ctx);
            canvas.menu.themed = true;
        }
        canvas.menu.areas.clear();
        canvas.menu.disabled.clear();
        ctx
    };
    let [r, g, b] = BACKGROUND;
    // Only the background fades; what is on it stays solid and readable.
    let fill = Color32::from_rgba_unmultiplied(r, g, b, alpha.clamp(0, 255) as u8);
    let frame = Frame::window(&ctx.global_style())
        .fill(fill)
        .inner_margin(Margin::same(10));
    let size = unsafe { vec2(*width, *height) };
    let shown = Window::new("Umbra")
        .title_bar(false)
        .collapsible(false)
        .resizable(true)
        .order(Order::Middle)
        .default_pos(pos2(40.0, 40.0))
        .default_size(size)
        .min_size([300.0, 240.0])
        .frame(frame)
        .show(&ctx, |ui| {
            let bounds = ui.available_rect_before_wrap();
            let child = ui.new_child(UiBuilder::new().max_rect(bounds));
            unsafe { fill_area(canvas, child, draw, data) };
            ui.advance_cursor_after_rect(bounds);
        });
    if let Some(shown) = shown {
        let size = shown.response.rect.size();
        unsafe {
            *width = size.x;
            *height = size.y;
        }
    }
}

/// Has `draw` fill `ui`, and returns what it covered.
///
/// # Safety
/// As for `menu_window`.
unsafe fn fill_area(canvas: *mut Canvas, ui: Ui, draw: Draw, data: *mut c_void) -> Rect {
    unsafe {
        (*canvas).menu.areas.push(Area::new(ui));
        draw(data);
        (*canvas)
            .menu
            .areas
            .pop()
            .map_or(Rect::NOTHING, |area| area.ui.min_rect())
    }
}

/// Has `draw` fill a scrolling area that takes all the height but the footer's.
///
/// # Safety
/// As for `menu_window`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_scroll(canvas: *mut Canvas, draw: Draw, data: *mut c_void) {
    let (mut ui, tab) = unsafe {
        let menu = &mut (*canvas).menu;
        let tab = menu.tab;
        let Some(area) = menu.area() else { return };
        let height = (area.bounds.bottom() - area.line.bottom() - GAP - FOOTER).max(ROW);
        let rect = area.place(area.width(), height);
        (area.ui.new_child(UiBuilder::new().max_rect(rect)), tab)
    };
    let clip = ui.max_rect().intersect(ui.clip_rect());
    ui.set_clip_rect(clip);
    ScrollArea::vertical()
        .id_salt(("umbra tab", tab))
        .auto_shrink(false)
        .show(&mut ui, |ui| {
            let mut bounds = ui.available_rect_before_wrap();
            // Room for the scroll bar, which floats over the contents.
            bounds.max.x -= 12.0;
            let child = ui.new_child(UiBuilder::new().max_rect(bounds));
            let used = unsafe { fill_area(canvas, child, draw, data) };
            ui.advance_cursor_after_rect(used);
        });
}

/// The row of tabs. Returns the one that is open.
///
/// # Safety
/// `names` points to `count` C strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_tabs(
    canvas: *mut Canvas,
    names: *const *const c_char,
    count: i32,
) -> i32 {
    let (menu, names) = unsafe { (&mut (*canvas).menu, borrow_all(names, count)) };
    let mut open = menu.tab.min(names.len().saturating_sub(1));
    let Some(area) = menu.area() else {
        return open as i32;
    };
    for (i, name) in names.iter().enumerate() {
        let galley = area.ui.painter().layout_no_wrap(
            name.to_string(),
            FontId::proportional(FONT),
            Color32::PLACEHOLDER,
        );
        area.same_line = i > 0;
        area.cursor_x -= 5.0; // tabs sit closer than other items
        let rect = area.place(galley.size().x + 14.0, ROW + 4.0);
        let response = area
            .ui
            .interact(rect, Id::new(("umbra tab", i)), Sense::click());
        if response.clicked() {
            open = i;
        }
        let selected = open == i;
        response.widget_info(|| {
            WidgetInfo::selected(WidgetType::SelectableLabel, true, selected, name.as_ref())
        });
        let lit = response.hovered() || response.has_focus();
        let fill = accent(if lit {
            0.28
        } else if selected {
            0.18
        } else {
            0.06
        });
        let painter = area.ui.painter();
        painter.rect_filled(
            rect,
            CornerRadius {
                nw: 4,
                ne: 4,
                sw: 0,
                se: 0,
            },
            fill,
        );
        if selected {
            painter.hline(
                rect.x_range(),
                rect.top() + 1.0,
                Stroke::new(2.0, accent(1.0)),
            );
        }
        let color = if selected { Color32::WHITE } else { TEXT };
        painter.galley(rect.center() - galley.size() * 0.5, galley, color);
    }
    menu.tab = open;
    open as i32
}

/// # Safety
/// `canvas` is the one lent for this frame, as in every function below.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_same_line(canvas: *mut Canvas) {
    if let Some(area) = unsafe { &mut (*canvas).menu }.area() {
        area.same_line = true;
    }
}

/// # Safety
/// See `menu_same_line`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_spacing(canvas: *mut Canvas) {
    if let Some(area) = unsafe { &mut (*canvas).menu }.area() {
        area.skip += 6.0;
    }
}

/// # Safety
/// See `menu_same_line`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_separator(canvas: *mut Canvas) {
    if let Some(area) = unsafe { &mut (*canvas).menu }.area() {
        area.same_line = false;
        let rect = area.place(area.width(), 5.0);
        let stroke = Stroke::new(1.0, accent(0.22));
        area.ui
            .painter()
            .hline(rect.x_range(), rect.center().y, stroke);
    }
}

/// # Safety
/// See `menu_same_line`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_indent(canvas: *mut Canvas, by: f32) {
    if let Some(area) = unsafe { &mut (*canvas).menu }.area() {
        area.indent = (area.indent + by).max(0.0);
    }
}

/// # Safety
/// See `menu_same_line`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_begin_disabled(canvas: *mut Canvas, disabled: bool) {
    unsafe { &mut (*canvas).menu }.disabled.push(disabled);
}

/// # Safety
/// See `menu_same_line`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_end_disabled(canvas: *mut Canvas) {
    unsafe { &mut (*canvas).menu }.disabled.pop();
}

/// # Safety
/// `text` is a C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_text(canvas: *mut Canvas, text: *const c_char, color: Rgba) {
    let (menu, text) = unsafe { (&mut (*canvas).menu, borrow(text)) };
    if text.is_empty() {
        // Nothing to draw, and nothing for a same_line before it to join.
        if let Some(area) = menu.area() {
            area.same_line = false;
        }
        return;
    }
    menu.text(&text, color.into());
}

/// # Safety
/// `label` is a C string and `value` is valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_checkbox(
    canvas: *mut Canvas,
    label: *const c_char,
    value: *mut bool,
) -> bool {
    let (menu, label, value) = unsafe { (&mut (*canvas).menu, borrow(label), &mut *value) };
    let shown = visible(&label);
    let Some(area) = menu.area() else {
        return false;
    };
    let font = FontId::proportional(FONT);
    let text = area
        .ui
        .painter()
        .layout_no_wrap(shown.to_owned(), font, TEXT)
        .size()
        .x;
    let width = area.ui.spacing().icon_width + area.ui.spacing().icon_spacing + text + 1.0;
    let Some(mut ui) = menu.child(&label, width) else {
        return false;
    };
    ui.spacing_mut().interact_size.x = 0.0;
    ui.style_mut().wrap_mode = Some(TextWrapMode::Truncate);
    let widgets = &mut ui.visuals_mut().widgets;
    for state in [
        &mut widgets.inactive,
        &mut widgets.hovered,
        &mut widgets.active,
    ] {
        state.fg_stroke.color = if *value { accent(1.0) } else { TEXT };
    }
    ui.add(egui::Checkbox::new(
        value,
        egui::RichText::new(shown).color(TEXT),
    ))
    .changed()
}

/// # Safety
/// `label` is a C string.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_button(canvas: *mut Canvas, label: *const c_char) -> bool {
    let (menu, label) = unsafe { (&mut (*canvas).menu, borrow(label)) };
    let shown = visible(&label);
    let Some(area) = menu.area() else {
        return false;
    };
    let font = FontId::proportional(FONT);
    let text = area
        .ui
        .painter()
        .layout_no_wrap(shown.to_owned(), font, TEXT)
        .size()
        .x;
    let width = text + 2.0 * area.ui.spacing().button_padding.x + 1.0;
    let Some(mut ui) = menu.child(&label, width) else {
        return false;
    };
    ui.add(egui::Button::new(shown).wrap_mode(TextWrapMode::Truncate))
        .clicked()
}

/// # Safety
/// `label` is a C string, `items` points to `count` more and `value` is valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_combo(
    canvas: *mut Canvas,
    label: *const c_char,
    value: *mut i32,
    items: *const *const c_char,
    count: i32,
) -> bool {
    let (menu, label, value, items) = unsafe {
        (
            &mut (*canvas).menu,
            borrow(label),
            &mut *value,
            borrow_all(items, count),
        )
    };
    let Some(width) = menu.area().map(|area| area.control_width()) else {
        return false;
    };
    let Some(mut ui) = menu.child(&label, width) else {
        return false;
    };
    let current = usize::try_from(*value).ok().and_then(|i| items.get(i));
    let mut changed = false;
    ComboBox::from_id_salt("combo")
        .width(ui.available_width())
        .truncate()
        .selected_text(current.map_or("", |item| item.as_ref()))
        .show_ui(&mut ui, |ui| {
            for (i, item) in items.iter().enumerate() {
                let selected = i as i32 == *value;
                if ui.selectable_label(selected, item.as_ref()).clicked() && !selected {
                    *value = i as i32;
                    changed = true;
                }
            }
        });
    menu.label(&label);
    changed
}

/// A slider with a box for typing, which takes `typed_low..=typed_high` where
/// the slider itself goes `low..=high`. `width` of 0 is the usual width.
/// `value` is only written when the user changes it.
///
/// # Safety
/// `label` and `format` are C strings and `value` is valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_slider(
    canvas: *mut Canvas,
    label: *const c_char,
    value: *mut f64,
    low: f64,
    high: f64,
    typed_low: f64,
    typed_high: f64,
    typed_decimals: i32,
    format: *const c_char,
    width: f32,
) -> bool {
    let (menu, label, value, format) = unsafe {
        (
            &mut (*canvas).menu,
            borrow(label),
            &mut *value,
            Format::parse(&borrow(format), typed_decimals),
        )
    };
    let Some(usual) = menu.area().map(|area| area.control_width()) else {
        return false;
    };
    let Some(mut ui) = menu.child(&label, if width > 0.0 { width } else { usual }) else {
        return false;
    };
    let before = *value;
    let gap = ui.spacing().item_spacing.x;
    ui.spacing_mut().slider_width = (ui.available_width() - VALUE_WIDTH - gap).max(30.0);
    let name = visible(&label).to_owned();
    let rail = ui.add(
        Slider::new(value, low..=high)
            .clamping(SliderClamping::Edits)
            .fixed_decimals(format.decimals)
            .show_value(false),
    );
    rail.widget_info(|| WidgetInfo::slider(ui.is_enabled(), before, &name));
    let speed = (high - low) / f64::from(ui.spacing().slider_width);
    number_box(
        &mut ui,
        value,
        speed,
        typed_low,
        typed_high,
        typed_decimals,
        &format,
    );
    menu.label(&label);
    *value != before
}

/// A box to drag or type a number in.
///
/// # Safety
/// `label` and `format` are C strings and `value` is valid.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn menu_number(
    canvas: *mut Canvas,
    label: *const c_char,
    value: *mut f64,
    speed: f64,
    low: f64,
    high: f64,
    format: *const c_char,
    width: f32,
) -> bool {
    let (menu, label, value, format) = unsafe {
        (
            &mut (*canvas).menu,
            borrow(label),
            &mut *value,
            Format::parse(&borrow(format), 0),
        )
    };
    let Some(usual) = menu.area().map(|area| area.control_width()) else {
        return false;
    };
    let Some(mut ui) = menu.child(&label, if width > 0.0 { width } else { usual }) else {
        return false;
    };
    let before = *value;
    ui.spacing_mut().interact_size.x = ui.available_width();
    number_box(
        &mut ui,
        value,
        speed,
        low,
        high,
        format.decimals as i32,
        &format,
    );
    menu.label(&label);
    *value != before
}

fn number_box(
    ui: &mut Ui,
    value: &mut f64,
    speed: f64,
    low: f64,
    high: f64,
    decimals: i32,
    format: &Format,
) {
    let most = (decimals.max(0) as usize).max(format.decimals);
    ui.add(
        DragValue::new(value)
            .speed(speed)
            .range(low..=high)
            .clamp_existing_to_range(false)
            .max_decimals(most)
            .min_decimals(format.decimals)
            .suffix(format.suffix.as_str())
            // Commits when the box is left, so half a number is never clamped.
            .update_while_editing(false)
            .custom_formatter(|v, _| {
                // Digits past the format's own only where the value has them.
                let mut shown = format.decimals;
                while shown < most
                    && (egui::emath::round_to_decimals(v, shown)
                        - egui::emath::round_to_decimals(v, most))
                    .abs()
                        > 1e-9
                {
                    shown += 1;
                }
                format.show(v, shown)
            }),
    );
}
