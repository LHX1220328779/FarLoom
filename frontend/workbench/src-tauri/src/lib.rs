#[cfg(target_os = "linux")]
mod noqt;

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let builder = tauri::Builder::default().plugin(
        tauri::plugin::Builder::<tauri::Wry, ()>::new("local-pages")
            .on_navigation(|_, url| {
                matches!(
                    (url.scheme(), url.host_str()),
                    ("tauri", Some("localhost")) | ("https", Some("tauri.localhost"))
                )
            })
            .build(),
    );
    #[cfg(target_os = "linux")]
    let builder = builder
        .setup(noqt::setup)
        .invoke_handler(tauri::generate_handler![
            noqt::workbench,
            noqt::diagnostics_config,
            noqt::file_transfer
        ]);
    builder.run(tauri::generate_context!()).expect("FarLoom");
}
