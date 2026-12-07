//! Local-only grant management. The Host owner retains Basic/CSRF credentials.
use crate::{ensure, Action, Host, Result};
use serde_json::{json, Value};
use std::{path::PathBuf, sync::atomic::Ordering};

/// Native-only outstanding chooser/action. A stopped/restarted Host invalidates it.
pub struct FileTicket { command: String, generation: String, host_generation: u64 }
fn id(text: &str) -> bool { text.len() == 32 && text.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)) }
impl Host {
    pub fn prepare_files(&self, command: &str, generation: Option<&str>) -> Result<FileTicket> {
        ensure(!self.shared.quit.load(Ordering::Acquire), "本机管理已关闭")?;
        let state = self.shared.view();
        ensure(state.phase == "running" && !state.busy, "本机服务未就绪或上一操作仍在执行")?;
        ensure(matches!(command, "host_refresh" | "host_receive" | "host_send_file" | "host_send_folder" | "host_revoke"), "无效文件授权操作")?;
        let generation = generation.unwrap_or("");
        if command != "host_refresh" {
            ensure(id(generation) && state.files["sessions"].as_array().is_some_and(|rows| rows.iter().any(|row| row["generation"] == generation)), "请选择读取到的当前会话")?;
        }
        Ok(FileTicket { command: command.into(), generation: generation.into(), host_generation: state.generation })
    }
    /// Path comes only from the native chooser after prepare_files; never from IPC JSON.
    pub fn finish_files(&self, ticket: FileTicket, path: Option<PathBuf>) -> Result<()> {
        let mut state = self.shared.view();
        ensure(!self.shared.quit.load(Ordering::Acquire) && !self.shared.cancel.load(Ordering::Acquire)
            && state.phase == "running" && state.generation == ticket.host_generation && !state.busy, "本机服务已改变，选择结果已失效")?;
        let body = match ticket.command.as_str() {
            "host_refresh" => { ensure(path.is_none(), "无效选择结果")?; json!({"op":"sessions"}) }
            "host_revoke" => { ensure(path.is_none(), "无效选择结果")?; json!({"op":"revoke","generation":ticket.generation}) }
            command => {
                let path = path.ok_or("未选择项目")?;
                ensure(crate::profile::clean_absolute(&path) && path.as_os_str().len() <= 1024, "选择路径无效")?;
                let metadata = std::fs::symlink_metadata(&path).map_err(|_| "无法读取所选项目")?;
                ensure(if command == "host_send_file" { metadata.is_file() } else { metadata.is_dir() }, "请选择普通文件或目录")?;
                json!({"op":"grant","generation":ticket.generation,"direction":if command == "host_receive" {"receive"} else {"send"},"path":path})
            }
        };
        state.busy = true; state.files["busy"] = true.into(); state.files["message"] = "正在核实当前会话授权…".into(); state.revision += 1;
        if self.commands.try_send(Action::Files { body, generation: ticket.host_generation }).is_err() {
            state.busy = false; state.files["busy"] = false.into(); return Err("文件授权任务未接受".into());
        }
        drop(state); let _ = self.shared.updates.try_send(()); Ok(())
    }
}
pub(crate) fn sessions(value: &Value) -> Result<Value> {
    ensure(value["ok"] == true, "当前主机未提供文件授权，请检查版本或连接")?;
    let rows = value["sessions"].as_array().ok_or("文件会话列表无效")?;
    ensure(rows.len() <= 64, "文件会话列表过大")?;
    let mut clean = Vec::new(); let mut ids = std::collections::HashSet::new();
    for row in rows {
        let generation = row["generation"].as_str().ok_or("文件会话无效")?;
        let peer = row["peer"].as_str().ok_or("文件会话身份无效")?;
        ensure(id(generation) && ids.insert(generation) && peer.len() == 64 && peer.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)), "文件会话身份无效")?;
        clean.push(json!({"generation":generation,"peer":peer}));
    }
    Ok(json!(clean))
}

#[cfg(test)] mod tests {
    use super::*;
    #[test] fn files_host_list_and_native_ticket_reject_stale_or_unready() {
        assert!(sessions(&json!({"ok":true,"sessions":[{"generation":"a".repeat(32),"peer":"b".repeat(64),"secret":"not published"}]})).unwrap()[0].get("secret").is_none());
        assert!(sessions(&json!({"ok":true,"sessions":[{"generation":"a".repeat(32),"peer":"bad"}]})).is_err());
        let root = crate::profile::temp_dir(); let host = Host::new(root.join("profile"), root.join("runtime")).unwrap();
        assert!(host.prepare_files("host_refresh", None).is_err());
        { let mut state = host.shared.view(); state.phase = "running"; state.generation = 9; state.files = json!({"sessions":[{"generation":"a".repeat(32)}]}); }
        let ticket = host.prepare_files("host_receive", Some(&"a".repeat(32))).unwrap();
        host.shared.view().generation = 10;
        assert!(host.finish_files(ticket, Some(root.clone())).is_err());
        host.shared.view().phase = "stopped"; drop(host); std::fs::remove_dir_all(root).unwrap();
    }
}
