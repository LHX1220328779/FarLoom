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
                    if core.restart_requested() {
                        // Use the installed normal entry after dpkg confirmed
                        // the target. Never execute an update-supplied path.
                        let result = std::process::Command::new("/usr/bin/farloom")
                            .env_remove("LD_LIBRARY_PATH")
                            .env_remove("LD_PRELOAD")
                            .env_remove("LD_AUDIT")
                            .stdin(std::process::Stdio::null())
                            .spawn();
                        if result.is_err() {
                            let _ = app.emit_to(
                                "main",
                                "workbench-state",
                                core.restart_failed(
                                    "更新已安装，但无法重新打开。请从应用菜单启动远岚。".into(),
                                ),
                            );
                            monitoring.store(false, Ordering::Release);
                            return;
                        }
                    }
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
            // Updater changes are emitted by its sleeping owner, independently
            // of this mutex. Drain a change that arrived before the flag reset.
            if let Some(update) = core.poll() {
                let _ = app.emit_to("main", "workbench-state", update);
            }
            if core.needs_monitor() {
                drop(core);
                monitor(&app);
            }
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
    let copy_account = (frame["action"] == "account.copy").then(|| frame["field"].as_str().unwrap_or("").to_string());
    let core = window.state::<Core>().state.clone();
    let update = tauri::async_runtime::spawn_blocking(move || {
        let mut core = core.lock().map_err(|_| "工作台状态不可用".to_string())?;
        core.dispatch("main", &frame)
    })
    .await
    .map_err(|_| "工作台操作未完成".to_string())??;
    if (copy_address || copy_account.is_some()) && update["ok"] == true {
        let address = if let Some(field) = copy_account {
            window.state::<Core>().state.lock().map_err(|_| "账号状态不可用")?.account_copy(&field)?
        } else { update["state"]["localHost"]["address"].as_str().ok_or("本机地址不可用")?.to_string() };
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
    let cache = std::env::var_os("XDG_CACHE_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .or_else(|| {
            std::env::var_os("HOME")
                .map(|p| PathBuf::from(p).join(".cache"))
                .filter(|p| p.is_absolute())
        })
        .ok_or("无法确定更新缓存目录")?
        .join("farloom/updates");
    let identity_directory = config.clone();
    // Native configuration can be provisioned by installation. It carries a
    // service origin and public CA only; the renderer never supplies an endpoint.
    let provider = std::env::var_os("FARLOOM_ACCOUNT_PROVIDER_CONFIG").map(PathBuf::from)
        .or_else(|| [config.join("account-provider.json"), PathBuf::from("/etc/farloom/account.json"),
            runtime.join("etc/account-provider.json")].into_iter().find(|p| p.exists()));
    let mut workbench = Workbench::with_host(config, runtime, dark, reduced)?;
    if let Some(provider) = provider {
        if let Err(error) = workbench.enable_account(&provider, identity_directory) {
            workbench.account_configuration_error(error);
        }
    }
    workbench.enable_updates(cache)?;
    workbench.resume_diagnostics();
    let core = Arc::new(Mutex::new(workbench));
    app.manage(Core {
        state: core.clone(),
        monitoring: Arc::new(AtomicBool::new(false)),
    });
    let wake = app.handle().clone();
    core.lock()
        .map_err(|_| "无法连接更新通知")?
        .set_update_notifier(Arc::new(move || monitor(&wake)));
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

thread_local! { static FILE_CHOOSER_ACTIVE: std::cell::Cell<bool> = const { std::cell::Cell::new(false) }; }

