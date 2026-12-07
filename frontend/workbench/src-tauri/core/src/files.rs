use crate::{files_channel::ControllerChannel, Workbench};
use farloom_files::{Binding, Channel, Conflict, Operation, Selection, SelectionKind};
use serde_json::Value;
use std::path::PathBuf;

/// Held only by the native chooser callback. Never Serialize/Deserialize it.
pub struct FileTicket {
    channel: u64,
    binding: Option<Binding>,
    target: Target,
}
enum Target {
    Remote {
        action: String,
        generation: Option<String>,
        grant: Option<String>,
        conflict: Conflict,
    },
    Host(farloom_host::FileTicket),
}
impl Workbench {
    pub(crate) fn sync_files(&mut self) -> bool {
        let Some(files) = &self.files else {
            return false;
        };
        let channel = self
            .session
            .as_ref()
            .and_then(|s| s.file_channel().ok())
            .map(ControllerChannel::new);
        if let Some(channel) = channel {
            let _ = files.bind(channel.binding().clone());
        } else if files.snapshot()["available"] == true {
            files.unbind();
        }
        files.poll()
    }
    pub fn prepare_file_action(
        &self,
        window: &str,
        channel: u64,
        action: &str,
        generation: Option<String>,
        grant: Option<String>,
        conflict: Option<String>,
    ) -> Result<FileTicket, String> {
        if window != "main" || !self.ready || self.closed || channel != self.channel {
            return Err("文件操作页面已失效，请重新打开".into());
        }
        if self.update_installing() || self.close_requested || self.restart_requested {
            return Err("正在安装或退出，未开始文件操作".into());
        }
        if generation
            .as_deref()
            .is_some_and(|s| !farloom_files::valid_id(s))
            || grant
                .as_deref()
                .is_some_and(|s| !farloom_files::valid_id(s))
        {
            return Err("文件授权无效，请重新读取".into());
        }
        let conflict = match conflict.as_deref().unwrap_or("rename") {
            "rename" => Conflict::Rename,
            "skip" => Conflict::Skip,
            _ => return Err("无效重名处理方式".into()),
        };
        if action.starts_with("host_") {
            let host = self.host.as_ref().ok_or("本机服务不可用")?;
            let target = host.prepare_files(action, generation.as_deref())?;
            return Ok(FileTicket {
                channel,
                binding: None,
                target: Target::Host(target),
            });
        }
        if !matches!(
            action,
            "refresh" | "send_file" | "send_folder" | "receive" | "cancel"
        ) {
            return Err("无效文件操作".into());
        }
        let native =
            ControllerChannel::new(self.session.as_ref().ok_or("尚未连接")?.file_channel()?);
        if action != "cancel"
            && self
                .files
                .as_ref()
                .is_some_and(|files| files.snapshot()["busy"] == true)
        {
            return Err("上一文件操作尚未结束".into());
        }
        if !matches!(action, "refresh" | "cancel") {
            let state = self.files.as_ref().ok_or("文件模块不可用")?.snapshot();
            if generation.as_deref() != state["generation"].as_str() || grant.is_none() {
                return Err("文件授权已改变，请重新读取".into());
            }
        }
        Ok(FileTicket {
            channel,
            binding: Some(native.binding().clone()),
            target: Target::Remote {
                action: action.into(),
                generation,
                grant,
                conflict,
            },
        })
    }
    /// A chooser cancel submits nothing. Errors are published in core's existing state.
    pub fn finish_file_action(
        &mut self,
        ticket: FileTicket,
        path: Option<PathBuf>,
    ) -> Result<Value, String> {
        if ticket.channel != self.channel || !self.ready || self.closed {
            self.error = "文件选择所属页面已失效".into();
            return Ok(self.update());
        }
        let result = (|| -> Result<(), String> {
            if self.update_installing() || self.close_requested || self.restart_requested {
                return Err("更新或退出已开始，文件选择不再提交".into());
            }
            match ticket.target {
                Target::Host(ticket) => self
                    .host
                    .as_ref()
                    .ok_or("本机服务不可用")?
                    .finish_files(ticket, path),
                Target::Remote {
                    action,
                    generation,
                    grant,
                    conflict,
                } => {
                    let native = ControllerChannel::new(
                        self.session.as_ref().ok_or("尚未连接")?.file_channel()?,
                    );
                    if ticket.binding.as_ref() != Some(native.binding()) {
                        return Err("文件选择所属会话已失效".into());
                    }
                    let files = self.files.as_ref().ok_or("文件模块不可用")?;
                    if action == "cancel" {
                        files.cancel();
                        return Ok(());
                    }
                    let operation = if action == "refresh" {
                        if path.is_some() {
                            return Err("刷新不接受选择路径".into());
                        }
                        Operation::Refresh
                    } else {
                        let selection = Selection::from_native_picker(
                            path.ok_or("未选择项目")?,
                            match action.as_str() {
                                "send_file" => SelectionKind::File,
                                "send_folder" => SelectionKind::Folder,
                                _ => SelectionKind::Destination,
                            },
                        )
                        .map_err(|e| e.to_string())?;
                        Operation::Transfer {
                            selection,
                            generation: generation.ok_or("文件会话已失效")?,
                            grant: grant.ok_or("文件授权已失效")?,
                            conflict,
                        }
                    };
                    files
                        .bind(native.binding().clone())
                        .map_err(|e| e.to_string())?;
                    files
                        .submit(Box::new(native), operation)
                        .map_err(|e| e.to_string())
                }
            }
        })();
        if let Err(error) = result {
            self.error = error;
        } else {
            self.error.clear();
        }
        Ok(self.update())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn files_core_rejects_unready_and_old_renderer_chooser() {
        let mut core = Workbench::new(PathBuf::from("/not-read-by-file-ticket-test"), false, false);
        assert!(core
            .prepare_file_action("main", 0, "refresh", None, None, None)
            .is_err());
        core.ready = true;
        core.channel = 2;
        assert!(core
            .prepare_file_action("remote", 2, "refresh", None, None, None)
            .is_err());
        assert!(core
            .prepare_file_action("main", 1, "refresh", None, None, None)
            .is_err());
        let ticket = FileTicket {
            channel: 1,
            binding: None,
            target: Target::Remote {
                action: "send_file".into(),
                generation: None,
                grant: None,
                conflict: Conflict::Rename,
            },
        };
        let result = core
            .finish_file_action(ticket, Some(PathBuf::from("/never-opened")))
            .unwrap();
        assert_eq!(result["state"]["error"], "文件选择所属页面已失效");
    }
}
