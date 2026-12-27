// SPDX-License-Identifier: GPL-2.0
//! Keeps the managed overlay window on the game's Hyprland workspace.
//! A worker thread polls compositor visibility, so `Workspace::update` never waits on it.
use serde_json::Value;
use std::{
    env, fmt,
    io::{self, Read, Write},
    net::Shutdown,
    os::{
        fd::{AsRawFd, FromRawFd},
        unix::{ffi::OsStrExt, net::UnixStream},
    },
    path::{Component, Path, PathBuf},
    sync::{Arc, Mutex, MutexGuard, PoisonError, mpsc},
    thread,
    time::{Duration, Instant},
};

const CLASS: &str = "umbra";
const POLL_INTERVAL: Duration = Duration::from_millis(100);
const SNAPSHOT_MAX_AGE: Duration = Duration::from_millis(500);
/// Short enough that a stalled poll can be retried before its snapshot expires.
const POLL_TIMEOUT: Duration = Duration::from_millis(250);
const RULE_TIMEOUT: Duration = Duration::from_secs(1);
const MAX_RESPONSE_BYTES: usize = 1_048_576;
const MAX_CLIENTS: usize = 256;
const MAX_MONITORS: usize = 32;

#[derive(Debug, PartialEq, Eq)]
enum Failure {
    /// Nothing was learned; the previous snapshot stands until it expires.
    Transient(String),
    /// The compositor contradicted the attachment, so the snapshot is void now.
    Invalid(String),
}

impl fmt::Display for Failure {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let (Self::Transient(message) | Self::Invalid(message)) = self;
        f.write_str(message)
    }
}

fn invalid(message: &str) -> Failure {
    Failure::Invalid(message.to_owned())
}

#[derive(Clone, Copy)]
struct Snapshot {
    checked_at: Instant,
    visible: bool,
    focused: bool,
}

struct State {
    client: u32,
    hidden: bool,
    /// Bumped with `client`, so a poll begun for an earlier window cannot publish.
    generation: u64,
    latest: Option<Snapshot>,
}

impl State {
    fn new() -> Self {
        Self {
            client: 0,
            hidden: true,
            generation: 0,
            latest: None,
        }
    }

    fn update(&mut self, client: u32, hidden: bool) -> Option<(bool, bool)> {
        if self.client != client {
            self.client = client;
            self.generation = self.generation.wrapping_add(1);
            self.latest = None;
        }
        self.hidden = hidden;
        self.latest
            .filter(|s| client != 0 && s.checked_at.elapsed() < SNAPSHOT_MAX_AGE)
            .map(|s| (s.visible, s.focused))
    }

    fn publish(&mut self, generation: u64, result: Result<Snapshot, Failure>) {
        if self.generation != generation {
            return;
        }
        match result {
            Ok(snapshot) => self.latest = Some(snapshot),
            Err(Failure::Transient(_)) => {}
            Err(Failure::Invalid(_)) => self.latest = None,
        }
    }
}

fn lock(state: &Mutex<State>) -> MutexGuard<'_, State> {
    state.lock().unwrap_or_else(PoisonError::into_inner)
}

pub(crate) struct Workspace {
    ipc: Ipc,
    game_pid: u32,
    title: String,
    state: Arc<Mutex<State>>,
    pending_close: Arc<Mutex<bool>>,
    /// Dropping the sender wakes the worker instead of waiting out its interval.
    stop: Option<mpsc::Sender<()>>,
    worker: Option<thread::JoinHandle<()>>,
}

impl Workspace {
    /// Registers the window rule before returning, so call this before the
    /// overlay window exists. The window must have this title and class `umbra`.
    pub(crate) fn start(title: &str, game_pid: u32) -> Result<Self, String> {
        Self::start_at(Ipc::from_env()?, title, game_pid)
    }

    fn start_at(ipc: Ipc, title: &str, game_pid: u32) -> Result<Self, String> {
        if game_pid == 0 {
            return Err("invalid game process".into());
        }
        // The game may not have a window yet; the worker places the rule once it does.
        let game = ipc
            .request("j/clients", POLL_TIMEOUT)
            .and_then(|response| game_client(&clients(&response)?, game_pid))
            .ok();
        let mut rule = Rule::register(
            ipc.clone(),
            title,
            game.as_ref().map(|game| game.workspace.as_str()),
        )
        .map_err(|error| error.to_string())?;
        let state = Arc::new(Mutex::new(State::new()));
        let shared = Arc::clone(&state);
        let pending_close = Arc::new(Mutex::new(false));
        let retry = Arc::clone(&pending_close);
        let (stop, stopped) = mpsc::channel::<()>();
        let worker = thread::Builder::new()
            .name("umbra-workspace".into())
            .spawn(move || {
                let mut failed = false;
                loop {
                    let (client, hidden, generation) = {
                        let state = lock(&shared);
                        (state.client, state.hidden, state.generation)
                    };
                    if let Ok(mut pending) = retry.try_lock()
                        && *pending
                        && Self::change_menu(&rule.ipc, &rule.title, game_pid, false, false).is_ok()
                    {
                        *pending = false;
                        trace!("Hyprland passive menu hint restored");
                    }
                    if client != 0 {
                        let result = poll(&mut rule, game_pid, hidden);
                        match &result {
                            Err(error) if !failed => {
                                trace!("Hyprland client={client:#x} sync failed: {error}")
                            }
                            Ok(_) if failed => trace!("Hyprland client={client:#x} sync recovered"),
                            _ => {}
                        }
                        failed = result.is_err();
                        lock(&shared).publish(generation, result);
                    } else {
                        rule.fullscreen_focus(None, game_pid);
                    }
                    if !matches!(
                        stopped.recv_timeout(POLL_INTERVAL),
                        Err(mpsc::RecvTimeoutError::Timeout)
                    ) {
                        break;
                    }
                }
            })
            .map_err(|error| format!("overlay workspace thread: {error}"))?;
        Ok(Self {
            ipc,
            game_pid,
            title: title.to_owned(),
            state,
            pending_close,
            stop: Some(stop),
            worker: Some(worker),
        })
    }