#[tauri::command]
pub async fn diagnostics_config(window: WebviewWindow, channel: u64) -> Result<(), String> {
    if window.label() != "main" { return Err("无效窗口".into()); }
    let state = window.state::<Core>().state.clone();
    state.lock().map_err(|_| "工作台状态不可用")?.diagnostics_channel(channel)?;
    let (completed, done) = std::sync::mpsc::sync_channel(1);
    let app = window.app_handle().clone();
    let gui = window.clone();
    window.run_on_main_thread(move || {
        if FILE_CHOOSER_ACTIVE.with(|flag| flag.replace(true)) {
            let _ = completed.send(Err("请先完成已打开的文件选择".to_string()));
            return;
        }
        let parent = gui.gtk_window().ok();
        let dialog = gtk::FileChooserDialog::new(Some("选择已有诊断配置"), parent.as_ref(), gtk::FileChooserAction::Open);
        dialog.add_buttons(&[("取消", gtk::ResponseType::Cancel), ("使用此配置", gtk::ResponseType::Accept)]);
        dialog.set_modal(true); dialog.set_select_multiple(false);
        let filter = gtk::FileFilter::new(); filter.set_name(Some("诊断配置 JSON")); filter.add_pattern("*.json"); dialog.add_filter(filter);
        let completed = std::cell::RefCell::new(Some(completed));
        dialog.connect_response(move |dialog, response| {
            FILE_CHOOSER_ACTIVE.with(|flag| flag.set(false));
            let sender = completed.borrow_mut().take();
            let path = (response == gtk::ResponseType::Accept).then(|| dialog.filename()).flatten();
            dialog.close();
            if let (Some(path), Some(sender)) = (path, sender.as_ref()) {
                let state = state.clone(); let app = app.clone(); let sender = sender.clone();
                tauri::async_runtime::spawn(async move {
                    let result = tauri::async_runtime::spawn_blocking(move ||
                        state.lock().map_err(|_| "工作台状态不可用".to_string())?.import_diagnostics_config(channel, path)).await;
                    let result = match result {
                        Ok(Ok(update)) => { let _ = app.emit_to("main", "workbench-state", update); monitor(&app); Ok(()) },
                        Ok(Err(error)) => Err(error), Err(_) => Err("诊断配置未读取".into()),
                    };
                    let _ = sender.send(result);
                });
            } else if let Some(sender) = sender { let _ = sender.send(Ok(())); }
        });
        dialog.show_all();
    }).map_err(|_| "无法打开诊断配置选择窗口")?;
    tauri::async_runtime::spawn_blocking(move || done.recv()).await
        .map_err(|_| "诊断配置选择未完成".to_string())?
        .map_err(|_| "诊断配置选择未完成".to_string())?
}

