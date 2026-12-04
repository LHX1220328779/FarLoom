use gtk::prelude::*;
use serde_json::{json, Value};
use std::{
    env,
    io::{BufRead, BufReader, Write},
    process::{ChildStdin, Command, Stdio},
    sync::Mutex,
    thread,
};
use tauri::{AppHandle, Emitter, Manager, WebviewUrl, WebviewWindow, WebviewWindowBuilder};

pub struct Service {
    input: Mutex<ChildStdin>,
    displays: Mutex<Value>,
}

const VIEWER_REQUEST_ID: i64 = i32::MAX as i64;

impl Service {
    fn write(&self, line: &str) -> Result<(), String> {
        let mut pipe = self.input.lock().map_err(|_| "工作台服务不可用")?;
        writeln!(pipe, "{line}").map_err(|_| "工作台服务已停止".into())
    }
}

#[tauri::command]
pub fn workbench(
    window: WebviewWindow,
    service: tauri::State<Service>,
    frame: Value,
) -> Result<(), String> {
    let raw = frame.to_string();
    if window.label() != "main"
        || raw.len() > 4096
        || !(1..VIEWER_REQUEST_ID).contains(&frame["id"].as_i64().unwrap_or(0))
    {
        return Err("无效的操作".into());
    }
    service.write(&raw)
}

const TAB_HEIGHT: i32 = 44;
fn chrome_height(remote: &WebviewWindow, height: i32) {
    let remote = remote.clone();
    let _ = remote.clone().run_on_main_thread(move || {
        if let Ok(layout) = remote.default_vbox() {
            if let Some(child) = layout
                .children()
                .iter()
                .find(|w| w.widget_name() == "farloom-session-chrome")
            {
                child.set_size_request(-1, height.clamp(TAB_HEIGHT, 204));
            }
        }
    });
}

#[tauri::command]
pub fn viewer(
    window: WebviewWindow,
    service: tauri::State<Service>,
    action: String,
    display: Option<String>,
    value: Option<i32>,
    quality: Option<Value>,
) -> Result<Value, String> {
    if window.label() != "remote" {
        return Err("无效的窗口".into());
    }
    match action.as_str() {
        "snapshot" => return Ok(service.displays.lock().unwrap().clone()),
        "layout" => chrome_height(&window, value.unwrap_or(TAB_HEIGHT)),
        "metrics" => {
            service.write(
                &json!({"id":VIEWER_REQUEST_ID,"action":"session.metrics","value":value == Some(1)})
                    .to_string(),
            )?;
        }
        "quality" => {
            let draft = quality.filter(|draft| {
                draft.as_object().is_some_and(|fields| fields.len() == 3)
                    && [("width", 16384), ("height", 16384), ("fps", 1000)]
                        .iter()
                        .all(|(key, maximum)| draft[*key].as_i64().is_some_and(|number| (1..=*maximum).contains(&number)))
            }).ok_or("无效的画质设置")?;
            service.write(
                &json!({"id":VIEWER_REQUEST_ID,"action":"session.quality","draft":draft}).to_string(),
            )?;
        }
        "clipboard_paste" => {
            service.write(
                &json!({"id":VIEWER_REQUEST_ID,"action":"session.clipboardPaste"}).to_string(),
            )?;
        }
        "read_tuning" | "local_audio_on" | "local_audio_off" | "host_audio_on"
        | "host_audio_off" | "set_rate" | "auto_rate_on" | "auto_rate_off" => {
            if action == "set_rate" && !matches!(value, Some(1..=100)) {
                return Err("无效的码率".into());
            }
            service.write(
                &json!({"id":VIEWER_REQUEST_ID,"action":"session.tune","option":action,"percent":value})
                    .to_string(),
            )?;
        }
        "fullscreen" => {
            let full = window.is_fullscreen().map_err(|e| e.to_string())?;
            window.set_fullscreen(!full).map_err(|e| e.to_string())?;
            return Ok(Value::Bool(!full));
        }
        "refresh" | "switch" | "disconnect" => {
            let command = match action.as_str() {
                "refresh" => "session.displays.refresh",
                "switch" => "session.displays.switch",
                _ => "session.cancel",
            };
            if action == "switch"
                && display
                    .as_ref()
                    .is_none_or(|s| s.is_empty() || s.len() > 512)
            {
                return Err("无效的屏幕".into());
            }
            service.write(
                &json!({"id":VIEWER_REQUEST_ID, "action":command, "display":display}).to_string(),
            )?;
        }
        _ => return Err("无效的操作".into()),
    }
    Ok(Value::Null)
}