    /// Only an explicit Insert transition may request compositor activation.
    /// The polling worker must never reassert no_focus over an open menu.
    pub fn menu(&self, open: bool, restore: bool) -> Result<(), String> {
        let mut pending = self
            .pending_close
            .lock()
            .unwrap_or_else(PoisonError::into_inner);
        let result = Self::change_menu(&self.ipc, &self.title, self.game_pid, open, restore);
        *pending = !open && result.is_err();
        result.map_err(|e| e.to_string())
    }

    fn change_menu(
        ipc: &Ipc,
        title: &str,
        game_pid: u32,
        open: bool,
        restore: bool,
    ) -> Result<(), Failure> {
        let request = |cmd: &str| ipc.request(cmd, POLL_TIMEOUT);
        let listed = clients(&request("j/clients")?)?;
        let pid = std::process::id();
        let overlay = overlay_client(&listed, pid, title)
            .ok_or_else(|| invalid("unverified Hyprland overlay"))?;
        let set_focusable = |enabled: bool| {
            let cmd = format!(
                r#"dispatch hl.dsp.window.set_prop({{ window = "address:{}", prop = "no_focus", value = "{}" }})"#,
                overlay.address,
                u8::from(!enabled)
            );
            acknowledged(&request(&cmd)?)
        };
        let activate = || -> Result<(), Failure> {
            let game = game_client(&listed, game_pid)?;
            if game.workspace_key != overlay.workspace_key || !game.visible || !overlay.visible {
                return Err(invalid(
                    "menu and game are not visible on the same workspace",
                ));
            }
            let active: Value = serde_json::from_str(&request("j/activewindow")?)
                .map_err(|_| invalid("invalid active window"))?;
            let (owner, from, to) = if open {
                (game_pid, &game, &overlay)
            } else {
                (pid, &overlay, &game)
            };
            if !has_pid(&active, owner) || active["address"].as_str() != Some(&from.address) {
                if !open
                    || (has_pid(&active, pid)
                        && active["address"].as_str() == Some(&overlay.address))
                {
                    return Ok(());
                }
                return Err(invalid("focus moved away from the game"));
            }
            let cmd = format!(
                r#"dispatch hl.dsp.focus({{ window = "address:{}" }})"#,
                to.address
            );
            acknowledged(&request(&cmd)?)?;
            trace!("Hyprland activation requested menu={open}");
            Ok(())
        };
        if open {
            set_focusable(true)?;
            activate()
        } else {
            let result = if restore { activate() } else { Ok(()) };
            set_focusable(false)?;
            result
        }
    }

    /// `client` is the game's current X11 window, 0 for none. `hidden` means the
    /// overlay is not expected in Hyprland's client list yet. Returns the game's
    /// `(visible, focused)`, or `None` without a snapshot from the last 500 ms.
    pub(crate) fn update(&self, client: u32, hidden: bool) -> Option<(bool, bool)> {
        lock(&self.state).update(client, hidden)
    }
}

impl Drop for Workspace {
    fn drop(&mut self) {
        drop(self.stop.take());
        if let Some(worker) = self.worker.take() {
            // The worker owns the rule, so joining also waits for its removal.
            let _ = worker.join();
        }
    }
}

fn poll(rule: &mut Rule, game_pid: u32, hidden: bool) -> Result<Snapshot, Failure> {
    let checked_at = Instant::now();
    let overlay_pid = std::process::id();
    let listed = clients(&rule.ipc.request("j/clients", POLL_TIMEOUT)?)?;
    let game = game_client(&listed, game_pid)?;
    if rule.workspace.as_ref() != Some(&game.workspace) {
        rule.install(Some(&game.workspace))?;
    }
    let mut request = |request: &str| rule.ipc.request(request, POLL_TIMEOUT);
    let listed = sync_clients(
        listed,
        game_pid,
        overlay_pid,
        &rule.title,
        hidden,
        &mut request,
    )?;
    let monitors = request("j/monitors")?;
    let active = request("j/activewindow")?;
    if let Ok(window) = serde_json::from_str::<Value>(&active) {
        let owner = if has_pid(&window, game_pid) {
            "game"
        } else if has_pid(&window, overlay_pid) {
            "overlay"
        } else if window.get("pid").is_some() {
            "other"
        } else {
            "none"
        };
        let monitor = window["monitor"].as_i64();
        let state = (owner, monitor, game.monitor);
        if rule.last_active != Some(state) {
            trace!(
                "Hyprland active={owner} active_window_monitor={monitor:?} game_monitor={}",
                game.monitor
            );
            rule.last_active = Some(state);
        }
    }
    let (visible, focused) = game_visibility(&listed, &monitors, &active, game_pid, overlay_pid)
        .ok_or_else(|| invalid("invalid Hyprland visibility"))?;
    let fullscreen = unique_client(&listed, game_pid).is_some_and(|w| w["fullscreen"] == 2);
    let target = overlay_client(&listed, overlay_pid, &rule.title)
        .filter(|w| {
            visible && focused && fullscreen && !hidden && w.visible && w.monitor == game.monitor
        })
        .map(|w| (game.address, w.address));
    rule.fullscreen_focus(target, game_pid);
    Ok(Snapshot {
        checked_at,
        visible,
        focused,
    })
}

struct Rule {
    ipc: Ipc,
    title: String,
    handle: String,
    focus_target: Option<(String, String)>,
    last_active: Option<(&'static str, Option<i64>, i64)>,
    workspace: Option<String>,
}

impl Rule {
    fn register(ipc: Ipc, title: &str, workspace: Option<&str>) -> Result<Self, Failure> {
        let pid = std::process::id();
        if title != format!("umbra_overlay_{pid}") {
            return Err(invalid("invalid overlay rule title"));
        }
        // Built before the request so that a lost reply still cleans up on drop.
        let mut rule = Self {
            ipc,
            title: title.to_owned(),
            handle: format!("umbra_overlay_rule_{pid}"),
            focus_target: None,
            last_active: None,
            workspace: None,
        };
        rule.install(workspace)?;
        Ok(rule)
    }

