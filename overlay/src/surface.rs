// SPDX-License-Identifier: GPL-2.0
use super::{Bounds, Error, Workspace};
use raw_window_handle::{HasWindowHandle, RawWindowHandle};
use std::time::{Duration, Instant};
use x11rb::{
    connection::Connection,
    protocol::{
        Event,
        shape::{self, ConnectionExt as _},
        xproto::*,
    },
    rust_connection::RustConnection,
    wrapper::ConnectionExt as _,
};

const MAP_TIMEOUT: Duration = Duration::from_millis(250);

pub(super) struct Surface {
    x: RustConnection,
    id: Window,
    root: Window,
    pub workspace: Option<Workspace>,
    hints: [u32; 9],
    client: Window,
    restore: Option<Window>,
    last_focus: Option<Window>,
    pub attached: Option<Bounds>,
    mapped_at: Option<Instant>,
    pub allowed: bool,
}

impl Surface {
    pub fn new(
        cc: &eframe::CreationContext<'_>,
        workspace: Option<Workspace>,
    ) -> Result<Self, Error> {
        let managed = workspace.is_some();
        let RawWindowHandle::Xlib(handle) = cc.window_handle()?.as_raw() else {
            return Err("X11 window required".into());
        };
        let id = handle.window as u32;
        let (x, screen) = x11rb::connect(None)?;
        let root = x.setup().roots[screen].root;
        if x.get_geometry(id)?.reply()?.depth != 32 {
            return Err("X11 visual has no alpha channel".into());
        }
        x.change_window_attributes(
            id,
            &ChangeWindowAttributesAux::new().override_redirect(u32::from(!managed)),
        )?
        .check()?;
        x.change_property8(
            PropMode::REPLACE,
            id,
            AtomEnum::WM_CLASS,
            AtomEnum::STRING,
            b"umbra\0umbra\0",
        )?
        .check()?;
        let mut hints = [0; 9];
        if let Some(values) = x
            .get_property(false, id, AtomEnum::WM_HINTS, AtomEnum::WM_HINTS, 0, 9)?
            .reply()?
            .value32()
        {
            for (dest, value) in hints.iter_mut().zip(values) {
                *dest = value;
            }
        }
        hints[0] |= 1;
        hints[1] = 0;
        x.change_property32(
            PropMode::REPLACE,
            id,
            AtomEnum::WM_HINTS,
            AtomEnum::WM_HINTS,
            &hints,
        )?
        .check()?;
        let atom =
            |name: &[u8]| -> Result<Atom, Error> { Ok(x.intern_atom(false, name)?.reply()?.atom) };
        x.change_property32(
            PropMode::REPLACE,
            id,
            atom(b"_NET_WM_WINDOW_TYPE")?,
            AtomEnum::ATOM,
            &[if managed {
                atom(b"_NET_WM_WINDOW_TYPE_NORMAL")?
            } else {
                atom(b"_NET_WM_WINDOW_TYPE_NOTIFICATION")?
            }],
        )?
        .check()?;
        x.change_property32(
            PropMode::REPLACE,
            id,
            atom(b"_NET_WM_STATE")?,
            AtomEnum::ATOM,
            &[
                atom(b"_NET_WM_STATE_ABOVE")?,
                atom(b"_NET_WM_STATE_SKIP_TASKBAR")?,
                atom(b"_NET_WM_STATE_SKIP_PAGER")?,
            ],
        )?
        .check()?;
        let surface = Self {
            x,
            root,
            id,
            workspace,
            hints,
            client: 0,
            restore: None,
            last_focus: None,
            attached: None,
            mapped_at: None,
            allowed: false,
        };
        surface.passthrough()?;
        trace!("overlay={id:#x} managed={managed} click_through=true");
        Ok(surface)
    }

    pub fn interactive(&self) -> bool {
        self.restore.is_some()
    }