pub fn setup(app: &mut tauri::App) -> Result<(), Box<dyn std::error::Error>> {
    let main = app.get_webview_window("main").unwrap();
    let args: Vec<String> = env::args().skip(1).collect();
    if let Some(pair) = args.windows(2).find(|p| p[0] == "--size") {
        if let Some((w, h)) = pair[1]
            .split_once('x')
            .and_then(|(w, h)| Some((w.parse::<u32>().ok()?, h.parse::<u32>().ok()?)))
        {
            main.set_size(tauri::LogicalSize::new(
                w.clamp(320, 3072),
                h.clamp(420, 2160),
            ))?;
        }
    }
    let remote =
        WebviewWindowBuilder::new(app, "remote", WebviewUrl::App("index.html#remote".into()))
            .title("远岚 · 远程桌面")
            .inner_size(1152., 748.)
            .min_inner_size(440., 320.)
            .visible(false)
            .build()?;
    let vbox = remote.default_vbox()?;
    let notify = remote.clone();
    remote
        .gtk_window()?
        .connect_window_state_event(move |_, e| {
            use gtk::gdk::WindowState;
            if e.changed_mask().contains(WindowState::FULLSCREEN) {
                let _ = notify.emit(
                    "viewer-fullscreen",
                    e.new_window_state().contains(WindowState::FULLSCREEN),
                );
            }
            gtk::glib::Propagation::Proceed
        });
    let webview = vbox
        .children()
        .into_iter()
        .find(|child| !child.is::<gtk::MenuBar>())
        .ok_or("远程窗口未创建工具栏网页")?;
    let chrome = gtk::Overlay::new();
    chrome.set_widget_name("farloom-session-chrome");
    chrome.set_size_request(-1, TAB_HEIGHT);
    chrome.set_vexpand(false);
    chrome.add(&gtk::Box::new(gtk::Orientation::Vertical, 0));
    vbox.remove(&webview);
    webview.set_halign(gtk::Align::Fill);
    webview.set_valign(gtk::Align::Fill);
    chrome.add_overlay(&webview);
    vbox.pack_start(&chrome, false, true, 0);
    chrome.show_all();
    let surface = gtk::EventBox::new();
    surface.set_visible_window(true);
    vbox.pack_end(&surface, true, true, 0);
    surface.show();
    gtk::prelude::WidgetExt::realize(&surface);
    let xid = surface
        .window()
        .and_then(|w| w.downcast::<gdkx11::X11Window>().ok())
        .ok_or("无法创建原生视频区域")?
        .xid();
    surface.connect_size_allocate(move |widget, a| {
        if a.width() < 2 || a.height() < 2 {
            return;
        }
        let Ok(display) = widget.display().downcast::<gdkx11::X11Display>() else {
            return;
        };
        let scale = widget.scale_factor();
        // SDL owns its child, GTK owns the parent. Only resize children of this viewport.
        unsafe {
            use x11::xlib;
            let d = display.xdisplay();
            let (mut root, mut parent, mut count, mut children) = (0, 0, 0, std::ptr::null_mut());
            if xlib::XQueryTree(d, xid, &mut root, &mut parent, &mut children, &mut count) != 0
                && !children.is_null()
            {
                for child in std::slice::from_raw_parts(children, count as usize) {
                    xlib::XMoveResizeWindow(
                        d,
                        *child,
                        0,
                        0,
                        (a.width() * scale) as u32,
                        (a.height() * scale) as u32,
                    );
                }
                xlib::XFree(children.cast());
                xlib::XFlush(d);
            }
        }
    });

    let mut cmd = Command::new(env::current_exe()?.with_file_name("farloom-service"));
    if args.iter().any(|a| a == "--demo") {
        cmd.arg("--demo");
    }
    let mut child = cmd
        .env("FARLOOM_VIEWPORT", xid.to_string())
        .env("SDL_VIDEODRIVER", "x11")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()?;
    let stream = child.stdout.take().unwrap();
    app.manage(Service {
        input: Mutex::new(child.stdin.take().unwrap()),
        displays: Mutex::new(Value::Null),
    });
    let handle = app.handle().clone();
    thread::spawn(move || {
        let mut last_main = Value::Null;
        for line in BufReader::new(stream).lines().map_while(Result::ok) {
            if let Ok(packet) = serde_json::from_str::<Value>(&line) {
                dispatch(&handle, packet, &mut last_main);
            }
        }
        let status = child.wait();
        handle.exit(if status.is_ok_and(|s| s.success()) {
            0
        } else {
            1
        });
    });
    for window in [main, remote] {
        let handle = app.handle().clone();
        let is_main = window.label() == "main";
        window.on_window_event(move |e| {
            if let tauri::WindowEvent::CloseRequested { api, .. } = e {
                api.prevent_close();
                if is_main {
                    let _ = handle.state::<Service>().write("close");
                } else {
                    let _ = handle.emit_to("remote", "request-disconnect", ());
                }
            }
        });
    }
    Ok(())
}

