use farloom_core::Workbench;
use gtk::prelude::*;
use serde_json::Value;
use std::{
    path::PathBuf,
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc, Mutex,
    },
    time::Duration,
};
use tauri::{AppHandle, Emitter, Manager, WebviewWindow};

struct Core {
    state: Arc<Mutex<Workbench>>,
    monitoring: Arc<AtomicBool>,
}

fn monitor(app: &AppHandle) {
    let service = app.state::<Core>();
    if service.monitoring.swap(true, Ordering::AcqRel) {
        return;
    }
    let state = service.state.clone();
    let monitoring = service.monitoring.clone();
    let app = app.clone();
    std::thread::spawn(move || loop {
        let mut core = match state.lock() {
            Ok(core) => core,
            Err(_) => {
                monitoring.store(false, Ordering::Release);
                return;
            }
        };
        if let Some(update) = core.poll() {
            if update["state"]["session"]["exitRequested"] == true {
                if let Some(main) = app.get_webview_window("main") {
                    let _ = main.unminimize();
                    let _ = main.show();
                    let _ = main.set_focus();
                }
            }
            let _ = app.emit_to("main", "workbench-state", update);
        }
        if core.exit_ready() {
            match core.close() {
                Ok(()) => {
                    drop(core);
                    monitoring.store(false, Ordering::Release);
                    app.exit(0);
                    return;
                }
                Err(_) => {
                    // Keep the window and module owner alive on a shutdown
                    // error. A later real completion can finish the same exit.
                    let _ = app.emit_to("main", "workbench-state", core.failure_update());
                }
            }
        }
        if !core.needs_monitor() {
            // Reset under the dispatch lock so a concurrent start cannot lose
            // its monitor. An idle workbench has no polling thread.
            monitoring.store(false, Ordering::Release);
            return;
        }
        drop(core);
        std::thread::sleep(Duration::from_millis(250));
    });
}

#[tauri::command]
pub async fn workbench(window: WebviewWindow, frame: Value) -> Result<Value, String> {
    // Check origin and bounds before scheduling file IO. The core repeats the
    // boundary so it is shared by future adapters and headless integration tests.
    if window.label() != "main" || frame.to_string().len() > 4096 {
        return Err("无效窗口或操作过大".into());
    }
    let copy_address = frame["action"] == "host.copy";
    let core = window.state::<Core>().state.clone();
    let update = tauri::async_runtime::spawn_blocking(move || {
        let mut core = core.lock().map_err(|_| "工作台状态不可用".to_string())?;
        core.dispatch("main", &frame)
    })
    .await
    .map_err(|_| "工作台操作未完成".to_string())??;
    if copy_address && update["ok"] == true {
        let address = update["state"]["localHost"]["address"]
            .as_str()
            .ok_or("本机地址不可用")?
            .to_string();
        let (sent, done) = std::sync::mpsc::sync_channel(1);
        window
            .run_on_main_thread(move || {
                gtk::Clipboard::get(&gtk::gdk::SELECTION_CLIPBOARD).set_text(&address);
                let _ = sent.send(());
            })
            .map_err(|_| "无法复制地址")?;
        tauri::async_runtime::spawn_blocking(move || done.recv_timeout(Duration::from_secs(2)))
            .await
            .map_err(|_| "无法确认地址已复制")?
            .map_err(|_| "无法确认地址已复制")?;
    }
    monitor(window.app_handle());
    Ok(update)
}

pub fn setup(app: &mut tauri::App) -> Result<(), Box<dyn std::error::Error>> {
    let config = std::env::var_os("XDG_CONFIG_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| {
            std::env::var_os("HOME")
                .map(|p| PathBuf::from(p).join(".config"))
                .filter(|p| p.is_absolute())
        })
        .ok_or("无法确定用户配置目录")?
        .join("farloom");
    let settings = gtk::Settings::default();
    let dark = settings.as_ref().is_some_and(|s| {
        s.property::<bool>("gtk-application-prefer-dark-theme")
            || s.property::<Option<String>>("gtk-theme-name")
                .is_some_and(|name| name.to_lowercase().contains("dark"))
    });
    let reduced = settings
        .as_ref()
        .is_some_and(|s| !s.property::<bool>("gtk-enable-animations"));
    let executable = std::env::current_exe()?;
    let runtime = executable
        .parent()
        .and_then(|p| p.parent())
        .ok_or("无法定位本机组件")?
        .to_path_buf();
    let core = Arc::new(Mutex::new(Workbench::with_host(
        config, runtime, dark, reduced,
    )?));
    app.manage(Core {
        state: core.clone(),
        monitoring: Arc::new(AtomicBool::new(false)),
    });
    let main = app.get_webview_window("main").ok_or("工作台窗口未创建")?;
    let handle = app.handle().clone();
    main.on_window_event(move |event| {
        if let tauri::WindowEvent::CloseRequested { api, .. } = event {
            api.prevent_close();
            let core = core.clone();
            let handle = handle.clone();
            tauri::async_runtime::spawn(async move {
                let result = tauri::async_runtime::spawn_blocking(move || {
                    let mut state = core.lock().map_err(|_| ())?;
                    Ok::<_, ()>(state.request_close())
                })
                .await;
                if let Ok(Ok(update)) = result {
                    let _ = handle.emit_to("main", "workbench-state", update);
                    monitor(&handle);
                }
            });
        }
    });
    Ok(())
}
