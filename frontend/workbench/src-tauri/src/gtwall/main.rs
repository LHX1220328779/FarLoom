// SPDX-License-Identifier: GPL-3.0-or-later
//! Local Ubuntu controller using the extracted GTWall 1.17.80 WebView.
mod bridge;

use farloom_core::Workbench;
use gtk::gdk::prelude::MonitorExt;
use gdkx11::X11Window;
use gtk::{gdk, glib, prelude::*};
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::{
    borrow::Cow,
    cell::RefCell,
    collections::BTreeMap,
    num::NonZeroU32,
    path::{Path, PathBuf},
    sync::{Arc, Mutex},
    time::Duration,
};
use tauri::{
    utils::{
        assets::{AssetKey, AssetsIter, CspHash},
        config::Csp,
    },
    webview::NewWindowResponse,
    Assets, Manager, Runtime, WebviewUrl, WebviewWindow, WebviewWindowBuilder, WindowEvent,
};

const ENTRY: &str = "tauri://localhost/";
const CSP: &str = "default-src 'self'; script-src 'self' 'unsafe-inline'; \
    style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; \
    connect-src ipc: http://ipc.localhost; object-src 'none'; frame-src 'none'; \
    form-action 'none'; base-uri 'none'";

type Shared = Arc<Mutex<bridge::Bridge>>;

struct OriginalAssets(BTreeMap<String, Vec<u8>>);
impl OriginalAssets {
    fn load(root: &Path) -> Result<Self, Box<dyn std::error::Error>> {
        let mut assets = BTreeMap::new();
        for row in include_str!("ui.sha256").lines() {
            let (expected, path) = row.split_once("  ").ok_or("界面清单无效")?;
            let bytes = std::fs::read(root.join(path))
                .map_err(|error| format!("无法读取界面资源 {path}：{error}"))?;
            let digest = Sha256::digest(&bytes).into_iter()
                .map(|byte| format!("{byte:02x}")).collect::<String>();
            if digest != expected {
                return Err(format!("GTWall 1.17.80 界面资源摘要不符：{path}").into());
            }
            assets.insert(format!("/{path}"), bytes);
        }
        Ok(Self(assets))
    }
}
impl<R: Runtime> Assets<R> for OriginalAssets {
    fn get(&self, key: &AssetKey) -> Option<Cow<'_, [u8]>> {
        self.0.get(key.as_ref()).map(|bytes| Cow::Borrowed(bytes.as_slice()))
    }
    fn iter(&self) -> Box<AssetsIter<'_>> {
        Box::new(self.0.iter().map(|(key, bytes)| {
            (Cow::Borrowed(key.as_str()), Cow::Borrowed(bytes.as_slice()))
        }))
    }
    fn csp_hashes(&self, _: &AssetKey) -> Box<dyn Iterator<Item = CspHash<'_>> + '_> {
        Box::new(std::iter::empty())
    }
}

thread_local! {
    static SURFACE: RefCell<Option<gdk::Window>> = const { RefCell::new(None) };
}

fn video_surface(window: &WebviewWindow) -> Result<NonZeroU32, Box<dyn std::error::Error>> {
    let gtk = window.gtk_window()?;
    gtk.realize();
    let parent = gtk.window().ok_or("无法建立主窗口")?;
    if !parent.is::<X11Window>() {
        return Err("此候选需在 Ubuntu X11 会话中运行".into());
    }
    let surface = gdk::Window::new(Some(&parent), &gdk::WindowAttr {
        width: 960,
        height: 540,
        window_type: gdk::WindowType::Child,
        ..Default::default()
    });
    if !surface.ensure_native() {
        return Err("无法建立 X11 画面容器".into());
    }
    let xid = surface.clone().downcast::<X11Window>().map_err(|_| "非 X11 画面容器")?.xid();
    let xid = NonZeroU32::new(u32::try_from(xid)?).ok_or("画面容器编号无效")?;
    surface.display().sync();
    SURFACE.with(|stored| stored.replace(Some(surface)));
    Ok(xid)
}

#[derive(Clone, Copy, serde::Deserialize)]
struct SlotRect {
    x: i32,
    y: i32,
    width: i32,
    height: i32,
}

#[derive(Clone, Copy, serde::Deserialize)]
struct Size {
    width: i32,
    height: i32,
}

#[derive(serde::Deserialize)]
struct Layout {
    slot: u64,
    rect: Option<SlotRect>,
    available: Option<Size>,
}