fn main_update(mut packet: Value, last_main: &mut Value) -> Option<Value> {
    let update = packet.as_object_mut()?;
    let id = update.get("id").and_then(Value::as_i64);
    let state = update.get_mut("state").filter(|value| value.is_object())?;
    if let Some(session) = state.get_mut("session").and_then(Value::as_object_mut) {
        session.remove("displays");
        session.remove("tuning");
        session.remove("clipboardStatus");
        if session.get("rendered").and_then(Value::as_bool) == Some(true)
            && session.get("title").and_then(Value::as_str) == Some("正在串流")
        {
            session.insert("detail".into(), json!(""));
        }
    }
    let changed = state != last_main;
    if changed {
        *last_main = state.clone();
    }
    if id == Some(VIEWER_REQUEST_ID) {
        update.remove("id");
        update.remove("ok");
    }
    (changed || id.is_some_and(|id| id != VIEWER_REQUEST_ID)).then_some(packet)
}

fn dispatch(app: &AppHandle, packet: Value, last_main: &mut Value) {
    let Some(remote) = app.get_webview_window("remote") else {
        return;
    };
    if let Some(command) = packet["viewer"].as_str() {
        match command {
            "show" => {
                let _ = remote.unminimize();
                let _ = remote.show();
                let _ = remote.set_focus();
            }
            "viewer_fullscreen" => {
                if let Ok(full) = remote.is_fullscreen() {
                    let _ = remote.set_fullscreen(!full);
                }
            }
            "viewer_tabs" => {
                let _ = remote.with_webview(|wv| {
                    wv.inner().grab_focus();
                });
                let _ = remote.emit("focus-tabs", ());
            }
            _ => {}
        }
        return;
    }
    if !packet["state"].is_object() {
        return;
    }
    let session = &packet["state"]["session"];
    let state = &packet["state"];
    let name = state["devices"]
        .as_array()
        .and_then(|list| list.iter().find(|d| d["id"] == state["selected"]))
        .map(|d| &d["name"]);
    let session_name = session["targetName"].as_str().filter(|s| !s.is_empty());
    let quality = if session["quality"]["width"].is_number() { &session["quality"] } else { &state["quality"] };
    let displays = json!({"displays":session["displays"],"rendered":session["rendered"],"busy":session["busy"],
        "qualityChanging":session["qualityChanging"],"qualityError":session["qualityError"],
        "clipboardStatus":session["clipboardStatus"],
        "tuning":session["tuning"], "quality":quality, "device":session_name.or_else(||name.and_then(Value::as_str)),
        "appearance":state["appearance"], "dark":state["darkSystem"], "reduceSystem":state["reduceSystem"]});
    let service = app.state::<Service>();
    let mut last = service.displays.lock().unwrap();
    let first_render = session["rendered"] == true && last["rendered"] != true;
    if *last != displays {
        *last = displays.clone();
        let _ = app.emit_to("remote", "displays", displays);
    }
    drop(last);
    if first_render {
        let _ = remote.show();
        let _ = remote.set_focus();
    }
    if session["busy"] == false && remote.is_visible().unwrap_or(false) {
        let _ = remote.hide();
    }
    if let Some(update) = main_update(packet, last_main) {
        let _ = app.emit_to("main", "workbench-state", update);
    }
}