    fn fullscreen_focus(&mut self, target: Option<(String, String)>, game_pid: u32) {
        if self.focus_target == target {
            return;
        }
        let pid = std::process::id();
        let key = format!("umbra_focus_{pid}");
        let stop = format!("if _G.{key} then _G.{key}() end");
        let command = if let Some((game, overlay)) = &target {
            let script = include_str!("fullscreen_focus.lua");
            format!(
                "eval {stop}; (function()\n{script}\nend)()({key:?}, {game_pid}, {pid}, {game:?}, {overlay:?})"
            )
        } else {
            format!("eval {stop}")
        };
        match self
            .ipc
            .request(&command, POLL_TIMEOUT)
            .and_then(|r| acknowledged(&r))
        {
            Ok(()) => {
                trace!(
                    "Hyprland fullscreen click-to-focus requested={}",
                    target.is_some()
                );
                self.focus_target = target;
            }
            Err(e) => trace!("Hyprland fullscreen focus request failed: {e}"),
        }
    }

    fn install(&mut self, workspace: Option<&str>) -> Result<(), Failure> {
        let placement = workspace.map_or_else(String::new, |workspace| {
            format!(
                ", workspace = {}",
                lua_string(&format!("{workspace} silent"))
            )
        });
        let request = format!(
            "eval if _G.{handle} then _G.{handle}:set_enabled(false) end; _G.{handle} = hl.window_rule({{ name = {name}, match = {{ initial_title = {title} }}, float = true, no_initial_focus = true, no_focus = true, no_anim = true, decorate = false, border_size = 0, no_blur = true, no_shadow = true, no_dim = true, rounding = 0{placement} }}); assert(_G.{handle}:is_enabled())",
            handle = self.handle,
            name = lua_string(&self.handle),
            title = lua_string(&format!("^{}$", self.title)),
        );
        acknowledged(&self.ipc.request(&request, RULE_TIMEOUT)?)?;
        trace!(
            "Hyprland rule={} no_blur=true workspace={workspace:?}",
            self.handle
        );
        self.workspace = workspace.map(str::to_owned);
        Ok(())
    }
}

impl Drop for Rule {
    fn drop(&mut self) {
        let request = format!(
            "eval if _G.{focus} then _G.{focus}() end; if _G.{handle} then _G.{handle}:set_enabled(false); _G.{handle} = nil end",
            focus = format!("umbra_focus_{}", std::process::id()),
            handle = self.handle
        );
        if let Err(error) = self
            .ipc
            .request(&request, RULE_TIMEOUT)
            .and_then(|response| acknowledged(&response))
        {
            eprintln!("Umbra overlay rule cleanup: {error}");
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
struct Client {
    address: String,
    /// Opaque identity for comparisons; `workspace` is the dispatcher selector.
    workspace_key: String,
    workspace: String,
    monitor: i64,
    visible: bool,
}

/// Workspace identity across Hyprland JSON schemas. Numbered builds give `id`
/// (0 = none); newer ones give a string `address` ("" = none) and no `id`.
/// `Some(None)` is "no workspace"; `None` is malformed.
fn workspace_key(workspace: &Value) -> Option<Option<String>> {
    if let Some(id) = workspace.get("id") {
        let id = i32::try_from(id.as_i64()?).ok()?;
        return Some((id != 0).then(|| format!("id:{id}")));
    }
    let address = workspace.get("address")?.as_str()?;
    if address.len() > 256 || address.chars().any(char::is_control) {
        return None;
    }
    Some((!address.is_empty()).then(|| format!("address:{address}")))
}

fn clients(response: &str) -> Result<Vec<Value>, Failure> {
    serde_json::from_str::<Vec<Value>>(response)
        .ok()
        .filter(|clients| clients.len() <= MAX_CLIENTS)
        .ok_or_else(|| invalid("invalid Hyprland clients"))
}

fn has_pid(client: &Value, pid: u32) -> bool {
    client.get("pid").and_then(Value::as_i64) == Some(i64::from(pid))
}

fn unique_client(clients: &[Value], pid: u32) -> Option<&Value> {
    let mut matches = clients.iter().filter(|client| has_pid(client, pid));
    let client = matches.next()?;
    matches.next().is_none().then_some(client)
}

fn parse_client(client: &Value) -> Option<Client> {
    let address = client.get("address")?.as_str()?;
    let digits = address.strip_prefix("0x")?;
    if !digits.bytes().all(|byte| byte.is_ascii_hexdigit())
        || u64::from_str_radix(digits, 16).ok()? == 0
        || !client.get("xwayland")?.as_bool()?
    {
        return None;
    }
    let raw_workspace = client.get("workspace")?;
    let workspace_key = workspace_key(raw_workspace)??;
    let name = raw_workspace.get("name")?.as_str()?;
    if name.is_empty() || name.len() > 256 || name.chars().any(char::is_control) {
        return None;
    }
    // Numeric selectors cannot address negative named workspace IDs safely.
    let workspace = match raw_workspace.get("id").and_then(Value::as_i64) {
        Some(id) if id > 0 => id.to_string(),
        _ if name.starts_with("special:") => name.to_owned(),
        _ => format!("name:{name}"),
    };
    let monitor = client.get("monitor")?.as_i64().filter(|&id| id >= 0)?;
    Some(Client {
        address: address.to_owned(),
        workspace_key,
        workspace,
        monitor,
        visible: shown(client)?,
    })
}

fn shown(client: &Value) -> Option<bool> {
    let mapped = client.get("mapped")?.as_bool()?;
    let hidden = client.get("hidden")?.as_bool()?;
    let visible = client.get("visible")?.as_bool()?;
    Some(mapped && !hidden && visible)
}

fn game_client(clients: &[Value], pid: u32) -> Result<Client, Failure> {
    unique_client(clients, pid)
        .and_then(parse_client)
        .ok_or_else(|| invalid("unique Hyprland game unavailable"))
}

fn overlay_client(clients: &[Value], pid: u32, title: &str) -> Option<Client> {
    let client = unique_client(clients, pid)?;
    if client.get("class")?.as_str()? != CLASS
        || client.get("title")?.as_str()? != title
        || client.get("pinned")?.as_bool()?
    {
        return None;
    }
    parse_client(client)
}

/// Moves our own window onto the game's workspace and returns the client list
/// that proves it is there.
fn sync_clients(
    listed: Vec<Value>,
    game_pid: u32,
    overlay_pid: u32,
    title: &str,
    hidden: bool,
    request: &mut impl FnMut(&str) -> Result<String, Failure>,
) -> Result<Vec<Value>, Failure> {
    let game = game_client(&listed, game_pid)?;
    if !listed.iter().any(|client| has_pid(client, overlay_pid)) {
        return if hidden {
            Ok(listed)
        } else {
            // Hyprland can list an Xwayland window after X11 reports it viewable.
            Err(Failure::Transient("Hyprland overlay not listed yet".into()))
        };
    }
    let overlay = overlay_client(&listed, overlay_pid, title)
        .ok_or_else(|| invalid("unique unpinned Hyprland overlay unavailable"))?;
    let selector = lua_string(&format!("address:{}", overlay.address));
    let allowed_over_fullscreen = unique_client(&listed, overlay_pid)
        .and_then(|client| client.get("allowedOverFullscreen"))
        .and_then(Value::as_bool);
    if allowed_over_fullscreen == Some(false) {
        acknowledged(&request(&format!(
            "dispatch hl.dsp.window.alter_zorder({{ mode = \"top\", window = {selector} }})"
        ))?)?;
    }
    if overlay.workspace_key != game.workspace_key {
        acknowledged(&request(&format!(
            "dispatch hl.dsp.window.move({{ window = {selector}, workspace = {}, follow = false }})",
            lua_string(&game.workspace)
        ))?)?;
    }
    let checked = clients(&request("j/clients")?)?;
    let attached = overlay_client(&checked, overlay_pid, title).is_some_and(|client| {
        client.address == overlay.address && client.workspace_key == game.workspace_key
    });
    if !attached || game_client(&checked, game_pid)? != game {
        return Err(invalid("Hyprland overlay linkage changed"));
    }
    Ok(checked)
}

#[derive(Clone, Copy)]
struct Area {
    x: i64,
    y: i64,
    width: i64,
    height: i64,
}

impl Area {
    fn of(client: &Value) -> Option<Self> {
        let pair = |key| match client.get(key)?.as_array()?.as_slice() {
            [a, b] => Some((
                i64::from(i32::try_from(a.as_i64()?).ok()?),
                i64::from(i32::try_from(b.as_i64()?).ok()?),
            )),
            _ => None,
        };
        let (x, y) = pair("at")?;
        let (width, height) = pair("size")?;
        Some(Self {
            x,
            y,
            width,
            height,
        })
    }

    fn is_empty(self) -> bool {
        self.width <= 0 || self.height <= 0
    }

    fn overlaps(self, other: Self) -> bool {
        !self.is_empty()
            && !other.is_empty()
            && self.x < other.x + other.width
            && other.x < self.x + self.width
            && self.y < other.y + other.height
            && other.y < self.y + self.height
    }
}

/// Visibility and focus are independent: on several monitors the game can stay
/// in view while another window has focus.
fn game_visibility(
    clients: &[Value],
    monitors: &str,
    active: &str,
    game_pid: u32,
    overlay_pid: u32,
) -> Option<(bool, bool)> {
    let raw_game = unique_client(clients, game_pid)?;
    let game = parse_client(raw_game)?;
    let monitors = serde_json::from_str::<Vec<Value>>(monitors).ok()?;
    if monitors.len() > MAX_MONITORS {
        return None;
    }
    let mut matches = monitors
        .iter()
        .filter(|monitor| monitor.get("id").and_then(Value::as_i64) == Some(game.monitor));
    let monitor = matches.next()?;
    if matches.next().is_some() {
        return None;
    }
    let enabled = !monitor.get("disabled")?.as_bool()? && monitor.get("dpmsStatus")?.as_bool()?;
    let active_workspace = workspace_key(monitor.get("activeWorkspace")?)?;
    let shown_workspace = workspace_key(monitor.get("specialWorkspace")?)?.or(active_workspace);
    let active = serde_json::from_str::<Value>(active).ok()?;
    active.as_object()?;
    let focused = has_pid(&active, game_pid)
        && active.get("address").and_then(Value::as_str) == Some(&game.address);
    if !game.visible || !enabled || shown_workspace.as_ref() != Some(&game.workspace_key) {
        return Some((false, false));
    }
    let area = Area::of(raw_game).filter(|area| !area.is_empty())?;
    let game_rank = raw_game.get("focusHistoryID")?.as_i64()?;
    if game_rank < 0 {
        return Some((false, false));
    }
    for client in clients {
        if has_pid(client, game_pid)
            || has_pid(client, overlay_pid)
            || client.get("monitor")?.as_i64()? != game.monitor
            || workspace_key(client.get("workspace")?)?.as_ref() != Some(&game.workspace_key)
            || !shown(client)?
        {
            continue;
        }
        let rank = client.get("focusHistoryID")?.as_i64()?;
        if (rank < 0 || rank < game_rank) && area.overlaps(Area::of(client)?) {
            return Some((false, false));
        }
    }
    Some((true, focused))
}

fn lua_string(value: &str) -> String {
    use fmt::Write as _;
    let mut escaped = String::from("\"");
    for character in value.chars() {
        match character {
            '\\' => escaped.push_str("\\\\"),
            '"' => escaped.push_str("\\\""),
            character if character.is_control() => {
                for byte in character.to_string().bytes() {
                    let _ = write!(escaped, "\\{byte:03}");
                }
            }
            character => escaped.push(character),
        }
    }
    escaped.push('"');
    escaped
}

fn acknowledged(response: &str) -> Result<(), Failure> {
    if response.trim() == "ok" {
        return Ok(());
    }
    let response: String = response.chars().take(256).collect();
    Err(Failure::Invalid(format!(
        "Hyprland rejected overlay request: {response}"
    )))
}

#[derive(Clone)]
struct Ipc {
    socket: PathBuf,
}

impl Ipc {
    fn from_env() -> Result<Self, String> {
        let runtime = env::var_os("XDG_RUNTIME_DIR")
            .map(PathBuf::from)
            .filter(|path| path.is_absolute())
            .ok_or("XDG runtime directory unavailable")?;
        let signature =
            env::var_os("HYPRLAND_INSTANCE_SIGNATURE").ok_or("Hyprland instance unavailable")?;
        Self::new(&runtime, Path::new(&signature))
    }

    fn new(runtime: &Path, signature: &Path) -> Result<Self, String> {
        let mut components = signature.components();
        if !matches!(components.next(), Some(Component::Normal(_))) || components.next().is_some() {
            return Err("invalid Hyprland instance signature".into());
        }
        Ok(Self {
            socket: runtime.join("hypr").join(signature).join(".socket.sock"),
        })
    }

    fn request(&self, request: &str, timeout: Duration) -> Result<String, Failure> {
        self.exchange(request, timeout)
            .map_err(|error| Failure::Transient(format!("Hyprland IPC: {error}")))
    }

    fn exchange(&self, request: &str, timeout: Duration) -> io::Result<String> {
        let deadline = Instant::now() + timeout;
        let mut stream = connect(&self.socket, timeout)?;
        stream.set_write_timeout(Some(remaining(deadline)?))?;
        stream.write_all(request.as_bytes())?;
        stream.shutdown(Shutdown::Write)?;
        let mut response = Vec::new();
        let mut buffer = [0; 8192];
        loop {
            stream.set_read_timeout(Some(remaining(deadline)?))?;
            let count = stream.read(&mut buffer)?;
            if count == 0 {
                break;
            }
            if response.len() + count > MAX_RESPONSE_BYTES {
                return Err(io::Error::other("response too large"));
            }
            response.extend_from_slice(&buffer[..count]);
        }
        String::from_utf8(response).map_err(io::Error::other)
    }
}

fn remaining(deadline: Instant) -> io::Result<Duration> {
    deadline
        .checked_duration_since(Instant::now())
        .filter(|remaining| !remaining.is_zero())
        .ok_or_else(|| io::ErrorKind::TimedOut.into())
}

/// `UnixStream::connect` blocks for as long as the listener's backlog is full.
/// Linux bounds that wait by the socket's send timeout, set here beforehand.
fn connect(path: &Path, timeout: Duration) -> io::Result<UnixStream> {
    let bytes = path.as_os_str().as_bytes();
    // SAFETY: sockaddr_un is plain data for which all zeroes is a valid value.
    let mut address: libc::sockaddr_un = unsafe { std::mem::zeroed() };
    if bytes.len() >= address.sun_path.len() || bytes.contains(&0) {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    address.sun_family = libc::AF_UNIX as libc::sa_family_t;
    for (target, &byte) in address.sun_path.iter_mut().zip(bytes) {
        *target = byte as libc::c_char;
    }
    // SAFETY: socket() takes no pointers and its result is checked below.
    let fd = unsafe { libc::socket(libc::AF_UNIX, libc::SOCK_STREAM | libc::SOCK_CLOEXEC, 0) };
    if fd < 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: fd is a new open socket that nothing else owns.
    let stream = unsafe { UnixStream::from_raw_fd(fd) };
    stream.set_write_timeout(Some(timeout))?;
    // SAFETY: address is initialized, NUL terminated and outlives the call.
    let status = unsafe {
        libc::connect(
            stream.as_raw_fd(),
            (&raw const address).cast(),
            size_of::<libc::sockaddr_un>() as libc::socklen_t,
        )
    };
    if status < 0 {
        return Err(io::Error::last_os_error());
    }
    Ok(stream)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;
    use std::os::unix::net::UnixListener;

    const GAME: u32 = 41;
    const OVERLAY: u32 = 42;
    const TITLE: &str = "umbra_overlay_42";

    fn fixture(overlay_workspace: i32) -> Value {
        json!([
            { "pid": 41, "address": "0x41", "workspace": { "id": -1337, "name": "ga\"me\\slot" },
              "monitor": 0, "xwayland": true, "mapped": true, "hidden": false, "visible": true,
              "at": [0, 0], "size": [1920, 1080], "focusHistoryID": 1 },
            { "pid": 42, "address": "0x42", "class": "umbra", "title": TITLE,
              "workspace": { "id": overlay_workspace, "name": "ga\"me\\slot" },
              "monitor": 0, "xwayland": true, "mapped": true, "hidden": false, "visible": true,
              "at": [0, 0], "size": [1920, 1080], "focusHistoryID": 0, "pinned": false }
        ])
    }

    fn sync(
        listed: &Value,
        hidden: bool,
        mut request: impl FnMut(&str) -> Result<String, Failure>,
    ) -> Result<(), Failure> {
        sync_clients(
            listed.as_array().unwrap().clone(),
            GAME,
            OVERLAY,
            TITLE,
            hidden,
            &mut request,
        )
        .map(drop)
    }

    /// Runs a sync whose dispatches succeed and whose recheck returns `checked`.
    fn sync_calls(listed: &Value, checked: &Value) -> (Result<(), Failure>, Vec<String>) {
        let mut calls = Vec::new();
        let result = sync(listed, false, |request| {
            calls.push(request.to_owned());
            Ok(if request == "j/clients" {
                checked.to_string()
            } else {
                "ok".into()
            })
        });
        (result, calls)
    }

    #[test]
    fn moves_only_owned_overlay_silently_and_checks_the_result() {
        let (result, calls) = sync_calls(&fixture(2), &fixture(-1337));
        assert_eq!(result, Ok(()));
        assert_eq!(
            calls,
            [
                r#"dispatch hl.dsp.window.move({ window = "address:0x42", workspace = "name:ga\"me\\slot", follow = false })"#,
                "j/clients",
            ]
        );
    }

    #[test]
    fn raises_overlay_only_when_disallowed_over_fullscreen() {
        for allowed in [false, true] {
            let mut listed = fixture(-1337);
            listed[1]["allowedOverFullscreen"] = allowed.into();
            let (result, calls) = sync_calls(&listed, &listed);
            assert_eq!(result, Ok(()));
            let mut expected = Vec::new();
            if !allowed {
                expected.push(
                    r#"dispatch hl.dsp.window.alter_zorder({ mode = "top", window = "address:0x42" })"#,
                );
            }
            expected.push("j/clients");
            assert_eq!(calls, expected);
        }
    }

    #[test]
    fn rejects_failed_ack_and_unverified_move() {
        let mut count = 0;
        let rejected = sync(&fixture(2), false, |_| {
            count += 1;
            Ok("rejected".into())
        });
        assert!(matches!(rejected, Err(Failure::Invalid(_))));
        assert_eq!(count, 1);
        let (unmoved, _) = sync_calls(&fixture(2), &fixture(2));
        assert!(matches!(unmoved, Err(Failure::Invalid(_))));
    }

    #[test]
    fn never_dispatches_without_a_verified_overlay() {
        let no_dispatch = |_: &str| -> Result<String, Failure> { panic!("must not dispatch") };
        let mut absent = fixture(2);
        absent.as_array_mut().unwrap().truncate(1);
        assert_eq!(sync(&absent, true, no_dispatch), Ok(()));
        assert!(matches!(
            sync(&absent, false, no_dispatch),
            Err(Failure::Transient(_))
        ));
        let mut two_games = absent.clone();
        two_games.as_array_mut().unwrap().push(absent[0].clone());
        assert!(sync(&two_games, true, no_dispatch).is_err());
        for (key, value) in [
            ("class", json!("other")),
            ("title", json!("Umbra")),
            ("pinned", json!(true)),
            ("xwayland", json!(false)),
            ("address", json!("0x42\" }) evil(")),
        ] {
            let mut foreign = fixture(2);
            foreign[1][key] = value;
            assert!(matches!(
                sync(&foreign, false, no_dispatch),
                Err(Failure::Invalid(_))
            ));
        }
    }

    #[test]
    fn workspace_selectors_cover_both_json_schemas() {
        for (workspace, key, selector) in [
            (json!({ "id": 3, "name": "web" }), "id:3", "3"),
            (
                json!({ "id": -98, "name": "special:x" }),
                "id:-98",
                "special:x",
            ),
            (
                json!({ "address": "ab", "name": "3" }),
                "address:ab",
                "name:3",
            ),
        ] {
            let mut listed = fixture(2);
            listed[0]["workspace"] = workspace;
            let game = game_client(listed.as_array().unwrap(), GAME).unwrap();
            assert_eq!((&*game.workspace_key, &*game.workspace), (key, selector));
        }
        let mut none = fixture(2);
        none[0]["workspace"] = json!({ "address": "", "name": "" });
        assert!(game_client(none.as_array().unwrap(), GAME).is_err());
    }

    fn monitors() -> Value {
        json!([{ "id": 0, "disabled": false, "dpmsStatus": true,
                 "activeWorkspace": { "id": -1337, "name": "game" },
                 "specialWorkspace": { "id": 0, "name": "" } }])
    }

    fn visibility(listed: &Value, monitors: &Value, active: &Value) -> Option<(bool, bool)> {
        game_visibility(
            listed.as_array().unwrap(),
            &monitors.to_string(),
            &active.to_string(),
            GAME,
            OVERLAY,
        )
    }

    #[test]
    fn visibility_follows_monitor_workspace_and_focus() {
        let listed = fixture(-1337);
        let game = json!({ "pid": 41, "address": "0x41" });
        assert_eq!(visibility(&listed, &monitors(), &game), Some((true, true)));
        assert_eq!(
            visibility(&listed, &monitors(), &json!({})),
            Some((true, false))
        );
        for (key, value) in [
            ("dpmsStatus", json!(false)),
            ("disabled", json!(true)),
            ("activeWorkspace", json!({ "id": 2 })),
            ("specialWorkspace", json!({ "id": -99 })),
        ] {
            let mut changed = monitors();
            changed[0][key] = value;
            assert_eq!(visibility(&listed, &changed, &game), Some((false, false)));
        }
        assert_eq!(visibility(&listed, &json!([]), &game), None);
    }

    #[test]
    fn only_a_more_recent_overlapping_window_covers_the_game() {
        let game = json!({ "pid": 41, "address": "0x41" });
        for (rank, at, size, visible) in [
            (0, [100, 100], [400, 400], false),
            (-1, [100, 100], [400, 400], false),
            (2, [100, 100], [400, 400], true),
            (0, [1920, 0], [400, 400], true),
            (0, [100, 100], [0, 0], true),
        ] {
            let mut listed = fixture(-1337);
            let mut other = listed[0].clone();
            // Hyprland reports -1 for an X11 window without a known process.
            other["pid"] = json!(-1);
            other["focusHistoryID"] = json!(rank);
            other["at"] = json!(at);
            other["size"] = json!(size);
            listed.as_array_mut().unwrap().push(other);
            assert_eq!(
                visibility(&listed, &monitors(), &game),
                Some((visible, visible)),
                "rank {rank} at {at:?} size {size:?}"
            );
        }
    }

    fn snapshot(age: Duration) -> Snapshot {
        Snapshot {
            checked_at: Instant::now().checked_sub(age).unwrap(),
            visible: true,
            focused: false,
        }
    }

    #[test]
    fn snapshot_survives_a_missed_reply_but_not_expiry_or_contradiction() {
        let mut state = State::new();
        assert_eq!(state.update(7, true), None);
        let generation = state.generation;
        state.publish(generation, Ok(snapshot(Duration::ZERO)));
        assert_eq!(state.update(7, false), Some((true, false)));
        state.publish(generation, Err(Failure::Transient("late".into())));
        assert_eq!(state.update(7, false), Some((true, false)));
        state.publish(generation, Err(invalid("gone")));
        assert_eq!(state.update(7, false), None);
        state.publish(generation, Ok(snapshot(SNAPSHOT_MAX_AGE)));
        assert_eq!(state.update(7, false), None);
    }

    #[test]
    fn snapshot_cannot_follow_a_replaced_or_lost_client() {
        let mut state = State::new();
        state.update(7, true);
        let started = state.generation;
        state.publish(started, Ok(snapshot(Duration::ZERO)));
        assert_eq!(state.update(8, true), None);
        state.publish(started, Ok(snapshot(Duration::ZERO)));
        assert_eq!(state.update(8, true), None);
        assert_eq!(state.update(0, true), None);
        assert_eq!(state.update(7, true), None);
        state.publish(started, Ok(snapshot(Duration::ZERO)));
        assert_eq!(state.update(7, true), None);
    }

    struct TempDir(PathBuf);

    impl TempDir {
        fn new(name: &str) -> Self {
            let path = env::temp_dir().join(format!("umbra-{name}-{}", std::process::id()));
            std::fs::create_dir(&path).unwrap();
            Self(path)
        }
    }

    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = std::fs::remove_dir_all(&self.0);
        }
    }

    fn wait_for(what: &str, mut done: impl FnMut() -> bool) {
        let deadline = Instant::now() + Duration::from_secs(5);
        while !done() {
            assert!(Instant::now() < deadline, "timed out waiting for {what}");
            thread::sleep(Duration::from_millis(10));
        }
    }

    struct Fake {
        active: Value,
        clients: Value,
        calls: Vec<String>,
        /// Closes connections without replying.
        silent: bool,
    }

    /// Stands in for the compositor on a private socket until the test ends.
    fn fake_compositor(ipc: &Ipc, clients: Value) -> Arc<Mutex<Fake>> {
        std::fs::create_dir_all(ipc.socket.parent().unwrap()).unwrap();
        let listener = UnixListener::bind(&ipc.socket).unwrap();
        let fake = Arc::new(Mutex::new(Fake {
            active: clients[0].clone(),
            clients,
            calls: Vec::new(),
            silent: false,
        }));
        let shared = Arc::clone(&fake);
        thread::spawn(move || {
            for stream in listener.incoming() {
                let mut stream = stream.unwrap();
                let mut request = String::new();
                stream.read_to_string(&mut request).unwrap();
                let mut fake = shared.lock().unwrap();
                if fake.silent {
                    continue;
                }
                let reply = match request.as_str() {
                    "j/clients" => fake.clients.to_string(),
                    "j/monitors" => monitors().to_string(),
                    "j/activewindow" => fake.active.to_string(),
                    _ => {
                        if request.starts_with("dispatch hl.dsp.window.move") {
                            let workspace = fake.clients[0]["workspace"].clone();
                            fake.clients[1]["workspace"] = workspace;
                        }
                        fake.calls.push(request);
                        "ok".into()
                    }
                };
                let _ = stream.write_all(reply.as_bytes());
            }
        });
        fake
    }

    #[test]
    fn menu_can_take_focus_only_from_its_game_and_return_it_only_if_still_owned() {
        let directory = TempDir::new("menu");
        let ipc = Ipc::new(&directory.0, Path::new("test")).unwrap();
        let pid = std::process::id();
        let title = format!("umbra_overlay_{pid}");
        let mut listed = fixture(-1337);
        listed[1]["pid"] = pid.into();
        listed[1]["title"] = title.as_str().into();
        let fake = fake_compositor(&ipc, listed.clone());
        let workspace = Workspace::start_at(ipc, &title, GAME).unwrap();
        workspace.menu(true, false).unwrap();
        {
            let mut state = fake.lock().unwrap();
            assert!(state.calls[1].contains(r#"prop = "no_focus", value = "0""#));
            assert_eq!(
                state.calls[2],
                r#"dispatch hl.dsp.focus({ window = "address:0x42" })"#
            );
            state.active = listed[1].clone();
        }
        workspace.menu(false, true).unwrap();
        {
            let mut state = fake.lock().unwrap();
            assert_eq!(
                state.calls[3],
                r#"dispatch hl.dsp.focus({ window = "address:0x41" })"#
            );
            assert!(state.calls[4].contains(r#"prop = "no_focus", value = "1""#));
            state.active = json!({"pid":999, "address":"0x999"});
            state.calls.clear();
        }
        workspace.menu(false, true).unwrap();
        assert!(workspace.menu(true, false).is_err());
        assert!(
            fake.lock()
                .unwrap()
                .calls
                .iter()
                .all(|cmd| !cmd.contains("dsp.focus("))
        );
    }

    #[test]
    fn failed_menu_close_retries_only_the_passive_hint() {
        let directory = TempDir::new("cleanup");
        let ipc = Ipc::new(&directory.0, Path::new("test")).unwrap();
        let pid = std::process::id();
        let title = format!("umbra_overlay_{pid}");
        let mut listed = fixture(-1337);
        listed[1]["pid"] = pid.into();
        listed[1]["title"] = title.as_str().into();
        let fake = fake_compositor(&ipc, listed.clone());
        let workspace = Workspace::start_at(ipc, &title, GAME).unwrap();
        workspace.menu(true, false).unwrap();
        {
            let mut state = fake.lock().unwrap();
            state.active = listed[1].clone();
            state.calls.clear();
            state.silent = true;
        }
        assert!(workspace.menu(false, true).is_err());
        fake.lock().unwrap().silent = false;
        wait_for("passive hint retry", || {
            !fake.lock().unwrap().calls.is_empty()
        });
        let state = fake.lock().unwrap();
        assert_eq!(state.calls.len(), 1);
        assert!(state.calls[0].contains(r#"prop = "no_focus", value = "1""#));
    }

    #[test]
    fn focus_policy_follows_fullscreen_and_menu_ownership() {
        let directory = TempDir::new("fullscreen");
        let ipc = Ipc::new(&directory.0, Path::new("test")).unwrap();
        let pid = std::process::id();
        let title = format!("umbra_overlay_{pid}");
        let mut listed = fixture(-1337);
        listed[1]["pid"] = pid.into();
        listed[1]["title"] = title.as_str().into();
        let fake = fake_compositor(&ipc, listed.clone());
        let mut rule = Rule::register(ipc, &title, None).unwrap();
        poll(&mut rule, GAME, false).unwrap();
        assert!(rule.focus_target.is_none());
        fake.lock().unwrap().clients[0]["fullscreen"] = 2.into();
        poll(&mut rule, GAME, true).unwrap();
        assert!(rule.focus_target.is_none());
        poll(&mut rule, GAME, false).unwrap();
        assert_eq!(rule.focus_target, Some(("0x41".into(), "0x42".into())));
        let calls = fake.lock().unwrap().calls.len();
        poll(&mut rule, GAME, false).unwrap();
        assert_eq!(calls, fake.lock().unwrap().calls.len());
        fake.lock().unwrap().active = listed[1].clone();
        poll(&mut rule, GAME, false).unwrap();
        assert!(rule.focus_target.is_none());
        fake.lock().unwrap().active = listed[0].clone();
        poll(&mut rule, GAME, false).unwrap();
        assert_eq!(rule.focus_target, Some(("0x41".into(), "0x42".into())));
        fake.lock().unwrap().clients[1]["address"] = "0x52".into();
        poll(&mut rule, GAME, false).unwrap();
        assert!(
            fake.lock()
                .unwrap()
                .calls
                .last()
                .unwrap()
                .ends_with(r#""0x41", "0x52")"#)
        );
        drop(rule);
        assert!(
            fake.lock()
                .unwrap()
                .calls
                .last()
                .unwrap()
                .contains(&format!("_G.umbra_focus_{pid}()"))
        );
    }

    #[test]
    fn worker_releases_policy_on_tracking_loss() {
        let directory = TempDir::new("lost");
        let ipc = Ipc::new(&directory.0, Path::new("test")).unwrap();
        let pid = std::process::id();
        let title = format!("umbra_overlay_{pid}");
        let mut listed = fixture(-1337);
        listed[0]["fullscreen"] = 2.into();
        listed[1]["pid"] = pid.into();
        listed[1]["title"] = title.as_str().into();
        let fake = fake_compositor(&ipc, listed);
        let workspace = Workspace::start_at(ipc, &title, GAME).unwrap();
        workspace.update(7, false);
        wait_for("focus installation", || {
            fake.lock()
                .unwrap()
                .calls
                .iter()
                .any(|s| s.contains("hl.on("))
        });
        workspace.update(0, true);
        wait_for("focus removal", || {
            fake.lock()
                .unwrap()
                .calls
                .last()
                .unwrap()
                .ends_with(&format!("_G.umbra_focus_{pid}() end"))
        });
    }

    #[test]
    fn worker_attaches_follows_and_cleans_up_against_a_fake_compositor() {
        let directory = TempDir::new("workspace");
        let ipc = Ipc::new(&directory.0, Path::new("test")).unwrap();
        let pid = std::process::id();
        let title = format!("umbra_overlay_{pid}");
        let mut listed = fixture(2);
        listed[1]["pid"] = pid.into();
        listed[1]["title"] = title.as_str().into();
        let overlay = listed.as_array_mut().unwrap().pop().unwrap();
        let fake = fake_compositor(&ipc, listed);

        let workspace = Workspace::start_at(ipc, &title, GAME).unwrap();
        {
            let fake = fake.lock().unwrap();
            assert_eq!(fake.calls.len(), 1, "the rule precedes the window");
            assert!(fake.calls[0].contains("no_blur = true"));
            assert!(fake.calls[0].contains("no_initial_focus = true"));
            assert!(fake.calls[0].contains(&format!("initial_title = \"^{title}$\"")));
            assert!(fake.calls[0].contains(r#"workspace = "name:ga\"me\\slot silent""#));
        }
        assert_eq!(workspace.update(0, true), None);
        wait_for("a hidden snapshot", || {
            workspace.update(7, true) == Some((true, true))
        });

        let clients = |edit: &dyn Fn(&mut Value)| edit(&mut fake.lock().unwrap().clients);
        clients(&|clients| clients.as_array_mut().unwrap().push(overlay.clone()));
        wait_for("the overlay to move", || {
            workspace.update(7, false);
            let clients = &fake.lock().unwrap().clients;
            clients[1]["workspace"] == clients[0]["workspace"]
        });

        clients(&|clients| clients[0]["workspace"] = json!({ "id": 5, "name": "5" }));
        wait_for("the game to leave the shown workspace", || {
            workspace.update(7, false) == Some((false, false))
        });
        assert!(
            fake.lock()
                .unwrap()
                .calls
                .iter()
                .any(|call| call.contains("hl.window_rule") && call.contains(r#""5 silent""#))
        );

        fake.lock().unwrap().silent = true;
        wait_for("the snapshot to expire", || {
            workspace.update(7, false).is_none()
        });
        fake.lock().unwrap().silent = false;
        wait_for("recovery", || workspace.update(7, false).is_some());

        drop(workspace);
        let calls = &fake.lock().unwrap().calls;
        assert!(
            calls
                .last()
                .unwrap()
                .ends_with(&format!("_G.umbra_overlay_rule_{pid} = nil end"))
        );
    }

    #[test]
    fn start_rejects_a_foreign_title_and_an_absent_compositor() {
        let missing = || Ipc::new(Path::new("/nonexistent"), Path::new("test")).unwrap();
        assert!(Workspace::start_at(missing(), "Umbra", GAME).is_err());
        let title = format!("umbra_overlay_{}", std::process::id());
        assert!(Workspace::start_at(missing(), &title, GAME).is_err());
        for signature in ["", "..", "/abs", "a/b"] {
            assert!(Ipc::new(Path::new("/run"), Path::new(signature)).is_err());
        }
    }

    #[test]
    fn requests_are_bounded_when_nothing_accepts() {
        let directory = TempDir::new("backlog");
        let path = directory.0.join("socket");
        let listener = UnixListener::bind(&path).unwrap();
        // SAFETY: the listener owns this descriptor; listen() only shrinks its backlog.
        assert_eq!(unsafe { libc::listen(listener.as_raw_fd(), 1) }, 0);
        let ipc = Ipc {
            socket: path.clone(),
        };
        let timeout = Duration::from_millis(50);
        let started = Instant::now();
        assert!(matches!(
            ipc.request("j/clients", timeout),
            Err(Failure::Transient(_))
        ));
        let mut pending = Vec::new();
        let full = (0..16).any(|_| match connect(&path, timeout) {
            Ok(stream) => {
                pending.push(stream);
                false
            }
            Err(error) => error.kind() == io::ErrorKind::WouldBlock,
        });
        assert!(full, "fixture must exhaust the backlog");
        assert!(started.elapsed() < Duration::from_secs(2));
    }
}
