fn main() {
    let args: Vec<_> = std::env::args_os().collect();
    let uid = std::env::var("PKEXEC_UID")
        .ok()
        .and_then(|v| v.parse::<u32>().ok());
    let result = if args.len() == 3 && args[1] == "--install" {
        match uid {
            Some(uid) if uid > 0 => {
                farloom_updater::install::install(std::path::Path::new(&args[2]), uid)
            }
            _ => Err("需要桌面用户的系统授权".into()),
        }
    } else {
        Err("无效安装请求".into())
    };
    match result {
        Ok(version) => {
            println!(
                "{}",
                serde_json::json!({"status":"installed","version":version})
            );
        }
        Err(error) => {
            println!("{}", serde_json::json!({"status":"failed","message":error}));
            std::process::exit(40);
        }
    }
}