#[cfg(test)]
mod tests {
    use super::{main_update, VIEWER_REQUEST_ID};
    use serde_json::{json, Value};

    fn streaming() -> Value {
        json!({"state":{"devices":[],"session":{
            "busy":true,"rendered":true,"title":"正在串流","detail":"60 fps",
            "displays":{"busy":false},"tuning":{"sample":{"fps":60}}
        }}})
    }

    #[test]
    fn viewer_updates_do_not_refresh_the_main_workbench() {
        let mut last = Value::Null;
        let mut packet = streaming();
        packet["state"]["session"]["clipboardStatus"] = json!("sending");
        let initial = main_update(packet.clone(), &mut last).unwrap();
        assert_eq!(initial["state"]["session"]["detail"], "");
        assert!(initial["state"]["session"].get("displays").is_none());
        assert!(initial["state"]["session"].get("tuning").is_none());
        assert!(initial["state"]["session"].get("clipboardStatus").is_none());

        packet["state"]["session"]["detail"] = json!("58 fps");
        packet["state"]["session"]["tuning"]["sample"]["fps"] = json!(58);
        packet["state"]["session"]["displays"]["busy"] = json!(true);
        packet["state"]["session"]["clipboardStatus"] = json!("queued");
        assert!(main_update(packet.clone(), &mut last).is_none());

        packet["id"] = json!(VIEWER_REQUEST_ID);
        packet["ok"] = json!(true);
        assert!(main_update(packet.clone(), &mut last).is_none());
        packet["state"]["session"]["stopping"] = json!(true);
        packet["state"]["session"]["title"] = json!("正在结束本地操作");
        packet["state"]["session"]["detail"] = json!("保留远端应用。");
        let stopping = main_update(packet, &mut last).unwrap();
        assert!(stopping.get("id").is_none() && stopping.get("ok").is_none());
        assert_eq!(stopping["state"]["session"]["detail"], "保留远端应用。");
    }

    #[test]
    fn main_actions_keep_acknowledgements_and_session_transitions() {
        let mut last = Value::Null;
        let mut packet = streaming();
        assert!(main_update(packet.clone(), &mut last).is_some());
        packet["id"] = json!(12);
        packet["ok"] = json!(false);
        let response = main_update(packet, &mut last).unwrap();
        assert_eq!(response["id"], 12);
        assert_eq!(response["ok"], false);

        let ended = json!({"state":{"devices":[],"session":{
            "busy":false,"rendered":false,"failed":true,"title":"未完成操作",
            "detail":"远程连接已中断。"
        }}});
        assert_eq!(main_update(ended.clone(), &mut last), Some(ended.clone()));
        assert!(main_update(ended, &mut last).is_none());
    }
}
