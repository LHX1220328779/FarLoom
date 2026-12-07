use crate::{check, native::{self, Local}, valid_id, Error, Failure, Job, Operation, Result, SelectionKind, Shared};
use serde_json::{json, Value};
use std::{sync::atomic::AtomicBool, time::{Duration, Instant}};

fn response(value: Value) -> Result<Value> {
    check(value.is_object() && value["ok"].is_boolean(), "invalid_response")?;
    if value["ok"] != true {
        return Err(Error::new(Failure::Remote, value["error"].as_str().unwrap_or("remote_rejected")));
    }
    Ok(value)
}
fn capabilities(value: &Value) -> Result<()> {
    check(value["version"] == 1 && value["chunkBytes"] == 65536 && value["maxEntries"] == 4096 && value["maxBytes"] == 16u64 * 1024 * 1024 * 1024 && value["maxPathBytes"] == 1024, "unsupported")?;
    check(value["generation"].as_str().is_some_and(valid_id), "invalid_response")?;
    let peer = value["peer"].as_str().unwrap_or("");
    check(peer.len() == 64 && peer.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)), "invalid_response")?;
    let grants = value["grants"].as_array().ok_or_else(|| Error::local("invalid_response"))?;
    check(grants.len() <= 8, "invalid_response")?;
    let mut ids = std::collections::HashSet::new();
    for grant in grants {
        let id = grant["id"].as_str().unwrap_or(""); let name = grant["name"].as_str().unwrap_or("");
        check(valid_id(id) && ids.insert(id) && !name.is_empty() && name.len() <= 255 && !name.chars().any(char::is_control) && !name.contains(['/', '\\']) && matches!(grant["direction"].as_str(), Some("send" | "receive")), "invalid_response")?;
    }
    Ok(())
}
pub(crate) fn run(shared: &Shared, mut job: Job) {
    let mut transfer_id = String::new(); let mut generation = String::new();
    let mut committing = false;
    let mut bytes = 0u64; let mut total = 0u64;
    let mut local: Option<Local> = None;
    let mut cadence = Instant::now();
    let result = (|| -> Result<(&'static str, String)> {
        job.token.check(job.channel.as_ref())?;
        let caps = response(job.channel.post(&json!({"op":"capabilities"}), &job.token.cancelled, Duration::from_secs(15))?)?;
        capabilities(&caps)?;
        generation = caps["generation"].as_str().unwrap().into();
        job.token.check(job.channel.as_ref())?;
        // Only expose sanitized, validated capability fields.
        shared.edit(Some(job.id), |s| s.caps = json!({"generation":caps["generation"],"grants":caps["grants"],"peer":caps["peer"]}));
        let Operation::Transfer { selection, generation: selected_generation, grant, conflict } = &job.operation else {
            return Ok(("ready", "选择对方已授权的项目或接收位置。".into()));
        };
        check(*selected_generation == generation, "session_expired")?;
        let sending = selection.kind != SelectionKind::Destination;
        check(caps["grants"].as_array().unwrap().iter().any(|g| g["id"] == *grant && g["direction"] == if sending { "receive" } else { "send" }), "grant_expired")?;
        let mut open = json!({"op":"open", "generation":generation, "grant":grant, "conflict":conflict.as_str()});
        let mut entries = Value::Null;
        if sending {
            let (source, manifest) = Local::source(&selection.path, &|| job.token.check(job.channel.as_ref()).is_ok())?;
            check(manifest[0]["directory"] == (selection.kind == SelectionKind::Folder), "invalid_selection")?;
            entries = manifest; local = Some(source); open["entries"] = entries.clone();
        }
        job.token.check(job.channel.as_ref())?;
        let started = response(job.channel.post(&open, &job.token.cancelled, Duration::from_secs(15))?)?;
        let id = started["transfer"].as_str().unwrap_or(""); check(valid_id(id), "invalid_response")?;
        transfer_id = id.into();
        if !sending {
            entries = started["entries"].clone();
            job.token.check(job.channel.as_ref())?;
            local = Some(Local::receiver(&selection.path, &entries)?);
        }
        total = native::manifest(&entries)?;
        shared.edit(Some(job.id), |s| { s.phase = "running"; s.total = total; s.message = if sending { "正在发送" } else { "正在接收" }.into(); });
        let items = entries.as_array().unwrap();
        let local = local.as_mut().unwrap();
        for (index, entry) in items.iter().enumerate() {
            if entry["directory"] == true { continue; }
            let size = entry["size"].as_u64().unwrap();
            let mut offset = 0;
            loop {
                job.token.check(job.channel.as_ref())?;
                let mut read = json!({"op":"read", "index":index, "offset":offset});
                let block = if sending { local.call(&read)? } else {
                    read["generation"] = json!(generation); read["transfer"] = json!(transfer_id);
                    response(job.channel.post(&read, &job.token.cancelled, Duration::from_secs(15))?)?
                };
                let (count, eof) = native::block(&block, size - offset)?;
                let mut write = json!({"op":"write", "index":index, "offset":offset, "data":block["data"]});
                if count > 0 {
                    if sending {
                        write["generation"] = json!(generation); write["transfer"] = json!(transfer_id);
                        response(job.channel.post(&write, &job.token.cancelled, Duration::from_secs(15))?)?;
                    } else { local.call(&write)?; }
                }
                offset += count; bytes += count;
                if eof {
                    let mut finish = native::file(index, &block["sha256"]);
                    if sending {
                        finish["generation"] = json!(generation); finish["transfer"] = json!(transfer_id);
                        response(job.channel.post(&finish, &job.token.cancelled, Duration::from_secs(15))?)?;
                    } else { local.call(&finish)?; }
                }
                if cadence.elapsed() >= Duration::from_millis(100) {
                    shared.edit(Some(job.id), |s| s.bytes = bytes); cadence = Instant::now();
                }
                if eof { break; }
            }
        }
        job.token.check(job.channel.as_ref())?;
        committing = sending;
        // No auto retry: if commit bytes reached the server but its reply is lost,
        // report uncertainty and never remove a possibly completed user item.
        let committed = response(job.channel.post(&json!({"op":"commit", "generation":generation, "transfer":transfer_id}), &job.token.cancelled, Duration::from_secs(15))?)?;
        let committed = if sending { committed } else {
            local.commit(conflict.as_str(), &|run| job.token.commit(job.channel.as_ref(), run))?
        };
        check(committed["skipped"].is_boolean(), "invalid_response")?;
        let name = committed["name"].as_str().ok_or_else(|| Error::local("invalid_response"))?;
        let skipped = committed["skipped"] == true;
        check((skipped && name.is_empty()) || (!skipped && !name.is_empty() && name.len() <= 255 && !name.contains(['/', '\\']) && !name.chars().any(char::is_control)), "invalid_response")?;
        Ok(if skipped { ("skipped", "已跳过重名项目，原项目保持不变。".into()) }
            else { ("complete", format!("传输完成：{name}")) })
    })();
    drop(local); // Cleanup only this transfer's pinned, private staging.
    match result {
        Ok((phase, message)) => shared.edit(Some(job.id), |s| { s.phase = phase; s.busy = false; s.bytes = bytes; s.total = total; s.message = message; s.error.clear(); }),
        Err(error) => {
            let uncertain = committing && (matches!(error.kind, Failure::Transport | Failure::Cancelled | Failure::Stale) || error.code == "invalid_response");
            if !transfer_id.is_empty() && !uncertain {
                // Best effort, bounded, exact generation/transfer. This never
                // revokes the grant or touches other sessions/resources.
                let _ = job.channel.post(&json!({"op":"cancel", "generation":generation, "transfer":transfer_id}), &AtomicBool::new(false), Duration::from_secs(1));
            }
            shared.edit(Some(job.id), |s| {
                s.phase = if uncertain { "uncertain" } else if error.code == "cancelled" { "cancelled" } else if error.code == "unsupported" { "unsupported" } else { "failed" };
                s.busy = false; s.bytes = bytes; s.total = total; s.error = error.code.clone();
                s.message = if uncertain { "未收到完成确认。请先检查对方目标位置，再决定是否重试。".into() } else { error.message().into() };
                if error.kind == Failure::Stale || matches!(error.code.as_str(), "session_expired" | "session_required" | "grant_expired" | "unauthorized") { s.caps = Value::Null; }
            });
        }
    }
}