    pub fn menu_pointer(&self) -> Option<(i32, i32, bool)> {
        let b = self.attached?;
        if !self.interactive() || self.focus().ok()? != self.id {
            return None;
        }
        let p = self.x.query_pointer(self.root).ok()?.reply().ok()?;
        let x = i32::from(p.root_x) - b.x;
        let y = i32::from(p.root_y) - b.y;
        (p.same_screen
            && p.child == self.id
            && (0..b.width).contains(&x)
            && (0..b.height).contains(&y))
        .then_some((x, y, p.mask.contains(KeyButMask::BUTTON1)))
    }

    fn passthrough(&self) -> Result<(), Error> {
        self.x
            .shape_rectangles(
                shape::SO::SET,
                shape::SK::INPUT,
                ClipOrdering::UNSORTED,
                self.id,
                0,
                0,
                &[],
            )?
            .check()?;
        Ok(())
    }

    fn focus(&self) -> Result<Window, Error> {
        Ok(self.x.get_input_focus()?.reply()?.focus)
    }

    fn belongs_to_client(&self, mut w: Window) -> bool {
        // Wine may focus an inner drawable instead of the top-level X11 client.
        for _ in 0..32 {
            if w <= 1 || w == self.id {
                return false;
            }
            if w == self.client {
                return true;
            }
            let Some(tree) = self.x.query_tree(w).ok().and_then(|c| c.reply().ok()) else {
                return false;
            };
            if tree.parent == tree.root {
                break;
            }
            w = tree.parent;
        }
        false
    }

    fn accept_focus(&mut self, enabled: bool) -> Result<(), Error> {
        self.hints[1] = u32::from(enabled);
        self.x
            .change_property32(
                PropMode::REPLACE,
                self.id,
                AtomEnum::WM_HINTS,
                AtomEnum::WM_HINTS,
                &self.hints,
            )?
            .check()?;
        Ok(())
    }

    pub fn open(&mut self) -> Result<(), Error> {
        let previous = self.focus()?;
        if !self.allowed || !self.belongs_to_client(previous) {
            return Err(format!(
                "menu refused: focus={previous:#x} client={:#x} allowed={}",
                self.client, self.allowed
            )
            .into());
        }
        self.restore = Some(previous);
        self.accept_focus(true)?;
        self.x
            .shape_mask(shape::SO::SET, shape::SK::INPUT, self.id, 0, 0, x11rb::NONE)?
            .check()?;
        if let Some(workspace) = &self.workspace {
            workspace.menu(true, false)?;
        }
        let current = self.focus()?;
        if current != self.id && self.belongs_to_client(current) {
            self.x
                .set_input_focus(InputFocus::PARENT, self.id, x11rb::CURRENT_TIME)?
                .check()?;
        }
        if self.focus()? != self.id {
            return Err("menu focus request declined".into());
        }
        trace!("menu opened previous={previous:#x} click_through=false");
        Ok(())
    }

    pub fn close(&mut self, reason: &str) -> Result<(), Error> {
        let Some(previous) = self.restore else {
            return Ok(());
        };
        self.passthrough()?;
        self.accept_focus(false)?;
        let focus = self.focus()?;
        if let Some(workspace) = &self.workspace
            && let Err(e) = workspace.menu(false, focus == self.id && reason == "Insert")
        {
            trace!("Hyprland menu close: {e}");
        }
        self.restore = None;
        trace!("menu closed reason={reason} focus={focus:#x} click_through=true");
        // Never activate a client after the user has moved focus elsewhere.
        if focus == self.id && self.focus()? == self.id && self.belongs_to_client(previous) {
            self.x
                .set_input_focus(InputFocus::POINTER_ROOT, previous, x11rb::CURRENT_TIME)?
                .check()?;
            trace!(
                "focus restored requested={previous:#x} observed={:#x}",
                self.focus()?
            );
        }
        Ok(())
    }