fn fit_desktop(gtk: &gtk::ApplicationWindow, available: Size, rect: SlotRect, video: Size) {
    let Some(window) = gtk.window() else { return };
    let managed = gdk::WindowState::MAXIMIZED | gdk::WindowState::FULLSCREEN
        | gdk::WindowState::TILED | gdk::WindowState::ICONIFIED;
    if window.state().intersects(managed) || !gtk.is_resizable() {
        return;
    }
    let Some(monitor) = window.display().monitor_at_window(&window) else { return };
    let area = monitor.workarea();
    let (width, height) = gtk.size();
    if !(320..=width).contains(&available.width) || !(180..=height).contains(&available.height)
        || area.width() < 960 || area.height() < 640
    {
        return;
    }
    // GTK and the tile use logical pixels. Fit the decoded image after reserving
    // the actual space occupied by the surrounding controls on this monitor.
    let chrome_w = width - available.width;
    let chrome_h = height - available.height;
    let scale = (1.0 / f64::from(window.scale_factor().max(1)))
        .min(f64::from(area.width() - chrome_w) / f64::from(video.width))
        .min(f64::from(area.height() - chrome_h) / f64::from(video.height));
    if scale <= 0.0 {
        return;
    }
    let new_width = (chrome_w + (f64::from(video.width) * scale).ceil() as i32).clamp(960, area.width());
    // GTWall fits width first and rounds the resulting height down. Keep the
    // existing vertical margin when there is room, never add it to the width.
    let new_height = (height - rect.height + (f64::from(video.height) * scale).ceil() as i32)
        .clamp(640, area.height());
    let (x, y) = gtk.position();
    let left = (x - (new_width - width) / 2).clamp(area.x(), area.x() + area.width() - new_width);
    let top = (y - (new_height - height) / 2).clamp(area.y(), area.y() + area.height() - new_height);
    gtk.resize(new_width, new_height);
    gtk.move_(left, top);
}

fn show_surface(window: &WebviewWindow, layout: Option<Layout>) -> Result<(), String> {
    let gui = window.clone();
    window.run_on_main_thread(move || SURFACE.with(|stored| {
        let stored = stored.borrow();
        let Some(surface) = stored.as_ref() else { return };
        let Ok(gtk) = gui.gtk_window() else { return };
        let Some(layout) = layout else { return surface.hide() };
        let shared = gui.state::<Shared>();
        let Ok(mut bridge) = shared.lock() else { return };
        if bridge.live_slot() != Some(layout.slot) {
            return;
        }
        if let Some(rect) = layout.rect.filter(|r|
            r.x >= 0 && r.y >= 0 && (320..=8192).contains(&r.width)
            && (180..=8192).contains(&r.height)
            && r.x.saturating_add(r.width) <= gtk.allocated_width()
            && r.y.saturating_add(r.height) <= gtk.allocated_height()
        ) {
            let fit = layout.available.filter(|_| gtk.is_mapped())
                .and_then(|available| bridge.take_initial_size().map(|video| (available, video)));
            drop(bridge);
            surface.move_resize(rect.x, rect.y, rect.width, rect.height);
            surface.show();
            if let Some((available, video)) = fit {
                fit_desktop(&gtk, available, rect, video);
            }
        } else {
            surface.hide();
        }
    })).map_err(|_| "画面容器不可用".into())
}

fn monitor(window: &WebviewWindow, shared: Shared) {
    let window = window.clone();
    glib::timeout_add_local(Duration::from_millis(80), move || {
        let Ok(mut bridge) = shared.lock() else { return glib::ControlFlow::Break };
        if let Some(notification) = bridge.poll() {
            if notification["slot"].is_null() {
                let _ = show_surface(&window, None);
            }
            let _ = window.eval(format!("window.farloomSession?.({notification})"));
        }
        if bridge.finish_close() {
            window.app_handle().exit(0);
            return glib::ControlFlow::Break;
        }
        glib::ControlFlow::Continue
    });
}

