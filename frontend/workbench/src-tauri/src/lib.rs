#[cfg(target_os = "linux")]
mod desktop;

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    #[cfg(target_os = "linux")]
    let callback = std::fs::read(std::env::var("FARLOOM_ACCOUNT_CONFIG").unwrap_or_else(|_| "/etc/farloom/account.json".into()))
        .ok().and_then(|b| serde_json::from_slice::<serde_json::Value>(&b).ok())
        .and_then(|v| tauri::Url::parse(v["origin"].as_str()?).ok())
        .filter(|u| u.scheme()=="https" && u.username().is_empty() && u.password().is_none())
        .and_then(|u| u.join("/oauth/wechat/callback").ok());
    let builder = tauri::Builder::default().plugin(
        tauri::plugin::Builder::<tauri::Wry, ()>::new("local-pages")
            .on_navigation(move |webview, url| {
                #[cfg(target_os = "linux")]
                if webview.label()=="main" && url.scheme()=="https" && url.username().is_empty() && url.password().is_none() &&
                    ((url.host_str()==Some("open.weixin.qq.com") && url.port().is_none() && url.path().starts_with("/connect/")) ||
                    callback.as_ref().is_some_and(|c| c.origin()==url.origin() && c.path()==url.path())) { return true; }
                let _ = webview;
                matches!(
                    (url.scheme(), url.host_str()),
                    ("tauri", Some("localhost")) | ("https", Some("tauri.localhost"))
                )
            })
            .build(),
    );
    #[cfg(target_os = "linux")]
    let builder = {
        if std::env::var_os("DISPLAY").is_some() {
            std::env::set_var("GDK_BACKEND", "x11");
        }
        builder
            .setup(desktop::setup)
            .invoke_handler(tauri::generate_handler![
                desktop::workbench,
                desktop::viewer
            ])
    };
    builder.run(tauri::generate_context!()).expect("FarLoom");
}