    pub fn observe(&mut self) -> Result<bool, Error> {
        let focus = self.focus()?;
        if self.last_focus != Some(focus) {
            trace!(
                "focus={focus:#x} client={:#x} overlay={:#x} menu={}",
                self.client,
                self.id,
                self.interactive()
            );
            self.last_focus = Some(focus);
        }
        if self.interactive() && focus != self.id {
            self.close("X11 focus lost")?;
        }
        while let Some(event) = self.x.poll_for_event()? {
            match event {
                Event::EnterNotify(e) if e.event == self.client => trace!(
                    "pointer enter client={:#x} mode={:?} server_ms={}",
                    e.event, e.mode, e.time
                ),
                Event::LeaveNotify(e) if e.event == self.client => trace!(
                    "pointer leave client={:#x} mode={:?} server_ms={}",
                    e.event, e.mode, e.time
                ),
                Event::FocusIn(e) if e.event == self.client => {
                    trace!("client focus in mode={:?} detail={:?}", e.mode, e.detail)
                }
                Event::FocusOut(e) if e.event == self.client => {
                    trace!("client focus out mode={:?} detail={:?}", e.mode, e.detail)
                }
                _ => {}
            }
        }
        Ok(self.interactive() || self.belongs_to_client(focus))
    }

    pub fn bind(&mut self, client: Window) -> Result<(), Error> {
        if self.client == client {
            return Ok(());
        }
        self.hide("client changed")?;
        if self.client != 0
            && let Ok(cookie) = self.x.change_window_attributes(
                self.client,
                &ChangeWindowAttributesAux::new().event_mask(EventMask::NO_EVENT),
            )
        {
            let _ = cookie.check();
        }
        if client != 0 {
            self.x
                .change_window_attributes(
                    client,
                    &ChangeWindowAttributesAux::new().event_mask(
                        EventMask::FOCUS_CHANGE | EventMask::ENTER_WINDOW | EventMask::LEAVE_WINDOW,
                    ),
                )?
                .check()?;
            self.x
                .change_property32(
                    PropMode::REPLACE,
                    self.id,
                    AtomEnum::WM_TRANSIENT_FOR,
                    AtomEnum::WINDOW,
                    &[client],
                )?
                .check()?;
        }
        self.client = client;
        trace!("client={client:#x}");
        Ok(())
    }

    pub fn settling_or_hidden(&self) -> bool {
        self.mapped_at.is_none_or(|t| t.elapsed() < MAP_TIMEOUT)
    }

    pub fn align(&mut self, b: Bounds) -> Result<(), Error> {
        let attr = self.x.get_window_attributes(self.id)?.reply()?;
        let visible = attr.map_state == MapState::VIEWABLE;
        if self.workspace.is_some()
            && !visible
            && self.mapped_at.is_some_and(|t| t.elapsed() < MAP_TIMEOUT)
        {
            return Ok(());
        }
        if self.attached == Some(b) && visible {
            let geo = self.x.get_geometry(self.id)?.reply()?;
            if (
                i32::from(geo.x),
                i32::from(geo.y),
                i32::from(geo.width),
                i32::from(geo.height),
            ) == (b.x, b.y, b.width, b.height)
            {
                return Ok(());
            }
        }
        let mut cfg = ConfigureWindowAux::new()
            .x(b.x)
            .y(b.y)
            .width(b.width as u32)
            .height(b.height as u32)
            .stack_mode(StackMode::ABOVE);
        if self.workspace.is_none() && b.sibling != 0 {
            cfg = cfg.sibling(b.sibling);
        }
        self.x.configure_window(self.id, &cfg)?.check()?;
        if !visible {
            self.x.map_window(self.id)?.check()?;
            self.mapped_at = Some(Instant::now());
        }
        if self.attached != Some(b) {
            trace!(
                "attached client={:#x} at {},{} {}x{}",
                b.client, b.x, b.y, b.width, b.height
            );
        }
        self.attached = Some(b);
        Ok(())
    }

    pub fn hide(&mut self, reason: &str) -> Result<(), Error> {
        self.allowed = false;
        self.close(reason)?;
        if self.attached.is_some()
            || self.x.get_window_attributes(self.id)?.reply()?.map_state != MapState::UNMAPPED
        {
            self.x.unmap_window(self.id)?.check()?;
            trace!("hidden reason={reason}");
        }
        self.attached = None;
        self.mapped_at = None;
        Ok(())
    }
}
impl Drop for Surface {
    fn drop(&mut self) {
        let _ = self.hide("shutdown");
    }
}