#[tauri::command]
async fn gtwall_bridge(
    window: WebviewWindow,
    shared: tauri::State<'_, Shared>,
    method: String,
    path: String,
    body: Value,
) -> Result<Value, String> {
    if window.label() != "main" || method.len() > 4 || path.len() > 64
        || body.to_string().len() > 4096 {
        return Err("界面请求无效".into());
    }
    let shared = shared.inner().clone();
    if path == "/api/wall/guest/connect" && method == "POST" {
        return bridge::connect(shared, body).await;
    }
    match (method.as_str(), path.as_str()) {
        ("POST", "/api/farloom/layout") => {
            let layout = serde_json::from_value(body).map_err(|_| "画面位置无效")?;
            show_surface(&window, Some(layout))?;
            Ok(bridge::ok(serde_json::json!({"success": true})))
        }
        ("GET" | "POST", "/api/app/window") => {
            match body["action"].as_str() {
                Some("quit") => {
                    shared.lock().map_err(|_| "会话状态不可用")?.request_close();
                    show_surface(&window, None)?;
                }
                Some("hide" | "minimize") => window.minimize().map_err(|e| e.to_string())?,
                Some("toggleMaximize") => {
                    if window.is_maximized().unwrap_or(false) {
                        window.unmaximize()
                    } else {
                        window.maximize()
                    }.map_err(|e| e.to_string())?;
                }
                Some("fullscreen" | "unfullscreen") => {
                    window.set_fullscreen(body["action"] == "fullscreen").map_err(|e| e.to_string())?;
                }
                Some("drag") => window.start_dragging().map_err(|e| e.to_string())?,
                Some("focus") => window.set_focus().map_err(|e| e.to_string())?,
                _ => {}
            }
            Ok(bridge::ok(serde_json::json!({
                "maximized": window.is_maximized().unwrap_or(false),
                "minimized": window.is_minimized().unwrap_or(false),
                "fullscreen": window.is_fullscreen().unwrap_or(false),
            })))
        }
        _ => {
            let mut bridge = shared.lock().map_err(|_| "会话状态不可用")?;
            let result = bridge.route(&method, &path, &body);
            if bridge.live_slot().is_none() {
                show_surface(&window, None)?;
            }
            Ok(result)
        }
    }
}

fn run() -> Result<(), Box<dyn std::error::Error>> {
    let runtime = std::env::current_exe()?.parent().and_then(Path::parent)
        .ok_or("无法定位 FarLoom 客户端组件")?.to_path_buf();
    let assets = OriginalAssets::load(&runtime.join("gtwall/ui"))?;
    // Only this candidate selects X11. The normal Workbench retains its backend.
    std::env::set_var("GDK_BACKEND", "x11");
    std::env::set_var("SDL_VIDEODRIVER", "x11");
    let config_root = glib::user_config_dir();
    let config = config_root.join("farloom-gtwall/farloom");
    let provider = std::env::var_os("FARLOOM_ACCOUNT_PROVIDER_CONFIG").map(PathBuf::from)
        .or_else(|| [
            config_root.join("farloom-gtwall/account-provider.json"),
            config_root.join("farloom/account-provider.json"),
            PathBuf::from("/etc/farloom/account.json"),
            runtime.join("etc/account-provider.json"),
        ].into_iter().find(|path| path.is_file()));

    let mut context = tauri::generate_context!();
    context.config_mut().app.windows.clear();
    context.config_mut().app.security.csp = Some(Csp::Policy(CSP.to_owned()));
    context.set_assets(Box::new(assets));
    tauri::Builder::default()
        .setup(move |app| {
            let window = WebviewWindowBuilder::new(app, "main", WebviewUrl::App("index.html".into()))
                .title("GT远程 · FarLoom")
                .inner_size(1280.0, 800.0)
                .min_inner_size(960.0, 640.0)
                .visible(false)
                .decorations(false)
                .incognito(true)
                .devtools(false)
                .on_navigation(|url| matches!(url.as_str(), ENTRY | "tauri://localhost/index.html"))
                .on_new_window(|_, _| NewWindowResponse::Deny)
                .initialization_script(include_str!("bridge.js"))
                .build()?;
            let parent = video_surface(&window)?;
            let mut core = Workbench::with_host(config.clone(), runtime.clone(), false, false)?;
            core.set_x11_video_parent(parent)?;
            if let Some(ref provider) = provider {
                if let Err(error) = core.enable_account(provider, config.clone()) {
                    core.account_configuration_error(error);
                }
            }
            let shared = Arc::new(Mutex::new(bridge::Bridge::new(core)?));
            app.manage(shared.clone());
            let state = shared.clone();
            let gui = window.clone();
            window.on_window_event(move |event| {
                if let WindowEvent::CloseRequested { api, .. } = event {
                    api.prevent_close();
                    if let Ok(mut bridge) = state.lock() {
                        bridge.request_close();
                        let _ = show_surface(&gui, None);
                    }
                }
            });
            monitor(&window, shared);
            window.show()?;
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![gtwall_bridge])
        .run(context)?;
    Ok(())
}

fn main() {
    if let Err(error) = run() {
        eprintln!("GT远程 · FarLoom: {error}");
        std::process::exit(1);
    }
}