#[tauri::command]
pub async fn file_transfer(
    window: WebviewWindow,
    channel: u64,
    action: String,
    generation: Option<String>,
    grant: Option<String>,
    conflict: Option<String>,
) -> Result<(), String> {
    if window.label() != "main"
        || action.len() > 32
        || generation.as_ref().is_some_and(|s| s.len() > 32)
        || grant.as_ref().is_some_and(|s| s.len() > 32)
    {
        return Err("无效文件操作来源".into());
    }
    let choose = matches!(
        action.as_str(),
        "send_file"
            | "send_folder"
            | "receive"
            | "host_receive"
            | "host_send_file"
            | "host_send_folder"
    );
    let state = window.state::<Core>().state.clone();
    let prepare_state = state.clone();
    let prepare_action = action.clone();
    let ticket = tauri::async_runtime::spawn_blocking(move || {
        let core = prepare_state.lock().map_err(|_| "工作台状态不可用")?;
        core.prepare_file_action(
            "main",
            channel,
            &prepare_action,
            generation,
            grant,
            conflict,
        )
    })
    .await
    .map_err(|_| "文件操作未完成")??;
    let app = window.app_handle().clone();
    if !choose {
        let update = tauri::async_runtime::spawn_blocking(move || {
            state
                .lock()
                .map_err(|_| "工作台状态不可用")?
                .finish_file_action(ticket, None)
        })
        .await
        .map_err(|_| "文件操作未完成")??;
        let failure = update["state"]["error"].as_str().filter(|s| !s.is_empty()).map(str::to_owned);
        let _ = app.emit_to("main", "workbench-state", update);
        monitor(&app);
        return failure.map_or(Ok(()), Err);
    }
    let (completed, completion) = std::sync::mpsc::sync_channel::<Result<(), String>>(1);
    window
        .clone()
        .run_on_main_thread(move || {
            if FILE_CHOOSER_ACTIVE.with(|flag| flag.replace(true)) {
                let _ = completed.send(Err("已有文件选择窗口，请先完成或取消该选择".into()));
                return;
            }
            let folder = !action.ends_with("_file");
            let title = if action == "receive" || action == "host_receive" {
                "选择接收位置"
            } else if folder {
                "选择发送的文件夹"
            } else {
                "选择发送的文件"
            };
            let parent = window.gtk_window().ok();
            let dialog = gtk::FileChooserDialog::new(
                Some(title),
                parent.as_ref(),
                if folder {
                    gtk::FileChooserAction::SelectFolder
                } else {
                    gtk::FileChooserAction::Open
                },
            );
            dialog.add_buttons(&[
                ("取消", gtk::ResponseType::Cancel),
                ("选择", gtk::ResponseType::Accept),
            ]);
            dialog.set_default_response(gtk::ResponseType::Accept);
            dialog.set_modal(true);
            dialog.set_select_multiple(false);
            // SELECT_FOLDER in GTK's Recent view cannot resolve the location entry.
            // Start in a real folder even when no Downloads directory is configured.
            if !gtk::glib::user_special_dir(gtk::glib::UserDirectory::Downloads)
                .filter(|downloads| downloads.is_dir())
                .map(|downloads| dialog.set_current_folder(downloads))
                .unwrap_or(false)
            {
                let _ = dialog.set_current_folder(gtk::glib::home_dir());
            }
            let ticket = std::cell::RefCell::new(Some(ticket));
            let completed = std::cell::RefCell::new(Some(completed));
            dialog.connect_response(move |dialog, response| {
                let done = completed.borrow_mut().take();
                if response == gtk::ResponseType::Accept {
                    if let (Some(ticket), Some(path)) =
                        (ticket.borrow_mut().take(), dialog.filename())
                    {
                        // Native-only path; no path, certificate or credential crosses WebView IPC.
                        let state = state.clone();
                        let app = app.clone();
                        tauri::async_runtime::spawn(async move {
                            let result = tauri::async_runtime::spawn_blocking(move || {
                                state
                                    .lock()
                                    .map_err(|_| "工作台状态不可用")?
                                    .finish_file_action(ticket, Some(path))
                            })
                            .await;
                            let answer = match result {
                                Ok(Ok(update)) => {
                                    let error = update["state"]["error"].as_str().filter(|s| !s.is_empty()).map(str::to_owned);
                                    let _ = app.emit_to("main", "workbench-state", update);
                                    error.map_or(Ok(()), Err)
                                },
                                Ok(Err(error)) => Err(error),
                                Err(_) => Err("文件选择处理未完成，请重试".into()),
                            };
                            if let Some(done) = done { let _ = done.send(answer); }
                            monitor(&app);
                        });
                    } else if let Some(done) = done {
                        let _ = done.send(Err("未选择可访问的本地项目".into()));
                    }
                } else if let Some(done) = done {
                    let _ = done.send(Ok(()));
                }
                FILE_CHOOSER_ACTIVE.with(|flag| flag.set(false));
                dialog.close();
            });
            dialog.show_all();
        })
        .map_err(|_| "无法打开文件选择器".to_string())?;
    // Keep the original invoke pending while the user chooses. Repeated clicks
    // receive a concrete busy error; cancellation never submits a path.
    tauri::async_runtime::spawn_blocking(move || completion.recv())
        .await.map_err(|_| "文件选择结果未收取".to_string())?
        .map_err(|_| "文件选择窗口已关闭，未提交项目".to_string())?
}
